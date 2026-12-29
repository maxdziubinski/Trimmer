// Trimmer - main window. Plain Win32: owner-drawn native buttons and edits, one
// software back buffer, and no work at all while nothing is happening.
#include "exporter.h"
#include "gfx.h"
#include "player.h"
#include "resource.h"
#include "timeline.h"
#include "waveform.h"

#include <cmath>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

enum : UINT { WM_APP_OPENED = WM_APP + 1, WM_APP_WAVE, WM_APP_PLAYER, WM_APP_CUT, WM_APP_EXPORTED };
enum { TIMER_PLAY = 1, TIMER_CUT, TIMER_DRAG, TIMER_EXPORT };
enum {
    ID_OPEN = 100, ID_MENU, ID_PLAY, ID_PLAYSEL, ID_LOOP, ID_PREVF, ID_NEXTF, ID_ZOUT, ID_ZIN, ID_ZSEL, ID_ZFIT, ID_MUTE, ID_VOL,
    ID_ESTART, ID_SETSTART, ID_EEND, ID_SETEND, ID_WAVE, ID_FAST, ID_PRECISE, ID_FORMAT, ID_EPATH, ID_BROWSE, ID_EXPORT, ID_OPENOUT, ID_SHOWOUT,
    ID_LAST
};
enum { CMD_THEME_SYS = 300, CMD_THEME_LIGHT, CMD_THEME_DARK, CMD_KEYS, CMD_ABOUT, CMD_FMT = 400 };

struct OpenResult { unsigned gen; int code; MediaInfo info; std::wstring err; };
struct CutResult { unsigned gen; CutPoints cut; };
struct ExportDone { ExportResult r; ExportSettings s; MediaInfo src; std::wstring temp; };

struct App {
    HWND wnd = nullptr, video = nullptr, tip = nullptr;
    HWND ctl[ID_LAST - ID_OPEN] = {};
    HWND& c(int id) { return ctl[id - ID_OPEN]; }
    int dpi = 96;
    int S(int v) const { return MulDiv(v, dpi, 96); }
    Theme th = themeFor(false);
    Fonts fonts;
    HBRUSH fieldBrush = nullptr;
    Canvas back, scratch;
    bool dirtyAll = true, dirtyTime = true;

    // settings
    std::wstring ini;
    int themeMode = 0;  // 0 system, 1 light, 2 dark
    bool precise = false, loop = false, videoWave = false, muted = false;
    float volume = 0.8f;
    std::string fmtAudio = "original", fmtVideo = "original";
    SIZE sizeAudio = {820, 400}, sizeVideo = {900, 700};  // in 96-dpi units
    bool videoLayout = false;

    // media
    bool loaded = false, opening = false;
    MediaInfo info;
    std::shared_ptr<Abort> openAbort;
    unsigned openGen = 0;
    std::wstring message;  // shown in the empty area
    bool messageBad = false;
    Waveform wave;
    Player player;
    Timeline tl;
    bool playingSel = false;
    i64 lastDrawnPos = -1;

    // interaction
    enum Drag { DNone, DPress, DSelect, DStart, DEnd, DScrub, DPan, DOverview, DVolume } drag = DNone;
    POINT dragFrom = {}, dragLast = {};
    i64 dragAnchor = 0, saveStart = 0, saveEnd = 0;
    Timeline::Hit hot = Timeline::Nothing;
    int hotCtl = 0;
    bool keyClick = false;

    // export
    ExportPlan plan;
    CutPoints cut;
    bool cutPending = false;
    unsigned cutGen = 0;
    std::shared_ptr<Abort> cutAbort;
    bool autoPath = true, settingPath = false;
    std::thread exporter;
    Abort exportAbort{false};
    std::atomic<int> exportProgress{0};
    bool exporting = false, quitAfterExport = false;
    i64 exportBegan = 0;
    std::wstring status, lastOutput;
    int statusKind = 0;  // 0 hint, 1 success, 2 error

    // layout, client pixels
    RECT rcTitle = {}, rcTime = {}, rcTimeline = {}, rcContent = {}, rcStatus = {}, rcSel = {}, rcFields[3] = {}, rcLblStart = {}, rcLblEnd = {};
    int sepY = 0;
} A;

static LRESULT CALLBACK wndProc(HWND, UINT, WPARAM, LPARAM);

// ------------------------------------------------------------- small helpers

static std::wstring textOf(HWND h) {
    int n = GetWindowTextLengthW(h);
    std::wstring s(n, 0);
    if (n) GetWindowTextW(h, &s[0], n + 1);
    return s;
}
static std::wstring fileName(const std::wstring& p) {
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? p : p.substr(s + 1);
}
static std::wstring folderOf(const std::wstring& p) {
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? L"" : p.substr(0, s + 1);
}
static std::wstring stripExt(const std::wstring& p) {
    size_t d = p.find_last_of(L'.'), s = p.find_last_of(L"\\/");
    return d == std::wstring::npos || (s != std::wstring::npos && d < s) ? p : p.substr(0, d);
}
static bool exists(const std::wstring& p) { return GetFileAttributesW(sysPath(p).c_str()) != INVALID_FILE_ATTRIBUTES; }
static std::wstring t(i64 us) { return formatTime(us, A.info.durationUs); }
static std::string& currentFormat() { return A.info.hasVideo() ? A.fmtVideo : A.fmtAudio; }
static bool waveShown() { return A.info.hasAudio() && (!A.info.hasVideo() || A.videoWave); }
static void invalidate() {
    A.dirtyAll = true;
    InvalidateRect(A.wnd, nullptr, FALSE);
}
static void invalidateTimeline() {
    A.dirtyTime = true;
    InvalidateRect(A.wnd, &A.rcTimeline, FALSE);
}
static void setText(HWND h, const std::wstring& s) {
    if (textOf(h) != s) SetWindowTextW(h, s.c_str());
}

// ------------------------------------------------------------------ settings

static void findIni() {
    wchar_t exe[2048];
    DWORD n = GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
    std::wstring p = stripExt(std::wstring(exe, n)) + L".ini";
    // Portable first; fall back to the profile when the folder is read-only.
    HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
        A.ini = p;
        return;
    }
    wchar_t dir[MAX_PATH];
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", dir, MAX_PATH)) A.ini = std::wstring(dir) + L"\\Trimmer.ini";
}
static int getInt(const wchar_t* k, int d) { return (int)GetPrivateProfileIntW(L"Trimmer", k, d, A.ini.c_str()); }
static std::string getStr(const wchar_t* k, const char* d) {
    wchar_t b[32];
    GetPrivateProfileStringW(L"Trimmer", k, wide(d).c_str(), b, 32, A.ini.c_str());
    std::string s = utf8(b);
    if (s == "original" || s == "audio") return s;
    for (int i = 0; i < kFormatCount; i++)
        if (s == kFormats[i].id) return s;
    return d;
}
static void loadSettings() {
    findIni();
    A.themeMode = std::clamp(getInt(L"Theme", 0), 0, 2);
    A.precise = getInt(L"Precise", 0) != 0;
    A.loop = getInt(L"Loop", 0) != 0;
    A.videoWave = getInt(L"VideoWaveform", 0) != 0;
    A.volume = std::clamp(getInt(L"Volume", 80), 0, 100) / 100.f;
    A.fmtAudio = getStr(L"AudioFormat", "original");
    A.fmtVideo = getStr(L"VideoFormat", "original");
    for (int i = 0; i < kFormatCount; i++)
        if (A.fmtAudio == kFormats[i].id && kFormats[i].video) A.fmtAudio = "original";
    auto size = [](const wchar_t* w, const wchar_t* h, SIZE& s) {
        s.cx = std::clamp(getInt(w, s.cx), 300, 10000), s.cy = std::clamp(getInt(h, s.cy), 200, 10000);
    };
    size(L"AudioW", L"AudioH", A.sizeAudio);
    size(L"VideoW", L"VideoH", A.sizeVideo);
}
static void rememberSize() {
    WINDOWPLACEMENT wp = {sizeof wp};
    if (!GetWindowPlacement(A.wnd, &wp)) return;
    SIZE s = {MulDiv(wp.rcNormalPosition.right - wp.rcNormalPosition.left, 96, A.dpi), MulDiv(wp.rcNormalPosition.bottom - wp.rcNormalPosition.top, 96, A.dpi)};
    (A.videoLayout ? A.sizeVideo : A.sizeAudio) = s;
}
static void saveSettings() {
    rememberSize();
    auto put = [](const wchar_t* k, const std::wstring& v) { WritePrivateProfileStringW(L"Trimmer", k, v.c_str(), A.ini.c_str()); };
    auto puti = [&](const wchar_t* k, int v) { put(k, std::to_wstring(v)); };
    puti(L"Theme", A.themeMode);
    puti(L"Precise", A.precise);
    puti(L"Loop", A.loop);
    puti(L"VideoWaveform", A.videoWave);
    puti(L"Volume", (int)(A.volume * 100 + .5f));
    put(L"AudioFormat", wide(A.fmtAudio.c_str()));
    put(L"VideoFormat", wide(A.fmtVideo.c_str()));
    puti(L"AudioW", A.sizeAudio.cx), puti(L"AudioH", A.sizeAudio.cy);
    puti(L"VideoW", A.sizeVideo.cx), puti(L"VideoH", A.sizeVideo.cy);
    puti(L"Maximized", IsZoomed(A.wnd) != 0);
    RECT r;
    WINDOWPLACEMENT wp = {sizeof wp};
    GetWindowPlacement(A.wnd, &wp);
    r = wp.rcNormalPosition;
    puti(L"X", r.left), puti(L"Y", r.top);
}

// ------------------------------------------------------------ export planning

static std::wstring codecLabel(AVCodecID id) {
    switch (id) {
        case AV_CODEC_ID_H264: return L"H.264";
        case AV_CODEC_ID_HEVC: return L"HEVC";
        case AV_CODEC_ID_AV1: return L"AV1";
        case AV_CODEC_ID_VP8: return L"VP8";
        case AV_CODEC_ID_VP9: return L"VP9";
        case AV_CODEC_ID_MPEG4: return L"MPEG-4";
        case AV_CODEC_ID_MPEG2VIDEO: return L"MPEG-2";
        case AV_CODEC_ID_WMV2: case AV_CODEC_ID_WMV3: return L"WMV";
        case AV_CODEC_ID_AAC: return L"AAC";
        case AV_CODEC_ID_MP3: return L"MP3";
        case AV_CODEC_ID_OPUS: return L"Opus";
        case AV_CODEC_ID_VORBIS: return L"Vorbis";
        case AV_CODEC_ID_FLAC: return L"FLAC";
        case AV_CODEC_ID_ALAC: return L"Apple Lossless";
        case AV_CODEC_ID_WMAV1: case AV_CODEC_ID_WMAV2: case AV_CODEC_ID_WMAPRO: return L"WMA";
        default: break;
    }
    if (id >= AV_CODEC_ID_PCM_S16LE && id < AV_CODEC_ID_ADPCM_IMA_QT) return L"PCM";
    std::wstring s = wide(avcodec_get_name(id));
    for (auto& ch : s) ch = towupper(ch);
    return s;
}

static std::wstring formatLabel() {
    const std::string& f = currentFormat();
    if (f == "original") return L"Original format";
    if (f == "audio") return L"Audio (" + codecLabel(A.info.acodec) + L")";
    for (int i = 0; i < kFormatCount; i++)
        if (f == kFormats[i].id) return kFormats[i].label;
    return L"";
}

