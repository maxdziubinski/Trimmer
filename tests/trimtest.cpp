// Command-line access to the same engine the application uses, for automated tests.
//   trimtest probe  <file>
//   trimtest cut    <file> <startUs> <endUs>
//   trimtest export <in> <out> <startUs> <endUs> <fast|precise> <format> [cancelAfterMs]
//   trimtest wave   <file>                   peaks, timing and memory
//   trimtest detail <file> <startUs>         sample-level peaks at a position
//   trimtest play   <file> <fromUs> <untilUs> <loop 0|1> <wallMs>
//   trimtest frames <file> <us> ...          seek accuracy and stepping
//   trimtest churn  <file> <count>           open/play/close repeatedly
#include "exporter.h"
#include "player.h"
#include "waveform.h"
#include <audiopolicy.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <psapi.h>
#include <dbghelp.h>
#pragma comment(lib, "dbghelp.lib")
#include <objbase.h>
#include <cstdio>

static size_t privateBytes() {
    PROCESS_MEMORY_COUNTERS_EX p = {sizeof p};
    GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&p, sizeof p);
    return p.PrivateUsage;
}
static double cpuMs() {
    FILETIME c, e, k, u;
    GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
    auto v = [](FILETIME f) { return ((i64)f.dwHighDateTime << 32 | f.dwLowDateTime) / 1e4; };
    return v(k) + v(u);
}
static DWORD handles() { DWORD n = 0; GetProcessHandleCount(GetCurrentProcess(), &n); return n; }

// Level Windows measures for this process alone, whatever else is playing.
static float sessionPeak() {
    using Microsoft::WRL::ComPtr;
    ComPtr<IMMDeviceEnumerator> en; ComPtr<IMMDevice> dev; ComPtr<IAudioSessionManager2> mgr; ComPtr<IAudioSessionEnumerator> list;
    int n = 0;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) || FAILED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) ||
        FAILED(dev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, (void**)mgr.GetAddressOf())) || FAILED(mgr->GetSessionEnumerator(&list)) || FAILED(list->GetCount(&n))) return -1;
    for (int i = 0; i < n; i++) {
        ComPtr<IAudioSessionControl> c; ComPtr<IAudioSessionControl2> c2; ComPtr<IAudioMeterInformation> m;
        DWORD pid = 0; float v = 0;
        if (SUCCEEDED(list->GetSession(i, &c)) && SUCCEEDED(c.As(&c2)) && SUCCEEDED(c2->GetProcessId(&pid)) && pid == GetCurrentProcessId() && SUCCEEDED(c.As(&m)) && SUCCEEDED(m->GetPeakValue(&v))) return v;
    }
    return -1;
}

static unsigned g_shown = 0, g_ended = 0;
static LPARAM g_seq = 0;
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_APP) {
        if (w == Player::FrameShown) g_shown++, g_seq = l;
        if (w == Player::Ended) g_ended++, g_seq = l;
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
static void pumpFor(int ms) {
    i64 t0 = nowUs();
    MSG m;
    do {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 5, QS_ALLINPUT);
    } while (nowUs() - t0 < ms * 1000LL);
}
static bool waitShown(unsigned before, int ms = 5000) {
    for (i64 t0 = nowUs(); g_shown == before && nowUs() - t0 < ms * 1000LL;) pumpFor(1);
    return g_shown != before;
}

static LONG WINAPI onCrash(EXCEPTION_POINTERS* e) {
    HANDLE p = GetCurrentProcess();
    SymInitialize(p, nullptr, TRUE);
    CONTEXT c = *e->ContextRecord;
    STACKFRAME64 f = {};
    f.AddrPC.Offset = c.Rip, f.AddrStack.Offset = c.Rsp, f.AddrFrame.Offset = c.Rbp;
    f.AddrPC.Mode = f.AddrStack.Mode = f.AddrFrame.Mode = AddrModeFlat;
    printf("CRASH %08lx at %p\n", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress);
    for (int i = 0; i < 24 && StackWalk64(IMAGE_FILE_MACHINE_AMD64, p, GetCurrentThread(), &f, &c, nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr); i++) {
        char b[sizeof(SYMBOL_INFO) + 256] = {};
        auto s = (SYMBOL_INFO*)b;
        s->SizeOfStruct = sizeof(SYMBOL_INFO), s->MaxNameLen = 255;
        DWORD64 d = 0;
        IMAGEHLP_MODULE64 m = {sizeof m};
        SymGetModuleInfo64(p, f.AddrPC.Offset, &m);
        IMAGEHLP_LINE64 l = {sizeof l};
        DWORD ld = 0;
        SymFromAddr(p, f.AddrPC.Offset, &d, s);
        BOOL hl = SymGetLineFromAddr64(p, f.AddrPC.Offset, &ld, &l);
        printf("  %s!%s+0x%llx (+0x%llx) %s:%lu\n", m.ModuleName, s->Name, d, f.AddrPC.Offset - m.BaseOfImage, hl ? l.FileName : "", hl ? l.LineNumber : 0);
    }
    fflush(stdout);
    TerminateProcess(p, 0xC0000005);
    return 0;
}

int wmain(int argc, wchar_t** argv) {
    SetUnhandledExceptionFilter(onCrash);
    if (argc < 3) return 2;
    if (!loadMediaLibs()) return puts("libs missing"), 3;
    std::wstring cmd = argv[1], file = argv[2];
    Abort abort{false};
    MediaInfo info;
    std::wstring err;
    i64 t0 = nowUs();
    int r = probeMedia(file, info, err, &abort);
    double probeMs = (nowUs() - t0) / 1000.0;
    if (r < 0) {
        printf("{\"ok\":false,\"error\":\"%s\"}\n", utf8(err).c_str());
        return 1;
    }
    if (cmd == L"probe") {
        printf("{\"ok\":true,\"ms\":%.1f,\"duration\":%lld,\"start\":%lld,\"video\":%d,\"audio\":%d,\"w\":%d,\"h\":%d,\"rot\":%d,\"fps\":%.3f,\"streams\":%zu,\"vcodec\":\"%s\",\"acodec\":\"%s\"}\n",
               probeMs, info.durationUs, info.startUs, info.video, info.audio, info.width, info.height, info.rotation, info.fps, info.streams.size(),
               avcodec_get_name(info.vcodec), avcodec_get_name(info.acodec));
        return 0;
    }
    if (cmd == L"cut") {
        t0 = nowUs();
        CutPoints c = findCutPoints(info, _wtoi64(argv[3]), _wtoi64(argv[4]), &abort);
        printf("{\"valid\":%d,\"start\":%lld,\"end\":%lld,\"ms\":%.1f}\n", c.valid, c.start, c.end, (nowUs() - t0) / 1000.0);
        return 0;
    }
    if (cmd == L"export" && argc >= 8) {
        ExportSettings s;
        s.output = argv[3];
        s.start = _wtoi64(argv[4]);
        s.end = _wtoi64(argv[5]);
        if (s.end <= 0) s.end = info.durationUs;
        s.precise = !wcscmp(argv[6], L"precise");
        s.format = utf8(argv[7]);
        if (s.output == L"auto") s.output = file + L".out" + planExport(info, s.format, s.precise).ext;
        std::atomic<int> prog{0};
        std::thread killer;
        std::atomic<bool> done{false};
        i64 cancelAt = 0;
        if (argc > 8) killer = std::thread([&] { for (int i = _wtoi(argv[8]); i > 0 && !done; i -= 5) Sleep(5); cancelAt = nowUs(); abort = true; });
        std::wstring temp;
        t0 = nowUs();
        ExportResult e = runExport(info, s, &abort, &prog, &temp);
        i64 t1 = nowUs();
        done = true;
        if (killer.joinable()) killer.join();
        printf("{\"ok\":%d,\"cancelled\":%d,\"ms\":%.1f,\"cancelLatencyMs\":%.1f,\"start\":%lld,\"end\":%lld,\"vcopy\":%d,\"acopy\":%d,\"gapless\":%d,\"droppedSubs\":%d,\"peakMB\":%.1f,\"temp\":%d,\"error\":\"%s\"}\n",
               e.ok, e.cancelled, (t1 - t0) / 1000.0, cancelAt ? (t1 - cancelAt) / 1000.0 : 0.0, e.start, e.end, e.videoCopied, e.audioCopied, e.gapless, e.droppedSubs,
               [] { PROCESS_MEMORY_COUNTERS p = {sizeof p}; GetProcessMemoryInfo(GetCurrentProcess(), &p, sizeof p); return p.PeakPagefileUsage / 1048576.0; }(), !temp.empty(), utf8(e.error).c_str());
        return e.ok ? 0 : 1;
    }

    WNDCLASSW wc = {};
    wc.lpfnWndProc = proc;
    wc.lpszClassName = L"trimtest";
    RegisterClassW(&wc);
    HWND h = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"trimtest", L"", WS_POPUP, 0, 0, 640, 360, nullptr, nullptr, nullptr, nullptr);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    if (cmd == L"wave" || cmd == L"detail") {
        size_t m0 = privateBytes(), peak = 0;
        Waveform w;
        t0 = nowUs();
        w.start(info, h, WM_APP);
        double first = 0;
        while (!w.finished() && nowUs() - t0 < 300 * SEC) {
            pumpFor(5);
            if (!first && w.samplesDone() > 0) first = (nowUs() - t0) / 1000.0;
            peak = std::max(peak, privateBytes());
        }
        double ms = (nowUs() - t0) / 1000.0;
        printf("{\"finished\":%d,\"firstMs\":%.1f,\"ms\":%.1f,\"seconds\":%.3f,\"level\":%d,\"peakBytes\":%zu,\"addedMB\":%.1f", (int)w.finished(), first, ms,
               w.lastSample() / (double)w.rate(), w.peakLevel(), w.memoryBytes(), (double)(peak - std::min(peak, m0)) / 1048576.0);
        if (cmd == L"detail") {
            i64 s = toSamples(_wtoi64(argv[3]), w.rate());
            t0 = nowUs();
            w.requestDetail(s, s + 512, 1);
            Waveform::Peak p[512];
            for (int i = 0; i < 400; i++) {
                pumpFor(5);
                w.columns((double)s, 1, 512, p);
                bool fine = false;
                for (int k = 1; k < 64; k++) fine |= p[k].hi != p[0].hi;
                if (fine) break;
            }
            printf(",\"detailMs\":%.1f,\"first\":[", (nowUs() - t0) / 1000.0);
            for (int k = 0; k < 16; k++) printf("%s%d", k ? "," : "", p[k].hi);
            printf("]");
        }
        printf("}\n");
        return 0;
    }

    HWND v = nullptr;
    auto makeVideo = [&] {
        if (info.hasVideo()) v = CreateWindowExW(0, L"trimtest", L"", WS_CHILD | WS_VISIBLE, 0, 0, 640, 360, h, nullptr, nullptr, nullptr);
    };
    if (cmd == L"meter") {
        Player p;
        p.open(info, nullptr, h, WM_APP);
        printf("{\"peaks\":[");
        for (float v : {0.f, 0.1f, 0.2f}) {
            p.setVolume(v);
            p.play(5000000, info.durationUs, false, 0);
            float top = 0;
            pumpFor(300);
            for (int i = 0; i < 40; i++) pumpFor(15), top = std::max(top, sessionPeak());
            printf("%s%.5f", v ? "," : "", top);
        }
        printf("]}\n");
        return 0;
    }
    if (cmd == L"play") {
        makeVideo();
        Player p;
        p.open(info, v, h, WM_APP);
        p.setVolume(0);
        if (v) p.redraw(640, 360, 0);
        i64 from = _wtoi64(argv[3]), until = _wtoi64(argv[4]);
        if (until <= 0) until = info.durationUs;
        double c0 = cpuMs();
        t0 = nowUs();
        p.play(from, until, _wtoi(argv[5]) != 0, from);
        i64 started = 0, last = from, wraps = 0, maxSkew = 0, tick = t0, maxGap = 0, reached = 0;  // the last three tell a stalled PC from a stalled player
        double endMs = 0;
        int wall = _wtoi(argv[6]);
        while (nowUs() - t0 < wall * 1000LL) {
            pumpFor(4);
            i64 pos = p.position();
            if (!started && pos > from) started = nowUs();
            if (pos < last - 1000) wraps++;
            last = pos;
            i64 now = nowUs();
            maxGap = std::max(maxGap, now - tick), tick = now;
            if (!reached && pos >= until) reached = now;
            if (v && started && nowUs() - started > SEC / 2) maxSkew = std::max(maxSkew, pos - p.shownFrame() > 0 && wraps == 0 ? pos - p.shownFrame() : 0);
            if (g_ended) { endMs = (nowUs() - t0) / 1000.0; p.ended(g_seq); break; }
        }
        double el = (nowUs() - t0) / 1000.0;
        printf("{\"startupMs\":%.1f,\"ended\":%u,\"endMs\":%.1f,\"pos\":%lld,\"shown\":%lld,\"wraps\":%lld,\"maxLagMs\":%.1f,\"reachedMs\":%.1f,\"uiStallMs\":%.1f,\"cpuPct\":%.2f,\"hw\":%d,\"privateMB\":%.1f}\n",
               started ? (started - t0) / 1000.0 : -1, g_ended, endMs, p.position(), p.shownFrame(), wraps, maxSkew / 1000.0, reached ? (reached - t0) / 1000.0 : 0.0, maxGap / 1000.0, (cpuMs() - c0) / el * 100, p.usingHardware(),
               privateBytes() / 1048576.0);
        p.pause();
        c0 = cpuMs();
        t0 = nowUs();
        Sleep(1000);
        fprintf(stderr, "paused cpu %.2f%%\n", (cpuMs() - c0) / ((nowUs() - t0) / 1000.0) * 100);
        return 0;
    }
    if (cmd == L"frames") {
        makeVideo();
        Player p;
        p.open(info, v, h, WM_APP);
        p.redraw(640, 360, 0);
        printf("{\"seeks\":[");
        for (int i = 3; i < argc; i++) {
            i64 to = _wtoi64(argv[i]);
            unsigned b = g_shown;
            t0 = nowUs();
            p.seek(to);
            bool ok = waitShown(b);
            printf("%s[%lld,%lld,%.1f,%d]", i > 3 ? "," : "", to, p.shownFrame(), (nowUs() - t0) / 1000.0, ok);
            p.settle(g_seq);
        }
        printf("],\"steps\":[");
        for (int i = 0; i < 6; i++) {
            unsigned b = g_shown;
            t0 = nowUs();
            p.step(i < 3 ? 1 : -1);
            waitShown(b, 1000);
            printf("%s[%lld,%.1f]", i ? "," : "", p.shownFrame(), (nowUs() - t0) / 1000.0);
        }
        // rapid scrubbing: how often does the picture update?
        i64 lastShown = -1;
        int updates = 0;
        t0 = nowUs();
        for (int i = 0; i < 100; i++) {
            p.seek(info.durationUs * i / 100);
            pumpFor(8);
            if (p.shownFrame() != lastShown) updates++, lastShown = p.shownFrame();
        }
        printf("],\"scrubUpdatesPerSec\":%.1f,\"hw\":%d}\n", updates / ((nowUs() - t0) / 1e6), p.usingHardware());
        return 0;
    }
    if (cmd == L"churn") {
        int n = _wtoi(argv[3]);
        srand(GetCurrentProcessId());
        size_t base = 0;
        DWORD h0 = 0;
        for (int i = 0; i < n; i++) {
            MediaInfo mi;
            probeMedia(file, mi, err, &abort);
            makeVideo();
            {
                Player p;
                Waveform w;
                p.open(mi, v, h, WM_APP);
                p.setVolume(0);
                if (v) p.redraw(640, 360, 0);
                if (mi.hasAudio() && !(argc > 5)) w.start(mi, h, WM_APP);
                p.play(mi.durationUs / 3, mi.durationUs, false, 0);
                // Random moments, to catch shutdown at every stage of starting up.
                pumpFor(rand() % 120);
                if (rand() % 3) p.seek(mi.durationUs * (rand() % 100) / 100);
                if (rand() % 3 == 0) p.step(rand() % 5 - 2);
                if (rand() % 3 == 0) p.play(0, mi.durationUs / 2, rand() % 2 != 0, 0);
                pumpFor(rand() % 40);
            }
            if (v) DestroyWindow(v);
            if (argc > 4 && i % (n / 8) == 0) fprintf(stderr, "%d:%.1f ", i, privateBytes() / 1048576.0);
            if (i == std::min(n / 3, 10)) base = privateBytes(), h0 = handles();
        }
        printf("{\"cycles\":%d,\"warmMB\":%.2f,\"endMB\":%.2f,\"warmHandles\":%lu,\"endHandles\":%lu}\n", n, base / 1048576.0, privateBytes() / 1048576.0, h0, handles());
        return 0;
    }
    return 2;
}