static void setPath(const std::wstring& p) {
    A.settingPath = true;
    setText(A.c(ID_EPATH), p);
    SendMessageW(A.c(ID_EPATH), EM_SETSEL, p.size(), p.size());  // keep the file name in view
    A.settingPath = false;
}
static std::wstring freeName(const std::wstring& ext) {
    std::wstring base = stripExt(A.info.path) + L"_trim", p = base + ext;
    for (int i = 2; exists(p) && i < 1000; i++) p = base + L" (" + std::to_wstring(i) + L")" + ext;
    return p;
}
static void updatePath() {
    if (!A.loaded) return setPath(L"");
    if (A.autoPath) return setPath(freeName(A.plan.ext));
    std::wstring p = textOf(A.c(ID_EPATH));
    setPath(stripExt(p) + A.plan.ext);
}

static void requestCut() {
    // Only a copied video track has keyframe limits worth looking up.
    if (A.cutAbort) *A.cutAbort = true;
    A.cutGen++;
    A.cut = CutPoints();
    A.tl.showCut = false;
    A.cutPending = A.loaded && A.info.hasVideo() && A.plan.ok && A.plan.video && (A.plan.copiesVideo() || A.precise);
    if (A.cutPending) SetTimer(A.wnd, TIMER_CUT, 180, nullptr);
    else KillTimer(A.wnd, TIMER_CUT);
}
static void startCutSearch() {
    KillTimer(A.wnd, TIMER_CUT);
    if (!A.cutPending) return;
    A.cutAbort = std::make_shared<Abort>(false);
    std::thread([info = A.info, s = A.tl.selStart, e = A.tl.selEnd, gen = A.cutGen, ab = A.cutAbort, w = A.wnd] {
        auto r = new CutResult{gen, findCutPoints(info, s, e, ab.get())};
        if (!PostMessageW(w, WM_APP_CUT, 0, (LPARAM)r)) delete r;
    }).detach();
}

static std::wstring shortTime(i64 us) {
    wchar_t b[32];
    double s = us / 1e6;
    swprintf_s(b, s < 0.0995 ? L"%.3f s" : L"%.2f s", s);
    return b;
}

// Says in one or two sentences what the export will do and how exact it will be.
static std::wstring planNote() {
    if (!A.loaded) return L"";
    if (!A.plan.ok) return L"This file has no stream that fits the chosen format.";
    std::wstring s;
    auto v = A.plan.find(AVMEDIA_TYPE_VIDEO);
    auto a = A.plan.find(AVMEDIA_TYPE_AUDIO);
    if (A.plan.video && v) {
        if (!v->encode) {
            s = A.precise ? L"No re-encoding needed: every frame is a keyframe, so the cut is exact." : L"Copies the video without re-encoding. ";
            if (!A.precise) {
                if (!A.cut.valid) s += A.cutPending ? L"Checking keyframes\x2026" : L"Cuts fall on keyframes.";
                else {
                    i64 early = A.tl.selStart - A.cut.start, over = A.cut.end - A.tl.selEnd;
                    if (early > 1500) s += L"It will start " + shortTime(early) + L" early, at " + t(A.cut.start) + L", the nearest keyframe. Use Precise for an exact start.";
                    else if (early < -1500) s += L"The first keyframe is at " + t(A.cut.start) + L", so it starts there.";
                    else if (over <= 1500) s += L"This selection starts on a keyframe, so the cut is exact.";
                    else s += L"It starts exactly on a keyframe.";
                    if (over > 1500) s += L" It will end " + shortTime(over) + L" late.";
                }
            }
        } else if (A.precise && A.cut.valid && llabs(A.cut.start - A.tl.selStart) <= 1500 && A.cut.end == A.tl.selEnd && v->codec == A.info.vcodec) {
            s = L"Exact cut. It falls on keyframes, so the video is copied without re-encoding.";
        } else {
            s = A.precise ? L"Exact cut. " : L"This format needs re-encoding, so the cut is exact. ";
            s += L"Video is re-encoded to " + codecLabel(v->codec) + L" at high quality.";
        }
    } else if (a) {
        if (!a->encode) {
            double pkt = A.info.acodec == AV_CODEC_ID_MP3 ? 1152 : A.info.acodec == AV_CODEC_ID_AAC ? 1024 : 0;
            int ms = pkt && A.info.rate ? (int)(pkt * 1000 / A.info.rate + 1) : 0;
            s = A.precise ? L"This codec cannot be re-encoded, so it is copied. " : L"Copies the audio without re-encoding. ";
            if (A.plan.gaplessCopy()) s += L"The cut is exact in players with gapless support; others may add a few hundredths of a second at each end.";
            else s += L"Cuts fall on audio packets, so each end may shift by up to " + (ms ? std::to_wstring(ms) + L" ms." : std::wstring(L"a packet (a few hundredths of a second)."));
        } else if (a->lossless) {
            s = L"Lossless and exact to the sample.";
        } else {
            s = A.precise ? L"Exact to the sample. " : L"This format needs re-encoding, so the cut is exact. ";
            s += L"Audio is re-encoded to " + codecLabel(a->codec) + L" at high quality.";
        }
    }
    if (A.plan.droppedSubs) s += L" Subtitles do not fit this format and are left out.";
    return s;
}

static void enableControls();
static void layout();

static void clearStatus() {
    if (A.exporting) return;
    bool had = A.statusKind != 0;
    A.status.clear();
    A.statusKind = 0;
    if (had) layout();
    InvalidateRect(A.wnd, &A.rcStatus, FALSE);
    A.dirtyAll = true;
}

static void replan() {
    if (A.loaded) A.plan = planExport(A.info, currentFormat(), A.precise);
    updatePath();
    requestCut();
    clearStatus();
    setText(A.c(ID_FORMAT), formatLabel());
    invalidate();
}

// ---------------------------------------------------------------- selection

static void syncTimes(bool force = false) {
    HWND f = GetFocus();
    if (force || f != A.c(ID_ESTART)) setText(A.c(ID_ESTART), A.loaded ? t(A.tl.selStart) : L"");
    if (force || f != A.c(ID_EEND)) setText(A.c(ID_EEND), A.loaded ? t(A.tl.selEnd) : L"");
}

static void setSelection(i64 s, i64 e, bool settled = true) {
    i64 d = A.info.durationUs;
    s = std::clamp<i64>(s, 0, d), e = std::clamp<i64>(e, 0, d);
    if (s > e) std::swap(s, e);
    bool changed = s != A.tl.selStart || e != A.tl.selEnd;
    A.tl.selStart = s, A.tl.selEnd = e;
    syncTimes();
    if (A.player.playing() && (A.playingSel || A.loop)) A.player.setRange(e, s);
    if (changed) {
        clearStatus();
        A.tl.showCut = false;
        A.cut = CutPoints();
        A.dirtyAll = true;
        invalidateTimeline();
        InvalidateRect(A.wnd, &A.rcSel, FALSE);
        InvalidateRect(A.wnd, &A.rcStatus, FALSE);
    }
    if (settled) requestCut();
}

// ----------------------------------------------------------------- playback

static void updatePlayButton() {
    for (int id : {ID_PLAY, ID_PLAYSEL}) InvalidateRect(A.c(id), nullptr, FALSE);
    setText(A.c(ID_PLAY), A.player.playing() ? L"Pause" : L"Play");
    if (A.player.playing()) SetTimer(A.wnd, TIMER_PLAY, 15, nullptr);
    else KillTimer(A.wnd, TIMER_PLAY);
}

static void drawPosition() {  // repaint just the playhead strip and the clock
    if (!A.loaded) return;
    i64 p = A.player.position();
    if (A.player.playing() && A.tl.zoomed() && A.drag == App::DNone) {
        double s = A.tl.viewStart();
        A.tl.ensureVisible(p);
        if (A.tl.viewStart() != s) invalidateTimeline();
    }
    if (p == A.lastDrawnPos) return;
    if (A.lastDrawnPos < 0 || A.tl.xOf(p) != A.tl.xOf(A.lastDrawnPos)) {
        if (A.lastDrawnPos >= 0) {
            RECT r = A.tl.playheadRect(A.lastDrawnPos);
            InvalidateRect(A.wnd, &r, FALSE);
        }
        RECT r = A.tl.playheadRect(p);
        InvalidateRect(A.wnd, &r, FALSE);
    }
    A.lastDrawnPos = p;
    InvalidateRect(A.wnd, &A.rcTime, FALSE);
}

static void playFrom(i64 pos, bool selection) {
    i64 s = A.tl.selStart, e = A.tl.selEnd, d = A.info.durationUs;
    A.playingSel = selection;
    if (A.loop && e - s >= 1000) {  // Loop always means "loop the selection"
        if (selection || pos < s || pos >= e - 1000) pos = s;
        A.playingSel = true;
        A.player.play(pos, e, true, s);
    } else if (selection) {
        A.player.play(pos, e, false, s);
    } else {
        if (pos >= d - 1000) pos = 0;
        A.player.play(pos, d, false, 0);
    }
    updatePlayButton();
}
static void togglePlay() {
    if (!A.loaded) return;
    if (A.player.playing()) {
        A.player.pause();
        updatePlayButton();
        drawPosition();
    } else {
        playFrom(A.player.position(), false);
    }
}
static void playSelection() {
    if (!A.loaded) return;
    if (A.player.playing() && A.playingSel) return togglePlay();
    playFrom(A.tl.selStart, true);
}
static void seekTo(i64 us, bool reveal = false) {
    if (!A.loaded) return;
    us = std::clamp<i64>(us, 0, A.info.durationUs);
    if (A.player.playing()) {
        bool inside = us >= A.tl.selStart && us < A.tl.selEnd;
        if (us >= A.info.durationUs - 1000) {
            A.player.seek(us);
        } else if (A.playingSel && inside) {
            A.player.play(us, A.tl.selEnd, A.loop, A.tl.selStart);
        } else {
            A.playingSel = false;
            A.player.play(us, A.info.durationUs, false, 0);
        }
        updatePlayButton();
    } else {
        A.player.seek(us);
    }
    if (reveal && A.tl.zoomed()) {
        double s = A.tl.viewStart();
        A.tl.ensureVisible(us);
        if (A.tl.viewStart() != s) invalidateTimeline();
    }
    drawPosition();
}
static void markStart() {
    if (!A.loaded) return;
    i64 p = A.player.position();
    if (p >= A.info.durationUs - 1000) return;  // nothing would be left
    setSelection(p, p >= A.tl.selEnd ? A.info.durationUs : A.tl.selEnd);
}
static void markEnd() {
    if (!A.loaded) return;
    i64 p = A.player.position();
    if (p < 1000) return;
    setSelection(p <= A.tl.selStart ? 0 : A.tl.selStart, p);
}
static void applyVolume() {
    A.player.setVolume(A.muted ? 0 : A.volume);
    InvalidateRect(A.c(ID_VOL), nullptr, FALSE);
    InvalidateRect(A.c(ID_MUTE), nullptr, FALSE);
}

// ------------------------------------------------------------------ opening

static void applyLayoutKind(bool video) {
    if (A.videoLayout == video) return;
    rememberSize();
    A.videoLayout = video;
    if (IsZoomed(A.wnd)) return;
    SIZE s = video ? A.sizeVideo : A.sizeAudio;
    RECT r;
    GetWindowRect(A.wnd, &r);
    MONITORINFO mi = {sizeof mi};
    GetMonitorInfoW(MonitorFromWindow(A.wnd, MONITOR_DEFAULTTONEAREST), &mi);
    int w = std::min<int>(A.S(s.cx), mi.rcWork.right - mi.rcWork.left), h = std::min<int>(A.S(s.cy), mi.rcWork.bottom - mi.rcWork.top);
    int x = std::clamp<int>(r.left, mi.rcWork.left, mi.rcWork.right - w), y = std::clamp<int>(r.top, mi.rcWork.top, mi.rcWork.bottom - h);
    SetWindowPos(A.wnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

static void closeMedia() {
    if (A.cutAbort) *A.cutAbort = true;
    A.cutGen++;
    A.player.close();
    A.wave.stop();
    KillTimer(A.wnd, TIMER_PLAY);
    KillTimer(A.wnd, TIMER_CUT);
    A.loaded = false;
    A.info = MediaInfo();
    A.plan = ExportPlan();
    A.cut = CutPoints();
    A.tl.reset(0, 1);
    A.lastDrawnPos = -1;
    A.drag = App::DNone;
    if (GetCapture() == A.wnd) ReleaseCapture();
    if (A.video) DestroyWindow(A.video), A.video = nullptr;
}

static void openFile(const std::wstring& path) {
    if (path.empty()) return;
    if (!loadMediaLibs()) {
        A.message = L"The media components in the \"lib\" folder are missing. Extract the complete Trimmer folder and try again.";
        A.messageBad = true;
        invalidate();
        return;
    }
    if (A.openAbort) *A.openAbort = true;
    A.openAbort = std::make_shared<Abort>(false);
    A.opening = true;
    A.message = L"Opening " + fileName(path) + L"\x2026";
    A.messageBad = false;
    // The current file stays until the new one is known to be good.
    std::thread([path, gen = ++A.openGen, ab = A.openAbort, w = A.wnd] {
        auto r = new OpenResult{gen};
        r->code = probeMedia(path, r->info, r->err, ab.get());
        r->info.path = path;
        if (!PostMessageW(w, WM_APP_OPENED, 0, (LPARAM)r)) delete r;
    }).detach();
    invalidate();
}

static LRESULT CALLBACK videoProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            ValidateRect(h, nullptr);
            RECT r;
            GetClientRect(h, &r);
            A.player.redraw(r.right, r.bottom, A.th.waveBg);
            return 0;
        }
        case WM_LBUTTONDOWN:
            SetFocus(A.wnd);
            togglePlay();
            return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static void onOpened(OpenResult* r) {
    std::unique_ptr<OpenResult> own(r);
    if (r->gen != A.openGen) return;
    A.opening = false;
    if (r->code < 0) {
        std::wstring msg = L"Could not open " + fileName(r->info.path) + L". " + r->err;
        if (A.loaded) {
            A.status = msg, A.statusKind = 2;
            A.message.clear();
            layout();
        } else {
            A.message = msg, A.messageBad = true;
        }
        invalidate();
        return;
    }
    closeMedia();
    A.message.clear();
    A.info = std::move(r->info);
    A.loaded = true;
    A.status.clear(), A.statusKind = 0;
    A.autoPath = true;
    i64 minSpan = A.info.hasVideo() ? A.info.frameUs * 8 : A.info.rate ? 40 * SEC / A.info.rate : 1000;
    A.tl.reset(A.info.durationUs, minSpan);
    applyLayoutKind(A.info.hasVideo());
    if (A.info.hasVideo()) {
        A.video = CreateWindowExW(WS_EX_NOPARENTNOTIFY, L"TrimmerVideo", L"Video preview", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 0, 0, 10, 10, A.wnd, nullptr, nullptr, nullptr);
    }
    SetWindowTextW(A.wnd, (fileName(A.info.path) + L" - Trimmer").c_str());
    layout();
    A.player.open(A.info, A.video, A.wnd, WM_APP_PLAYER);
    applyVolume();
    if (A.video) {
        RECT rc;
        GetClientRect(A.video, &rc);
        A.player.redraw(rc.right, rc.bottom, A.th.waveBg);
        A.player.seek(0);
    }
    if (waveShown()) A.wave.start(A.info, A.wnd, WM_APP_WAVE);
    syncTimes(true);
    enableControls();
    replan();
    updatePlayButton();
    SetFocus(A.wnd);
}

static void chooseFile() {
    ComPtr<IFileOpenDialog> d;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&d)))) return;
    COMDLG_FILTERSPEC f[] = {
        {L"Audio and video", L"*.mp3;*.wav;*.flac;*.aac;*.m4a;*.m4b;*.ogg;*.oga;*.opus;*.wma;*.aif;*.aiff;*.ac3;*.mka;*.wv;*.ape;*.caf;*.amr;*.mp2;"
                             L"*.mp4;*.mkv;*.mov;*.avi;*.webm;*.wmv;*.m4v;*.ts;*.mts;*.m2ts;*.mpg;*.mpeg;*.vob;*.flv;*.3gp;*.asf;*.ogv"},
        {L"All files", L"*.*"}};
    d->SetFileTypes(2, f);
    d->SetTitle(L"Open audio or video");
    if (FAILED(d->Show(A.wnd))) return;
    ComPtr<IShellItem> it;
    PWSTR p = nullptr;
    if (SUCCEEDED(d->GetResult(&it)) && SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) {
        openFile(p);
        CoTaskMemFree(p);
    }
}

// ------------------------------------------------------------------- export

static void browseOutput() {
    if (!A.loaded) return;
    ComPtr<IFileSaveDialog> d;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&d)))) return;
    std::wstring cur = textOf(A.c(ID_EPATH)), pat = L"*" + A.plan.ext, ext = A.plan.ext.substr(1);
    COMDLG_FILTERSPEC f[] = {{ext.c_str(), pat.c_str()}};
    d->SetFileTypes(1, f);
    d->SetDefaultExtension(ext.c_str());
    d->SetFileName(fileName(cur).c_str());
    d->SetTitle(L"Save trimmed file as");
    FILEOPENDIALOGOPTIONS o;
    if (SUCCEEDED(d->GetOptions(&o))) d->SetOptions(o & ~FOS_OVERWRITEPROMPT);  // asked at export time
    ComPtr<IShellItem> dir;
    if (SUCCEEDED(SHCreateItemFromParsingName(folderOf(cur).c_str(), nullptr, IID_PPV_ARGS(&dir)))) d->SetFolder(dir.Get());
    if (FAILED(d->Show(A.wnd))) return;
    ComPtr<IShellItem> it;
    PWSTR p = nullptr;
    if (SUCCEEDED(d->GetResult(&it)) && SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) {
        A.autoPath = false;
        setPath(p);
        CoTaskMemFree(p);
        clearStatus();
    }
}

static bool commitTime(HWND e);

static void cancelExport() {
    A.exportAbort = true;
    // Exports run below normal priority. On a busy PC that would also delay the cancelling itself by seconds.
    if (A.exporter.joinable()) SetThreadPriority((HANDLE)A.exporter.native_handle(), THREAD_PRIORITY_ABOVE_NORMAL);
    invalidate();
}

static void startExport() {
    if (!A.loaded) return;
    if (A.exporting) {  // the button reads "Cancel" now
        cancelExport();
        return;
    }
    for (int id : {ID_ESTART, ID_EEND})
        if (GetFocus() == A.c(id) && !commitTime(A.c(id))) return;
    auto fail = [](const std::wstring& m) {
        A.status = m, A.statusKind = 2;
        layout();
        invalidate();
    };
    if (!A.plan.ok) return fail(planNote());
    if (A.tl.selEnd - A.tl.selStart < 1000) return fail(L"Select a part of the file first.");
    std::wstring out = textOf(A.c(ID_EPATH));
    if (out.empty()) return fail(L"Choose where to save the file.");
    if (folderOf(out).empty() || (out.size() > 1 && out[1] != L':' && out[1] != L'\\')) out = folderOf(A.info.path) + out;
    wchar_t full[4096];
    if (GetFullPathNameW(out.c_str(), ARRAYSIZE(full), full, nullptr)) out = full;
    std::wstring ext = A.plan.ext;
    if (out.size() <= ext.size() || _wcsicmp(out.c_str() + out.size() - ext.size(), ext.c_str())) out += ext;
    DWORD at = GetFileAttributesW(sysPath(folderOf(out)).c_str());
    if (at == INVALID_FILE_ATTRIBUTES || !(at & FILE_ATTRIBUTE_DIRECTORY)) return fail(L"The destination folder does not exist.");
    if (exists(out)) {
        if (sameFile(out, A.info.path)) {
            if (MessageBoxW(A.wnd, (L"This will replace the original file:\n\n" + out + L"\n\nEverything outside the selection will be lost. Replace the original?").c_str(),
                            L"Replace the original file?", MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES)
                return;
        } else if (MessageBoxW(A.wnd, (fileName(out) + L" already exists. Replace it?").c_str(), L"Trimmer", MB_ICONQUESTION | MB_YESNO | MB_DEFBUTTON2) != IDYES) {
            return;
        }
    }
    setPath(out);

    ExportSettings s;
    s.output = out;
    s.format = currentFormat();
    s.start = A.tl.selStart, s.end = A.tl.selEnd;
    s.precise = A.precise;
    if (A.exporter.joinable()) A.exporter.join();
    A.exportAbort = false;
    A.exportProgress = 0;
    A.exporting = true;
    A.exportBegan = nowUs();
    A.status.clear(), A.statusKind = 0;
    A.exporter = std::thread([s, info = A.info, w = A.wnd] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        auto r = new ExportDone;
        r->s = s, r->src = info;
        r->r = runExport(info, s, &A.exportAbort, &A.exportProgress, &r->temp);
        if (!PostMessageW(w, WM_APP_EXPORTED, 0, (LPARAM)r)) delete r;
    });
    SetTimer(A.wnd, TIMER_EXPORT, 100, nullptr);
    setText(A.c(ID_EXPORT), L"Cancel");
    enableControls();
    layout();
    invalidate();
}

static void onExported(ExportDone* d) {
    std::unique_ptr<ExportDone> own(d);
    if (A.exporter.joinable()) A.exporter.join();
    A.exporting = false;
    KillTimer(A.wnd, TIMER_EXPORT);
    setText(A.c(ID_EXPORT), L"Trim && Export");
    if (A.quitAfterExport) {
        if (!d->temp.empty()) DeleteFileW(sysPath(d->temp).c_str());
        DestroyWindow(A.wnd);
        return;
    }
    auto& r = d->r;
    bool reopened = false;
    if (r.ok && !d->temp.empty()) {  // confirmed replacement of the source: let go of it first
        bool current = A.loaded && sameFile(A.info.path, d->s.output);
        if (current) closeMedia();
        for (int i = 0;; i++) {
            if (MoveFileExW(sysPath(d->temp).c_str(), sysPath(d->s.output).c_str(), MOVEFILE_REPLACE_EXISTING)) break;
            if (i == 20) {
                r.ok = false;
                r.error = L"The original could not be replaced because another program is using it. The trimmed file was kept as " + fileName(d->temp) + L".";
                break;
            }
            Sleep(50);
        }
        if (current) openFile(d->s.output), reopened = true;
    }
    if (r.cancelled) {
        A.status = L"Export cancelled. Nothing was saved.", A.statusKind = 0;
    } else if (!r.ok) {
        A.status = L"Export failed. " + r.error, A.statusKind = 2;
    } else {
        A.lastOutput = d->s.output;
        i64 ds = r.start - d->s.start, de = r.end - d->s.end;
        i64 dur = d->src.durationUs;
        auto f = [&](i64 us) { return formatTime(us, dur); };
        A.status = L"Saved " + fileName(d->s.output) + L" (" + f(r.end - r.start) + L")";
        if (llabs(ds) > 1500 || llabs(de) > 1500)
            A.status += L". Actual cut " + f(r.start) + L" \x2013 " + f(r.end) + L", requested " + f(d->s.start) + L" \x2013 " + f(d->s.end) + L".";
        else A.status += r.gapless ? L", exact with skip markers for gapless players." : L", exactly as selected.";
        A.statusKind = 1;
        if (!reopened && A.autoPath) updatePath();
    }
    enableControls();
    layout();
    invalidate();
}

// ------------------------------------------------------------------- layout

static void enableControls() {
    bool on = A.loaded, vid = on && A.info.hasVideo();
    for (int id = ID_PLAY; id < ID_LAST; id++) EnableWindow(A.c(id), on);
    EnableWindow(A.c(ID_PREVF), vid), EnableWindow(A.c(ID_NEXTF), vid);
    for (int id : {ID_FAST, ID_PRECISE, ID_FORMAT, ID_EPATH, ID_BROWSE}) EnableWindow(A.c(id), on && !A.exporting);
    EnableWindow(A.c(ID_OPENOUT), TRUE), EnableWindow(A.c(ID_SHOWOUT), TRUE);
    EnableWindow(A.c(ID_MUTE), TRUE), EnableWindow(A.c(ID_VOL), TRUE);
}

static void layout() {
    RECT rc;
    GetClientRect(A.wnd, &rc);
    int W = rc.right, H = rc.bottom;
    if (W < 10 || H < 10) return;
    auto S = [](int v) { return A.S(v); };
    int pad = S(12), bh = S(28), ib = S(30), g = S(4);
    HDWP dw = BeginDeferWindowPos(40);
    auto put = [&](int id, int x, int y, int w, int h, bool show = true) {
        dw = DeferWindowPos(dw, A.c(id), nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    };
    int fh = S(16);  // edit text height inside its frame
    auto field = [&](int i, int id, int x, int y, int w) {
        A.rcFields[i] = {x, y, x + w, y + bh};
        put(id, x + S(8), y + (bh - fh) / 2, w - S(14), fh);
    };
    bool vid = A.loaded && A.info.hasVideo();

    // top bar
    put(ID_OPEN, pad, S(9), S(84), bh);
    put(ID_MENU, W - pad - ib, S(9), ib, bh);
    A.rcTitle = {pad + S(84) + S(12), S(5), W - pad - ib - S(8), S(43)};

    // bottom up: status, export row, selection row, transport row
    int y = H - S(34);
    bool done = A.statusKind == 1 && !A.exporting;
    int bw = S(92), sx = W - pad;
    put(ID_SHOWOUT, sx - bw - S(8), y, bw + S(8), S(26), done);
    put(ID_OPENOUT, sx - 2 * bw - S(8) - g, y, bw, S(26), done);
    A.rcStatus = {pad, y - S(3), done ? sx - 2 * bw - S(20) : sx, y + S(29)};

    y -= S(38);
    int x = pad;
    put(ID_FAST, x, y, S(112), bh), x += S(112);
    put(ID_PRECISE, x - 1, y, S(72) + 1, bh), x += S(72) + S(8);
    put(ID_FORMAT, x, y, S(132), bh), x += S(132) + S(8);
    int ew = S(118);
    put(ID_EXPORT, W - pad - ew, y, ew, bh);
    put(ID_BROWSE, W - pad - ew - S(8) - ib, y, ib, bh);
    field(2, ID_EPATH, x, y, std::max(S(60), (int)(W - pad - ew - S(8) - ib - g - x)));
    A.sepY = y - S(9);

    y = A.sepY - S(8) - bh;
    x = pad;
    int tw = S(94), lw = S(36);
    A.rcLblStart = {x, y, x + lw, y + bh}, x += lw;
    field(0, ID_ESTART, x, y, tw), x += tw + g;
    put(ID_SETSTART, x, y, S(26), bh), x += S(26) + S(14);
    A.rcLblEnd = {x, y, x + S(30), y + bh}, x += S(30);
    field(1, ID_EEND, x, y, tw), x += tw + g;
    put(ID_SETEND, x, y, S(26), bh), x += S(26) + S(16);
    bool wb = vid && A.info.hasAudio();
    put(ID_WAVE, W - pad - S(88), y, S(88), bh, wb);
    A.rcSel = {x, y, wb ? W - pad - S(94) : W - pad, y + bh};

    y -= S(34);
    x = pad;
    put(ID_PLAY, x, y, S(36), bh), x += S(36) + g;
    put(ID_PLAYSEL, x, y, S(36), bh), x += S(36) + g;
    put(ID_LOOP, x, y, ib, bh), x += ib + g;
    put(ID_PREVF, x, y, ib, bh, vid), put(ID_NEXTF, x + ib + g, y, ib, bh, vid);
    if (vid) x += 2 * (ib + g);
    A.rcTime = {x + S(6), y, x + S(196), y + bh};
    x = W - pad - S(86);
    put(ID_VOL, x, y, S(86), bh), x -= ib;
    put(ID_MUTE, x, y, ib, bh), x -= ib + S(10);
    for (int id : {ID_ZFIT, ID_ZSEL, ID_ZIN, ID_ZOUT}) put(id, x, y, ib, bh), x -= ib + g;

    int top = S(48), bottom = y - S(8);
    A.rcContent = {0, top, W, bottom};
    if (vid) {
        int th = waveShown() ? S(118) : S(74);
        th = std::min(th, std::max(S(60), (bottom - top) / 2));
        A.rcTimeline = {0, bottom - th, W, bottom};
    } else {
        A.rcTimeline = {0, top, W, bottom};
    }
    A.tl.place(A.rcTimeline, A.dpi);
    EndDeferWindowPos(dw);
    if (A.video) SetWindowPos(A.video, nullptr, 0, top, W, std::max<int>(1, A.rcTimeline.top - S(4) - top), SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
    A.dirtyAll = true;
}

// ----------------------------------------------------------------- painting

static std::wstring mediaLine() {
    auto& m = A.info;
    std::wstring s;
    auto add = [&](const std::wstring& p) { s += (s.empty() ? L"" : L"  \x00B7  ") + p; };
    wchar_t b[64];
    if (m.hasVideo()) {
        add(codecLabel(m.vcodec) + (m.vbits > 8 ? L" " + std::to_wstring(m.vbits) + L"-bit" : L"") + (m.hdr ? L" HDR" : L""));
        add(std::to_wstring(m.width) + L" \x00D7 " + std::to_wstring(m.height));
        swprintf_s(b, L"%.4g fps", m.fps);
        add(b);
    }
    if (m.hasAudio()) {
        add(codecLabel(m.acodec));
        swprintf_s(b, L"%.4g kHz", m.rate / 1000.0);
        add(b);
        if (!m.hasVideo()) add(m.channels == 1 ? L"mono" : m.channels == 2 ? L"stereo" : std::to_wstring(m.channels) + L" channels");
        if (!m.hasVideo() && m.abitrate > 0) add(std::to_wstring((m.abitrate + 500) / 1000) + L" kb/s");
    }
    add(t(m.durationUs));
    double mb = m.fileSize / 1048576.0;
    swprintf_s(b, mb >= 1024 ? L"%.2f GB" : mb >= 10 ? L"%.0f MB" : L"%.1f MB", mb >= 1024 ? mb / 1024 : mb);
    add(b);
    return s;
}

static void renderTimeline() { A.tl.paint(A.back, A.th, A.fonts, A.wave, waveShown(), A.drag == App::DStart ? Timeline::StartHandle : A.drag == App::DEnd ? Timeline::EndHandle : A.hot); }

static void renderAll() {
    auto& c = A.back;
    auto& th = A.th;
    RECT all = {0, 0, c.width(), c.height()};
    c.fill(all, th.bg);
    if (A.loaded) {
        int mid = (A.rcTitle.top + A.rcTitle.bottom) / 2;
        c.text({A.rcTitle.left, A.rcTitle.top, A.rcTitle.right, mid + A.S(1)}, fileName(A.info.path), A.fonts.bold, th.text);
        c.text({A.rcTitle.left, mid, A.rcTitle.right, A.rcTitle.bottom}, mediaLine(), A.fonts.small_, th.dim);
        renderTimeline();
    } else {
        RECT r = A.rcContent;
        InflateRect(&r, -A.S(12), -A.S(2));
        c.frame(r, A.S(6), th.border, th.panel, 1);
        InflateRect(&r, -A.S(24), 0);
        int m = (r.top + r.bottom) / 2;
        if (A.message.empty()) {
            c.text({r.left, m - A.S(46), r.right, m - A.S(12)}, L"\xE8E5", A.fonts.icon, th.dim, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            c.text({r.left, m - A.S(14), r.right, m + A.S(12)}, L"Drop an audio or video file here", A.fonts.big, th.text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            c.text({r.left, m + A.S(12), r.right, m + A.S(34)}, L"or click to browse (Ctrl+O)", A.fonts.normal, th.dim, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        } else {
            c.text({r.left, m - A.S(24), r.right, r.bottom}, A.message, A.fonts.normal, A.messageBad ? th.bad : th.dim, DT_CENTER | DT_WORDBREAK);
        }
    }
    COLORREF lab = A.loaded ? th.dim : th.disabled;
    c.text(A.rcLblStart, L"Start", A.fonts.normal, lab);
    c.text(A.rcLblEnd, L"End", A.fonts.normal, lab);
    for (int i = 0; i < 3; i++) {
        HWND e = A.c(i == 0 ? ID_ESTART : i == 1 ? ID_EEND : ID_EPATH);
        bool f = GetFocus() == e, on = IsWindowEnabled(e) != 0;
        c.frame(A.rcFields[i], A.S(4), f ? th.accent : th.border, on ? th.field : th.bg, std::max(1, A.S(1)));
    }
    if (A.loaded) c.text(A.rcSel, L"Selection  " + t(A.tl.selEnd - A.tl.selStart), A.fonts.normal, th.text);
    c.fill({0, A.sepY, c.width(), A.sepY + 1}, th.border);

    RECT s = A.rcStatus;
    if (A.exporting) {
        int p = A.exportProgress;
        i64 el = nowUs() - A.exportBegan;
        std::wstring txt = L"Exporting\x2026 " + std::to_wstring(p / 10) + L"%";
        if (A.exportAbort) {
            txt = L"Cancelling\x2026";
        } else if (el > 2 * SEC && p > 10) {
            int left = (int)(el / 1e6 * (1000 - p) / p + 1);
            txt += left >= 60 ? L", about " + std::to_wstring(left / 60 + 1) + L" min left" : L", about " + std::to_wstring(left) + L" s left";
        }
        c.text({s.left, s.top, s.right, s.bottom - A.S(8)}, txt, A.fonts.normal, th.text);
        RECT bar = {s.left, s.bottom - A.S(8), s.right, s.bottom - A.S(4)};
        c.round(bar, A.S(2), th.border);
        bar.right = bar.left + (LONG)((i64)(bar.right - bar.left) * p / 1000);
        if (bar.right > bar.left) c.round(bar, A.S(2), th.accent);
    } else {
        std::wstring txt = A.status.empty() ? planNote() : A.status;
        COLORREF col = A.statusKind == 2 ? th.bad : A.statusKind == 1 ? th.text : th.dim;
        if (A.statusKind == 1) {
            c.text({s.left, s.top, s.left + A.S(18), s.bottom}, L"\xE73E", A.fonts.iconSmall, th.ok);
            s.left += A.S(18);
        }
        // One line if it fits, otherwise two.
        if (c.textWidth(txt, A.fonts.normal) <= s.right - s.left) c.text(s, txt, A.fonts.normal, col);
        else c.text(s, txt, A.fonts.small_, col, DT_LEFT | DT_WORDBREAK | DT_END_ELLIPSIS | DT_EDITCONTROL);
    }
}

static void onPaint() {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(A.wnd, &ps);
    RECT rc;
    GetClientRect(A.wnd, &rc);
    if (A.back.width() != rc.right || A.back.height() != rc.bottom) {
        A.back.resize(rc.right, rc.bottom);
        A.dirtyAll = true;
    }
    if (A.back.dc()) {
        if (A.dirtyAll) renderAll();
        else if (A.dirtyTime && A.loaded) renderTimeline();
        A.dirtyAll = A.dirtyTime = false;
        // The playhead is drawn over the finished picture and taken off again.
        static std::vector<uint32_t> save;
        RECT ph = {};
        if (A.loaded) {
            i64 pos = A.player.position();
            A.lastDrawnPos = pos;
            RECT r = A.tl.playheadRect(pos), lim = {0, 0, rc.right, rc.bottom};
            if (IntersectRect(&ph, &r, &lim)) {
                int w = ph.right - ph.left;
                save.resize((size_t)w * (ph.bottom - ph.top));
                GdiFlush();
                for (LONG y = ph.top; y < ph.bottom; y++) memcpy(&save[(size_t)(y - ph.top) * w], A.back.row(y) + ph.left, (size_t)w * 4);
                A.tl.paintPlayhead(A.back, A.th, pos);
            }
            A.back.fill(A.rcTime, A.th.bg);
            RECT tr = A.rcTime;
            std::wstring now = t(pos);
            A.back.text(tr, now, A.fonts.big, A.th.text);
            tr.left += A.back.textWidth(now, A.fonts.big);
            A.back.text(tr, L"  / " + t(A.info.durationUs), A.fonts.normal, A.th.dim);
        }
        GdiFlush();
        BitBlt(dc, ps.rcPaint.left, ps.rcPaint.top, ps.rcPaint.right - ps.rcPaint.left, ps.rcPaint.bottom - ps.rcPaint.top, A.back.dc(), ps.rcPaint.left,
               ps.rcPaint.top, SRCCOPY);
        GdiFlush();
        int w = ph.right - ph.left;
        for (LONG y = ph.top; y < ph.bottom; y++) memcpy(A.back.row(y) + ph.left, &save[(size_t)(y - ph.top) * w], (size_t)w * 4);
    }
    EndPaint(A.wnd, &ps);
}

static void drawButton(const DRAWITEMSTRUCT* d) {
    int id = (int)d->CtlID, w = d->rcItem.right, h = d->rcItem.bottom;
    auto& c = A.scratch;
    auto& th = A.th;
    if (!c.resize(w, h)) return;
    RECT r = {0, 0, w, h};
    c.fill(r, th.bg);
    bool off = (d->itemState & ODS_DISABLED) != 0, down = (d->itemState & ODS_SELECTED) != 0, hot = A.hotCtl == id && !off;
    bool focus = GetFocus() == d->hwndItem && !(SendMessageW(d->hwndItem, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS);
    COLORREF fg = off ? th.disabled : th.text;
    int rad = A.S(4);
    std::wstring label = textOf(d->hwndItem);

    auto face = [&](bool on) {
        COLORREF b = down ? th.press : hot ? th.hover : th.button;
        c.frame(r, rad, on ? th.accent : th.border, on ? (th.dark ? th.waveSel : th.waveSel) : (off ? th.bg : b), std::max(1, A.S(1)));
    };
    auto flat = [&](bool on) {
        if (on) c.round(r, rad, th.waveSel);
        else if (down || hot) c.round(r, rad, down ? th.press : th.hover);
    };
    auto glyph = [&](const wchar_t* g, HFONT f = nullptr) { c.text(r, g, f ? f : A.fonts.icon, fg, DT_CENTER | DT_VCENTER | DT_SINGLELINE); };

    switch (id) {
        case ID_EXPORT: {
            bool cancel = A.exporting;
            if (cancel) {
                face(false);
                c.text(r, L"Cancel", A.fonts.bold, fg, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            } else {
                c.round(r, rad, off ? th.press : down ? th.accentPress : hot ? th.accentHover : th.accent);
                c.text(r, L"Trim & Export", A.fonts.bold, off ? th.disabled : th.onAccent, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
            break;
        }
        case ID_FAST: case ID_PRECISE: {
            bool on = (id == ID_PRECISE) == A.precise && !off;
            // Two halves of one control: square off the inner edges.
            face(on);
            if (on) fg = th.dark ? th.accent : th.accentPress;
            c.text(r, label, A.fonts.normal, fg, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            break;
        }
        case ID_FORMAT: {
            face(false);
            c.text({A.S(10), 0, w - A.S(22), h}, label, A.fonts.normal, fg);
            c.text({w - A.S(22), 0, w - A.S(6), h}, L"\xE70D", A.fonts.iconSmall, off ? th.disabled : th.dim, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            break;
        }
        case ID_OPEN:
            face(false);
            c.text({A.S(10), 0, A.S(28), h}, L"\xE8E5", A.fonts.icon, fg);
            c.text({A.S(32), 0, w, h}, L"Open", A.fonts.normal, fg);
            break;
        case ID_PLAY: face(false); glyph(A.player.playing() && !A.playingSel ? L"\xE769" : L"\xE768"); break;
        case ID_PLAYSEL: {
            face(false);
            bool p = A.player.playing() && A.playingSel;
            c.text(r, p ? L"\xE769" : L"\xE768", A.fonts.iconSmall, fg, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            int m = h / 2, k = A.S(6), t1 = std::max(1, A.S(1));
            for (int s : {-1, 1}) {  // brackets: "play between the handles"
                int x = w / 2 + s * A.S(10);
                c.fill({x, m - k, x + t1, m + k}, fg);
                int x0 = s < 0 ? x : x - A.S(2), x1 = s < 0 ? x + A.S(3) : x + t1;
                c.fill({x0, m - k, x1, m - k + t1}, fg);
                c.fill({x0, m + k - t1, x1, m + k}, fg);
            }
            break;
        }
        case ID_LOOP:
            flat(A.loop && !off);
            if (A.loop && !off) fg = th.dark ? th.accent : th.accentPress;
            glyph(L"\xE8EE");
            break;
        case ID_WAVE:
            face(A.videoWave && !off);
            if (A.videoWave && !off) fg = th.dark ? th.accent : th.accentPress;
            c.text(r, label, A.fonts.normal, fg, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            break;
        case ID_PREVF: flat(false); glyph(L"\xE892"); break;
        case ID_NEXTF: flat(false); glyph(L"\xE893"); break;
        case ID_ZOUT: flat(false); glyph(L"\xE71F"); break;
        case ID_ZIN: flat(false); glyph(L"\xE8A3"); break;
        case ID_ZSEL: case ID_ZFIT: {
            flat(false);
            int t1 = std::max(1, A.S(1)), m = h / 2, k = A.S(6), x0 = w / 2 - A.S(8), x1 = w / 2 + A.S(8);
            if (id == ID_ZFIT) {  // arrows reaching both walls
                c.fill({x0, m - k, x0 + t1, m + k}, fg), c.fill({x1 - t1, m - k, x1, m + k}, fg);
                c.fill({x0 + A.S(3), m, x1 - A.S(3), m + t1}, fg);
                for (int i = 0; i < A.S(3); i++) {
                    c.fill({x0 + A.S(3) + i, m - i, x0 + A.S(3) + i + t1, m + i + t1}, fg);
                    c.fill({x1 - A.S(3) - i - t1, m - i, x1 - A.S(3) - i, m + i + t1}, fg);
                }
            } else {  // a filled block between dashes
                c.round({w / 2 - A.S(4), m - k, w / 2 + A.S(4), m + k}, A.S(1), off ? fg : th.accent);
                c.fill({x0, m, x0 + A.S(2), m + t1}, fg), c.fill({x1 - A.S(2), m, x1, m + t1}, fg);
            }
            break;
        }
        case ID_MUTE: flat(false); glyph(A.muted || A.volume <= 0 ? L"\xE74F" : A.volume < .5f ? L"\xE993" : L"\xE767"); break;
        case ID_MENU: flat(false); glyph(L"\xE712"); break;
        case ID_BROWSE: face(false); c.text({0, 0, w, h - A.S(4)}, L"\x2026", A.fonts.bold, fg, DT_CENTER | DT_VCENTER | DT_SINGLELINE); break;
        case ID_SETSTART: case ID_SETEND: face(false); c.text({0, 0, w, h - A.S(2)}, id == ID_SETSTART ? L"[" : L"]", A.fonts.bold, fg, DT_CENTER | DT_VCENTER | DT_SINGLELINE); break;
        default: face(false); c.text(r, label, A.fonts.normal, fg, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    if (focus) {
        RECT q = {A.S(2), A.S(2), w - A.S(2), h - A.S(2)};
        for (int i = 0; i < std::max(1, A.S(1)); i++) {
            HBRUSH b = CreateSolidBrush(th.text);
            FrameRect(c.dc(), &q, b);
            DeleteObject(b);
            InflateRect(&q, -1, -1);
        }
    }
    GdiFlush();
    BitBlt(d->hDC, 0, 0, w, h, c.dc(), 0, 0, SRCCOPY);
}

// ----------------------------------------------------------- child controls

static LRESULT CALLBACK volumeProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto set = [&](int x) {
        RECT r;
        GetClientRect(h, &r);
        int k = A.S(7);
        A.volume = std::clamp((x - k) / (float)std::max(1L, r.right - 2 * k), 0.f, 1.f);
        A.muted = false;
        applyVolume();
    };
    switch (m) {
        case WM_ERASEBKGND: return 1;
        case WM_LBUTTONDOWN: SetCapture(h); set(GET_X_LPARAM(l)); return 0;
        case WM_MOUSEMOVE: if (GetCapture() == h) set(GET_X_LPARAM(l)); return 0;
        case WM_LBUTTONUP: ReleaseCapture(); return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            RECT r;
            GetClientRect(h, &r);
            if (A.scratch.resize(r.right, r.bottom)) {
                auto& c = A.scratch;
                c.fill(r, A.th.bg);
                int k = A.S(7), my = r.bottom / 2, x = k + (int)((r.right - 2 * k) * (A.muted ? 0 : A.volume) + .5f), hh = std::max(1, A.S(2));
                c.round({k, my - hh, r.right - k, my + hh}, hh, A.th.border);
                c.round({k, my - hh, x, my + hh}, hh, A.th.accent);
                c.round({x - A.S(6), my - A.S(6), x + A.S(6), my + A.S(6)}, A.S(6), A.th.accent);
                GdiFlush();
                BitBlt(dc, 0, 0, r.right, r.bottom, c.dc(), 0, 0, SRCCOPY);
            }
            EndPaint(h, &ps);
            return 0;
        }
    }
    return DefWindowProcW(h, m, w, l);
}

static LRESULT CALLBACK buttonProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR) {
    switch (m) {
        case WM_MOUSEMOVE:
            if (A.hotCtl != (int)id) {
                int was = A.hotCtl;
                A.hotCtl = (int)id;
                if (was) InvalidateRect(A.c(was), nullptr, FALSE);
                InvalidateRect(h, nullptr, FALSE);
                TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, h, 0};
                TrackMouseEvent(&t);
            }
            break;
        case WM_MOUSELEAVE:
            if (A.hotCtl == (int)id) A.hotCtl = 0;
            InvalidateRect(h, nullptr, FALSE);
            break;
        case WM_ERASEBKGND: return 1;
        case WM_SETFOCUS: case WM_KILLFOCUS: InvalidateRect(h, nullptr, FALSE); break;
    }
    return DefSubclassProc(h, m, w, l);
}

static bool commitTime(HWND e) {
    if (!A.loaded) return true;
    bool isStart = e == A.c(ID_ESTART);
    i64 v, cur = isStart ? A.tl.selStart : A.tl.selEnd;
    std::wstring s = textOf(e);
    if (s == t(cur)) return true;  // untouched: keep the microsecond-exact value
    if (!parseTime(s, v)) {
        A.status = L"Enter a time such as 1:23.456 or 83.456.", A.statusKind = 2;
        invalidate();
        return false;
    }
    v = std::min(v, A.info.durationUs);
    if (isStart ? v >= A.info.durationUs : v == 0) {
        A.status = isStart ? L"The start must be before the end of the file." : L"The end must be after the beginning of the file.", A.statusKind = 2;
        invalidate();
        return false;
    }
    if (isStart) setSelection(v, v >= A.tl.selEnd ? A.info.durationUs : A.tl.selEnd);
    else setSelection(v <= A.tl.selStart ? 0 : A.tl.selStart, v);
    clearStatus();
    syncTimes(true);
    return true;
}

static LRESULT CALLBACK editProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR) {
    bool isTime = id != ID_EPATH;
    switch (m) {
        case WM_KEYDOWN:
            if (w == VK_RETURN) {
                if (!isTime || commitTime(h)) SetFocus(A.wnd);
                return 0;
            }
            if (w == VK_ESCAPE) {
                if (isTime) syncTimes(true), clearStatus();
                SetFocus(A.wnd);
                return 0;
            }
            if (isTime && (w == VK_UP || w == VK_DOWN) && A.loaded) {
                if (!commitTime(h)) return 0;
                i64 st = (GetKeyState(VK_SHIFT) < 0 ? 10 : 1) * (A.info.hasVideo() ? A.info.frameUs : 10000) * (w == VK_UP ? 1 : -1);
                if (id == ID_ESTART) setSelection(std::min(A.tl.selStart + st, A.tl.selEnd), A.tl.selEnd);
                else setSelection(A.tl.selStart, std::max(A.tl.selEnd + st, A.tl.selStart));
                syncTimes(true);
                SendMessageW(h, EM_SETSEL, 0, -1);
                return 0;
            }
            break;
        case WM_CHAR:
            if (w == VK_RETURN || w == VK_ESCAPE || w == VK_TAB) return 0;  // no beep
            break;
        case WM_SETFOCUS: {
            LRESULT r = DefSubclassProc(h, m, w, l);
            if (isTime) PostMessageW(h, EM_SETSEL, 0, -1);
            invalidate();
            return r;
        }
        case WM_KILLFOCUS:
            if (isTime && !commitTime(h)) syncTimes(true);
            invalidate();
            break;
    }
    return DefSubclassProc(h, m, w, l);
}

static void applyTheme() {
    bool dark = A.themeMode == 2 || (A.themeMode == 0 && systemUsesDark());
    A.th = themeFor(dark);
    if (A.fieldBrush) DeleteObject(A.fieldBrush);
    A.fieldBrush = CreateSolidBrush(A.th.field);
    applyDarkFrame(A.wnd, dark);
    if (A.tip) applyDarkControl(A.tip, dark);
    invalidate();
    for (auto h : A.ctl) InvalidateRect(h, nullptr, TRUE);
    if (A.video) InvalidateRect(A.video, nullptr, FALSE);
}

static void applyFonts() {
    A.fonts.create(A.dpi);
    for (int id : {ID_ESTART, ID_EEND, ID_EPATH}) SendMessageW(A.c(id), WM_SETFONT, (WPARAM)A.fonts.normal, TRUE);
}

static void createControls() {
    HINSTANCE in = GetModuleHandleW(nullptr);
    static const struct { int id; const wchar_t *name, *tip; } b[] = {
        {ID_OPEN, L"Open", L"Open a file (Ctrl+O)"},
        {ID_MENU, L"More options", L"Theme, shortcuts and about"},
        {ID_PLAY, L"Play", L"Play or pause (Space)"},
        {ID_PLAYSEL, L"Play selection", L"Play only the selection (P)"},
        {ID_LOOP, L"Loop selection", L"Loop the selection (L)"},
        {ID_PREVF, L"Previous frame", L"Previous frame (,)"},
        {ID_NEXTF, L"Next frame", L"Next frame (.)"},
        {ID_ZOUT, L"Zoom out", L"Zoom out (-, or mouse wheel)"},
        {ID_ZIN, L"Zoom in", L"Zoom in (+, or mouse wheel)"},
        {ID_ZSEL, L"Zoom to selection", L"Zoom to the selection (Z)"},
        {ID_ZFIT, L"Show whole file", L"Show the whole file (0)"},
        {ID_MUTE, L"Mute", L"Mute. Affects playback only, never the exported file"},
        {ID_SETSTART, L"Set start to playback position", L"Start the selection at the playback position (I)"},
        {ID_SETEND, L"Set end to playback position", L"End the selection at the playback position (O)"},
        {ID_WAVE, L"Waveform", L"Show the video's audio waveform (W)"},
        {ID_FAST, L"Fast, lossless", L"Copies the original data without re-encoding. Very fast, but video can only be cut at keyframes"},
        {ID_PRECISE, L"Precise", L"Cuts exactly at the selection and re-encodes where that is necessary"},
        {ID_FORMAT, L"Output format", L"Output format"},
        {ID_BROWSE, L"Choose where to save", L"Choose where to save"},
        {ID_EXPORT, L"Trim && Export", L"Export the selection (Ctrl+S)"},
        {ID_OPENOUT, L"Open file", L"Open the exported file"},
        {ID_SHOWOUT, L"Show in folder", L"Show the exported file in its folder"},
    };
    A.tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0, 0, A.wnd, nullptr, in, nullptr);
    SendMessageW(A.tip, TTM_SETMAXTIPWIDTH, 0, A.S(320));
    auto addTip = [&](HWND h, const wchar_t* s) {
        TOOLINFOW ti = {sizeof ti, TTF_IDISHWND | TTF_SUBCLASS, A.wnd, (UINT_PTR)h};
        ti.lpszText = (LPWSTR)s;
        SendMessageW(A.tip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    };
    // Created in tab order.
    for (int id = ID_OPEN; id < ID_LAST; id++) {
        HWND h = nullptr;
        if (id == ID_VOL) {
            h = CreateWindowExW(0, L"TrimmerVolume", L"Volume", WS_CHILD, 0, 0, 0, 0, A.wnd, (HMENU)(INT_PTR)id, in, nullptr);
            addTip(h, L"Playback volume. Never affects the exported file");
        } else if (id == ID_ESTART || id == ID_EEND || id == ID_EPATH) {
            h = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL, 0, 0, 0, 0, A.wnd, (HMENU)(INT_PTR)id, in, nullptr);
            SetWindowSubclass(h, editProc, id, 0);
            addTip(h, id == ID_EPATH ? L"Where the trimmed file is saved" : L"Type a time such as 1:23.456. Up and Down adjust it");
        } else {
            for (auto& d : b)
                if (d.id == id) {
                    h = CreateWindowExW(0, L"BUTTON", d.name, WS_CHILD | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0, A.wnd, (HMENU)(INT_PTR)id, in, nullptr);
                    SetWindowSubclass(h, buttonProc, id, 0);
                    addTip(h, d.tip);
                }
        }
        A.c(id) = h;
    }
}

// ------------------------------------------------------------------- menus

static void setFormat(const std::string& f) {
    currentFormat() = f;
    replan();
}
static void formatMenu() {
    HMENU m = CreatePopupMenu();
    std::string cur = currentFormat();
    std::vector<std::string> ids;
    auto add = [&](const std::string& id, const std::wstring& label) {
        ids.push_back(id);
        AppendMenuW(m, MF_STRING | (id == cur ? MF_CHECKED : 0), CMD_FMT + ids.size() - 1, label.c_str());
    };
    std::wstring ext = planExport(A.info, "original", A.precise).ext;
    for (auto& ch : ext) ch = towupper(ch);
    add("original", L"Original format (" + (ext.empty() ? ext : ext.substr(1)) + L")");
    if (A.info.hasVideo()) {
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        for (int i = 0; i < kFormatCount; i++)
            if (kFormats[i].video) add(kFormats[i].id, kFormats[i].label);
    }
    if (A.info.hasAudio()) {
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        if (A.info.hasVideo()) {
            AppendMenuW(m, MF_STRING | MF_GRAYED, 0, L"Extract audio as");
            add("audio", L"Original audio (" + codecLabel(A.info.acodec) + L")");
        }
        for (int i = 0; i < kFormatCount; i++)
            if (!kFormats[i].video) add(kFormats[i].id, kFormats[i].label);
    }
    RECT r;
    GetWindowRect(A.c(ID_FORMAT), &r);
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_BOTTOMALIGN, r.left, r.top, 0, A.wnd, nullptr);
    DestroyMenu(m);
    if (cmd >= CMD_FMT) setFormat(ids[cmd - CMD_FMT]);
}

static void showKeys() {
    MessageBoxW(A.wnd,
                L"Space\tPlay or pause\nP\tPlay the selection\nL\tLoop the selection\n\n"
                L"I / O\tSet selection start / end here\nCtrl+A\tSelect everything\n\n"
                L"Left / Right\tSeek 1 second\nShift+Left / Right\tSeek 10 seconds\n, / .\tPrevious / next frame (10 ms for audio)\nHome / End\tJump to beginning / end\n\n"
                L"Wheel, + / -\tZoom\nShift+Wheel\tPan (or drag with the middle button)\nZ / 0\tZoom to selection / show everything\nW\tVideo waveform on or off\n\n"
                L"Ctrl+O\tOpen a file\nCtrl+S\tExport the selection\nEsc\tCancel a drag, an edit or an export",
                L"Keyboard shortcuts", MB_OK);
}
static void moreMenu() {
    HMENU m = CreatePopupMenu(), th = CreatePopupMenu();
    AppendMenuW(th, MF_STRING, CMD_THEME_SYS, L"Follow Windows");
    AppendMenuW(th, MF_STRING, CMD_THEME_LIGHT, L"Light");
    AppendMenuW(th, MF_STRING, CMD_THEME_DARK, L"Dark");
    CheckMenuRadioItem(th, CMD_THEME_SYS, CMD_THEME_DARK, CMD_THEME_SYS + A.themeMode, MF_BYCOMMAND);
    AppendMenuW(m, MF_POPUP, (UINT_PTR)th, L"Theme");
    AppendMenuW(m, MF_STRING, CMD_KEYS, L"Keyboard shortcuts\tF1");
    AppendMenuW(m, MF_STRING, CMD_ABOUT, L"About Trimmer");
    RECT r;
    GetWindowRect(A.c(ID_MENU), &r);
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTALIGN, r.right, r.bottom, 0, A.wnd, nullptr);
    DestroyMenu(m);
    if (cmd >= CMD_THEME_SYS && cmd <= CMD_THEME_DARK) {
        A.themeMode = cmd - CMD_THEME_SYS;
        applyTheme();
    } else if (cmd == CMD_KEYS) {
        showKeys();
    } else if (cmd == CMD_ABOUT) {
        MessageBoxW(A.wnd, L"Trimmer 1.0\n\nA small audio and video trimmer. It never goes online.\n\n"
                           L"Media support by FFmpeg, with x264, x265, libvpx, dav1d, LAME, mpg123, Opus and Vorbis. "
                           L"Trimmer's own code is under the MIT licence. This package, with those libraries, is covered by the GNU GPL, version 2 or later; see the licenses folder.",
                    L"About Trimmer", MB_OK);
    }
}

// ------------------------------------------------------------------- input

static void zoomBy(double f) {
    if (!A.loaded) return;
    i64 p = A.player.position();
    bool vis = p >= A.tl.viewStart() && p <= A.tl.viewStart() + A.tl.viewSpan();
    A.tl.zoom(f, vis ? p : (i64)(A.tl.viewStart() + A.tl.viewSpan() / 2));
    invalidateTimeline();
}
static void zoomSelection() {
    if (!A.loaded) return;
    double len = (double)std::max<i64>(A.tl.selEnd - A.tl.selStart, A.tl.minSpan);
    A.tl.show(A.tl.selStart - len * .05, len * 1.1);
    invalidateTimeline();
}
static void toggleWave() {
    if (!A.loaded || !A.info.hasVideo() || !A.info.hasAudio()) return;
    A.videoWave = !A.videoWave;
    if (A.videoWave) A.wave.start(A.info, A.wnd, WM_APP_WAVE);
    else A.wave.stop();
    layout();
    invalidate();
    InvalidateRect(A.c(ID_WAVE), nullptr, FALSE);
}
static void toggleLoop() {
    A.loop = !A.loop;
    InvalidateRect(A.c(ID_LOOP), nullptr, FALSE);
    if (A.player.playing()) playFrom(A.player.position(), A.playingSel && A.loop);
}

static void command(int id) {
    switch (id) {
        case ID_OPEN: chooseFile(); break;
        case ID_MENU: moreMenu(); break;
        case ID_PLAY: togglePlay(); break;
        case ID_PLAYSEL: playSelection(); break;
        case ID_LOOP: toggleLoop(); break;
        case ID_PREVF: A.player.step(-1); updatePlayButton(); break;
        case ID_NEXTF: A.player.step(1); updatePlayButton(); break;
        case ID_ZOUT: zoomBy(1.6); break;
        case ID_ZIN: zoomBy(1 / 1.6); break;
        case ID_ZSEL: zoomSelection(); break;
        case ID_ZFIT: A.tl.show(0, (double)A.info.durationUs); invalidateTimeline(); break;
        case ID_MUTE: A.muted = !A.muted; applyVolume(); break;
        case ID_SETSTART: markStart(); break;
        case ID_SETEND: markEnd(); break;
        case ID_WAVE: toggleWave(); break;
        case ID_FAST: case ID_PRECISE:
            A.precise = id == ID_PRECISE;
            InvalidateRect(A.c(ID_FAST), nullptr, FALSE), InvalidateRect(A.c(ID_PRECISE), nullptr, FALSE);
            replan();
            break;
        case ID_FORMAT: formatMenu(); break;
        case ID_BROWSE: browseOutput(); break;
        case ID_EXPORT: startExport(); break;
        case ID_OPENOUT: ShellExecuteW(A.wnd, nullptr, A.lastOutput.c_str(), nullptr, folderOf(A.lastOutput).c_str(), SW_SHOWNORMAL); break;
        case ID_SHOWOUT:
            if (PIDLIST_ABSOLUTE p = ILCreateFromPathW(A.lastOutput.c_str())) {
                SHOpenFolderAndSelectItems(p, 0, nullptr, 0);
                ILFree(p);
            }
            break;
    }
}

static void endDrag(bool cancel) {
    auto d = A.drag;
    A.drag = App::DNone;
    KillTimer(A.wnd, TIMER_DRAG);
    if (GetCapture() == A.wnd) ReleaseCapture();
    if (cancel) {
        if (d == App::DSelect || d == App::DStart || d == App::DEnd) setSelection(A.saveStart, A.saveEnd);
    } else if (d == App::DSelect || d == App::DStart || d == App::DEnd) {
        requestCut();
    }
    invalidateTimeline();
}

static void dragTo(POINT p) {
    auto& T = A.tl;
    i64 at = T.timeAt(p.x);
    bool preview = A.info.hasVideo() && !A.player.playing();
    switch (A.drag) {
        case App::DPress:
            if (std::abs(p.x - A.dragFrom.x) < A.S(4)) return;
            A.drag = App::DSelect;
            [[fallthrough]];
        case App::DSelect:
            setSelection(A.dragAnchor, at, false);
            if (preview) seekTo(at);
            break;
        case App::DStart:
            setSelection(std::min(at, T.selEnd), T.selEnd, false);
            if (preview) seekTo(T.selStart);
            break;
        case App::DEnd:
            setSelection(T.selStart, std::max(at, T.selStart), false);
            if (preview) seekTo(T.selEnd);
            break;
        case App::DScrub: seekTo(at); break;
        case App::DPan:
            T.pan((A.dragLast.x - p.x) * T.usPerPixel());
            invalidateTimeline();
            break;
        case App::DOverview:
            T.show(T.overviewTime(p.x) - (double)A.dragAnchor, T.viewSpan());
            invalidateTimeline();
            break;
        default: break;
    }
    A.dragLast = p;
}

static void mouseDown(POINT p) {
    SetFocus(A.wnd);
    if (!A.loaded) {
        if (PtInRect(&A.rcContent, p) && !A.opening) chooseFile();
        return;
    }
    auto& T = A.tl;
    auto h = T.hit(p);
    if (h == Timeline::Nothing) return;
    A.dragFrom = A.dragLast = p;
    A.saveStart = T.selStart, A.saveEnd = T.selEnd;
    SetCapture(A.wnd);
    switch (h) {
        case Timeline::StartHandle: A.drag = App::DStart; break;
        case Timeline::EndHandle: A.drag = App::DEnd; break;
        case Timeline::Ruler:
            A.drag = App::DScrub;
            seekTo(T.timeAt(p.x));
            break;
        case Timeline::Overview: {
            A.drag = App::DOverview;
            i64 at = T.overviewTime(p.x);
            bool inside = at >= T.viewStart() && at <= T.viewStart() + T.viewSpan();
            A.dragAnchor = inside ? at - (i64)T.viewStart() : (i64)(T.viewSpan() / 2);
            dragTo(p);
            break;
        }
        default:
            A.drag = App::DPress;
            A.dragAnchor = T.timeAt(p.x);
            seekTo(A.dragAnchor);
    }
    if (A.drag != App::DOverview && A.drag != App::DPan) SetTimer(A.wnd, TIMER_DRAG, 30, nullptr);
    invalidateTimeline();
}

static void autoPan() {  // keep moving while a drag is held beyond the edge
    POINT p;
    GetCursorPos(&p);
    ScreenToClient(A.wnd, &p);
    RECT w = A.tl.waveRect();
    int over = p.x < w.left ? p.x - w.left : p.x > w.right ? p.x - w.right : 0;
    if (!over || !A.tl.zoomed() || A.drag == App::DPress) return;
    double before = A.tl.viewStart();
    A.tl.pan(std::clamp(over / (double)A.S(80), -1.0, 1.0) * A.tl.viewSpan() * .06);
    if (A.tl.viewStart() != before) dragTo(p), invalidateTimeline();
}

static void escape() {
    if (A.drag != App::DNone) endDrag(true);
    else if (A.exporting) cancelExport();
    else if (A.player.playing()) togglePlay();
    else if (A.statusKind) clearStatus(), invalidate();
}

// Keyboard shortcuts. Returns true when the key was used.
static bool shortcut(const MSG& m) {
    if (m.message != WM_KEYDOWN && m.message != WM_SYSKEYDOWN) return false;
    if (m.hwnd != A.wnd && !IsChild(A.wnd, m.hwnd)) return false;
    bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0, alt = GetKeyState(VK_MENU) < 0;
    HWND f = GetFocus();
    bool editing = f == A.c(ID_ESTART) || f == A.c(ID_EEND) || f == A.c(ID_EPATH);
    WPARAM k = m.wParam;
    if (alt) return false;

    if (ctrl && !shift && k == 'O') return chooseFile(), true;
    if (ctrl && !shift && k == 'S') {
        if (!A.exporting) startExport();
        return true;
    }
    if (k == VK_F1) return showKeys(), true;
    if (k == VK_TAB && !ctrl) {
        SendMessageW(A.wnd, WM_CHANGEUISTATE, MAKEWPARAM(UIS_CLEAR, UISF_HIDEFOCUS), 0);
        if (HWND n = GetNextDlgTabItem(A.wnd, f == A.wnd ? nullptr : f, shift)) SetFocus(n);
        return true;
    }
    if (editing) return false;  // everything else belongs to the text box
    if (k == VK_ESCAPE) return escape(), true;
    if (k == VK_RETURN && f != A.wnd && IsChild(A.wnd, f)) {
        A.keyClick = true;
        SendMessageW(f, BM_CLICK, 0, 0);
        A.keyClick = false;
        return true;
    }
    if (!A.loaded) return false;
    if (ctrl) {
        if (k == 'A') return setSelection(0, A.info.durationUs), true;
        return false;
    }
    bool rep = (m.lParam & 0x40000000) != 0;
    i64 pos = A.player.position();
    switch (k) {
        case VK_SPACE: if (!rep) togglePlay(); return true;
        case 'P': if (!rep) playSelection(); return true;
        case 'L': if (!rep) toggleLoop(); return true;
        case 'I': markStart(); return true;
        case 'O': markEnd(); return true;
        case 'W': if (!rep) toggleWave(); return true;
        case 'Z': zoomSelection(); return true;
        case '0': case VK_NUMPAD0: command(ID_ZFIT); return true;
        case VK_OEM_PLUS: case VK_ADD: zoomBy(1 / 1.6); return true;
        case VK_OEM_MINUS: case VK_SUBTRACT: zoomBy(1.6); return true;
        case VK_LEFT: seekTo(pos - (shift ? 10 : 1) * SEC, true); return true;
        case VK_RIGHT: seekTo(pos + (shift ? 10 : 1) * SEC, true); return true;
        case VK_HOME: seekTo(0, true); return true;
        case VK_END: seekTo(A.info.durationUs, true); return true;
        case VK_OEM_COMMA: case VK_OEM_PERIOD: {
            int d = k == VK_OEM_PERIOD ? 1 : -1;
            if (A.info.hasVideo()) A.player.step(d), updatePlayButton();
            else seekTo(pos + d * 10000, true);
            return true;
        }
    }
    return false;
}

// ------------------------------------------------------------ window procedure

static LRESULT CALLBACK wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
        case WM_CREATE:
            A.wnd = h;
            A.dpi = GetDpiForWindow(h);
            if (int d = GetEnvironmentVariableW(L"TRIMMER_DPI", nullptr, 0) ? _wtoi(_wgetenv(L"TRIMMER_DPI")) : 0) A.dpi = std::clamp(d, 96, 480);  // for testing
            createControls();
            applyFonts();
            applyTheme();
            applyVolume();
            enableControls();
            setText(A.c(ID_FORMAT), L"Original format");
            SendMessageW(h, WM_CHANGEUISTATE, MAKEWPARAM(UIS_SET, UISF_HIDEFOCUS), 0);
            DragAcceptFiles(h, TRUE);
            return 0;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: onPaint(); return 0;
        case WM_SIZE:
            if (w != SIZE_MINIMIZED) layout(), invalidate();
            return 0;
        case WM_GETMINMAXINFO: {
            auto i = (MINMAXINFO*)l;
            i->ptMinTrackSize = {A.S(680), A.S(A.videoLayout ? 420 : 320)};
            return 0;
        }
        case WM_DPICHANGED: {
            A.dpi = HIWORD(w);
            applyFonts();
            SendMessageW(A.tip, TTM_SETMAXTIPWIDTH, 0, A.S(320));
            auto r = (RECT*)l;
            SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            layout();
            invalidate();
            return 0;
        }
        case WM_SETTINGCHANGE:
            if (l && !lstrcmpiW((LPCWSTR)l, L"ImmersiveColorSet") && A.themeMode == 0) applyTheme();
            return 0;
        case WM_CTLCOLOREDIT: case WM_CTLCOLORSTATIC: {
            bool on = IsWindowEnabled((HWND)l) != 0;
            SetTextColor((HDC)w, on ? A.th.text : A.th.disabled);
            SetBkColor((HDC)w, on ? A.th.field : A.th.bg);
            if (on) return (LRESULT)A.fieldBrush;
            SetDCBrushColor((HDC)w, A.th.bg);
            return (LRESULT)GetStockObject(DC_BRUSH);
        }
        case WM_DRAWITEM: drawButton((DRAWITEMSTRUCT*)l); return TRUE;
        case WM_COMMAND: {
            int id = LOWORD(w), code = HIWORD(w);
            if (id == ID_EPATH && code == EN_CHANGE && !A.settingPath) A.autoPath = false;
            if (l && (code == BN_CLICKED || code == BN_DBLCLK) && id != ID_EPATH && id != ID_ESTART && id != ID_EEND) {
                if (!A.keyClick) SetFocus(h);  // the mouse never leaves focus on a button
                command(id);
            }
            return 0;
        }
        case WM_LBUTTONDOWN: mouseDown({GET_X_LPARAM(l), GET_Y_LPARAM(l)}); return 0;
        case WM_LBUTTONDBLCLK: return 0;
        case WM_MBUTTONDOWN: {
            POINT p = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            RECT b = A.tl.bounds();
            if (A.loaded && A.drag == App::DNone && PtInRect(&b, p)) {
                A.drag = App::DPan, A.dragLast = p;
                SetCapture(h);
            }
            return 0;
        }
        case WM_MOUSEMOVE: {
            POINT p = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            if (A.drag != App::DNone) return dragTo(p), 0;
            auto n = A.loaded ? A.tl.hit(p) : Timeline::Nothing;
            if (n != A.hot) {
                bool vis = n == Timeline::StartHandle || n == Timeline::EndHandle || n == Timeline::Overview || A.hot == Timeline::StartHandle ||
                           A.hot == Timeline::EndHandle || A.hot == Timeline::Overview;
                A.hot = n;
                if (vis) invalidateTimeline();
            }
            TRACKMOUSEEVENT tm = {sizeof tm, TME_LEAVE, h, 0};
            TrackMouseEvent(&tm);
            return 0;
        }
        case WM_MOUSELEAVE:
            if (A.hot != Timeline::Nothing) A.hot = Timeline::Nothing, invalidateTimeline();
            return 0;
        case WM_LBUTTONUP: case WM_MBUTTONUP:
            if (A.drag != App::DNone && (m == WM_MBUTTONUP) == (A.drag == App::DPan)) endDrag(false);
            return 0;
        case WM_CAPTURECHANGED:
            if (A.drag != App::DNone && (HWND)l != h) endDrag(false);
            return 0;
        case WM_SETCURSOR:
            if ((HWND)w == h && LOWORD(l) == HTCLIENT) {
                POINT p;
                GetCursorPos(&p);
                ScreenToClient(h, &p);
                auto n = A.loaded ? A.tl.hit(p) : Timeline::Nothing;
                bool hand = !A.loaded && PtInRect(&A.rcContent, p);
                SetCursor(LoadCursorW(nullptr, n == Timeline::StartHandle || n == Timeline::EndHandle ? IDC_SIZEWE : hand ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;
        case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL: {
            POINT p = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            double d = GET_WHEEL_DELTA_WPARAM(w) / 120.0;
            RECT v;
            GetWindowRect(A.c(ID_VOL), &v);
            if (PtInRect(&v, p)) {
                A.volume = std::clamp(A.volume + (float)d * .05f, 0.f, 1.f), A.muted = false;
                applyVolume();
                return 0;
            }
            if (!A.loaded) return 0;
            ScreenToClient(h, &p);
            if (m == WM_MOUSEHWHEEL) A.tl.pan(d * A.tl.viewSpan() * .1);
            else if (GetKeyState(VK_SHIFT) < 0) A.tl.pan(-d * A.tl.viewSpan() * .1);
            else A.tl.zoom(std::pow(1.25, -d), A.tl.timeAt(p.x));
            invalidateTimeline();
            return 0;
        }
        case WM_DROPFILES: {
            HDROP d = (HDROP)w;
            UINT n = DragQueryFileW(d, 0, nullptr, 0);
            std::wstring p(n, 0);
            DragQueryFileW(d, 0, &p[0], n + 1);
            DragFinish(d);
            SetForegroundWindow(h);
            openFile(p);
            return 0;
        }
        case WM_COPYDATA: {  // a path handed over by another program or a script
            auto c = (COPYDATASTRUCT*)l;
            if (c->dwData == 0x5452494D && c->cbData >= 2) openFile(std::wstring((const wchar_t*)c->lpData, c->cbData / 2));
            return TRUE;
        }
        case WM_TIMER:
            if (w == TIMER_PLAY) drawPosition();
            else if (w == TIMER_CUT) startCutSearch();
            else if (w == TIMER_DRAG) autoPan();
            else if (w == TIMER_EXPORT) A.dirtyAll = true, InvalidateRect(h, &A.rcStatus, FALSE);
            return 0;
        case WM_APP_OPENED: onOpened((OpenResult*)l); return 0;
        case WM_APP_WAVE:
            // The decoded length is the true one when a header was wrong.
            if (w == 1 && A.loaded && !A.info.hasVideo() && A.wave.finished() && A.wave.rate()) {
                i64 real = toUs(A.wave.lastSample(), A.wave.rate());
                if (real > 1000 && llabs(real - A.info.durationUs) > 20000) {
                    bool whole = A.tl.selEnd == A.info.durationUs;
                    A.info.durationUs = A.tl.duration = real;
                    A.tl.show(A.tl.viewStart(), A.tl.zoomed() ? A.tl.viewSpan() : (double)real);
                    setSelection(std::min(A.tl.selStart, real), whole ? real : std::min(A.tl.selEnd, real));
                    invalidate();
                }
            }
            invalidateTimeline();
            return 0;
        case WM_APP_PLAYER:
            if (w == Player::Ended && A.player.ended(l)) updatePlayButton(), drawPosition();
            else if (w == Player::FrameShown && A.drag == App::DNone && A.player.settle(l)) drawPosition();
            else if (w == Player::NoVideo) A.status = L"The video cannot be previewed on this computer, but it can still be trimmed.", A.statusKind = 2, invalidate();
            return 0;
        case WM_APP_CUT: {
            std::unique_ptr<CutResult> r((CutResult*)l);
            if (r->gen != A.cutGen || !A.loaded) return 0;
            A.cutPending = false;
            A.cut = r->cut;
            A.tl.showCut = A.cut.valid && A.plan.copiesVideo();
            A.tl.cutStart = A.cut.start, A.tl.cutEnd = A.cut.end;
            invalidate();
            return 0;
        }
        case WM_APP_EXPORTED: onExported((ExportDone*)l); return 0;
        case WM_CLOSE:
            if (A.exporting) {
                if (MessageBoxW(h, L"An export is still running. Cancel it and close?", L"Trimmer", MB_ICONQUESTION | MB_YESNO | MB_DEFBUTTON2) != IDYES) return 0;
                if (A.exporting) {
                    A.quitAfterExport = true;
                    cancelExport();
                    return 0;
                }
            }
            DestroyWindow(h);
            return 0;
        case WM_DESTROY:
            saveSettings();
            closeMedia();
            if (A.openAbort) *A.openAbort = true;
            PostQuitMessage(0);
            return 0;
        case WM_ENDSESSION:
            if (w) {
                cancelExport();
                if (A.exporter.joinable()) A.exporter.join();  // removes the partial file
                saveSettings();
            }
            return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE in, HINSTANCE, LPWSTR, int show) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    INITCOMMONCONTROLSEX ic = {sizeof ic, ICC_BAR_CLASSES};
    InitCommonControlsEx(&ic);
    loadSettings();

    WNDCLASSEXW wc = {sizeof wc, CS_DBLCLKS, wndProc, 0, 0, in};
    wc.hIcon = (HICON)LoadImageW(in, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    wc.hIconSm = (HICON)LoadImageW(in, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"TrimmerWindow";
    RegisterClassExW(&wc);
    WNDCLASSEXW vc = {sizeof vc, 0, videoProc, 0, 0, in};
    vc.hCursor = wc.hCursor;
    vc.lpszClassName = L"TrimmerVideo";
    RegisterClassExW(&vc);
    vc.lpfnWndProc = volumeProc;
    vc.lpszClassName = L"TrimmerVolume";
    RegisterClassExW(&vc);

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    int px = getInt(L"X", INT_MIN), py = getInt(L"Y", INT_MIN);
    POINT at = {px == INT_MIN ? 0 : px + 40, py == INT_MIN ? 0 : py + 10};
    bool placed = px != INT_MIN && py != INT_MIN && MonitorFromPoint(at, MONITOR_DEFAULTTONULL);
    HMONITOR mon = MonitorFromPoint(at, MONITOR_DEFAULTTOPRIMARY);
    HWND h = CreateWindowExW(0, wc.lpszClassName, L"Trimmer", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, placed ? px : CW_USEDEFAULT, placed ? py : CW_USEDEFAULT,
                             A.sizeAudio.cx, A.sizeAudio.cy, nullptr, nullptr, in, nullptr);
    if (!h) return 1;
    MONITORINFO mi = {sizeof mi};
    GetMonitorInfoW(mon, &mi);
    SetWindowPos(h, nullptr, 0, 0, std::min<int>(A.S(A.sizeAudio.cx), mi.rcWork.right - mi.rcWork.left),
                 std::min<int>(A.S(A.sizeAudio.cy), mi.rcWork.bottom - mi.rcWork.top), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(h, show == SW_SHOWNORMAL && getInt(L"Maximized", 0) ? SW_SHOWMAXIMIZED : show);
    UpdateWindow(h);
    if (argc > 1) openFile(argv[1]);
    LocalFree(argv);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (shortcut(m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (A.exporter.joinable()) cancelExport(), A.exporter.join();
    A.fonts.destroy();
    CoUninitialize();
    // Detached probe threads may still be inside a slow drive; do not wait for them.
    ExitProcess((UINT)m.wParam);
}
