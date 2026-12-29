#include "timeline.h"
#include <cmath>

std::wstring formatTime(i64 us, i64 total) {
    if (us < 0) us = 0;
    i64 ms = (us + 500) / 1000;
    int h = (int)(ms / 3600000), m = (int)(ms / 60000 % 60), s = (int)(ms / 1000 % 60), k = (int)(ms % 1000);
    wchar_t b[48];
    if (h || total >= 3600 * SEC) swprintf_s(b, L"%d:%02d:%02d.%03d", h, m, s, k);
    else swprintf_s(b, L"%d:%02d.%03d", m, s, k);
    return b;
}

// Accepts 83.5, 1:23.5, 1:02:03.456; comma works as the decimal mark.
bool parseTime(const std::wstring& in, i64& us) {
    i64 whole = 0, field = 0, frac = 0, scale = SEC;
    int colons = 0, digits = 0;
    bool dot = false, any = false;
    for (wchar_t c : in) {
        if (c == L' ' || c == L'\t') continue;
        if (c >= L'0' && c <= L'9') {
            any = true;
            if (dot) {
                if (scale > 1) scale /= 10, frac += (c - L'0') * scale;
            } else {
                if (++digits > 7) return false;
                field = field * 10 + (c - L'0');
            }
        } else if (c == L':' && !dot && colons < 2) {
            whole = (whole + field) * 60;
            field = 0, digits = 0;
            colons++;
        } else if ((c == L'.' || c == L',') && !dot) {
            dot = true;
        } else {
            return false;
        }
    }
    us = (whole + field) * SEC + frac;
    return any;
}

void Timeline::reset(i64 dur, i64 minimum) {
    duration = dur;
    minSpan = std::min(dur, std::max<i64>(minimum, 1));
    selStart = 0;
    selEnd = dur;
    showCut = false;
    start_ = 0;
    span_ = (double)std::max<i64>(dur, 1);
}

void Timeline::place(RECT r, int dpi) {
    dpi_ = dpi;
    all_ = r;
    int side = S(12), bar = S(8), gap = S(5);
    ruler_ = {r.left + side, r.top, r.right - side, r.top + S(20)};
    over_ = {r.left + side, r.bottom - bar, r.right - side, r.bottom};
    wave_ = {r.left + side, ruler_.bottom, r.right - side, std::max<LONG>(over_.top - gap, ruler_.bottom + 1)};
}

void Timeline::show(double s, double span) {
    double d = (double)std::max<i64>(duration, 1);
    span_ = std::clamp(span, (double)std::max<i64>(minSpan, 1), d);
    start_ = std::clamp(s, 0.0, d - span_);
}
void Timeline::zoom(double factor, i64 around) {
    double f = std::clamp((around - start_) / span_, 0.0, 1.0);
    double span = std::clamp(span_ * factor, (double)std::max<i64>(minSpan, 1), (double)std::max<i64>(duration, 1));
    show(around - f * span, span);
}
void Timeline::ensureVisible(i64 us) {
    if (us < start_ || us > start_ + span_) show(us - span_ * 0.08, span_);
}

int Timeline::xOf(i64 us) const {
    double x = wave_.left + (us - start_) / span_ * width();
    return (int)std::clamp(std::floor(x + .5), -1e6, 1e6);
}
i64 Timeline::timeAt(int x) const {
    double t = start_ + (double)(x - wave_.left) / std::max(1, width()) * span_;
    return (i64)std::clamp(t + .5, 0.0, (double)duration);
}
i64 Timeline::overviewTime(int x) const {
    return (i64)((double)(x - over_.left) / std::max(1L, over_.right - over_.left) * (double)duration);
}

Timeline::Hit Timeline::hit(POINT p) const {
    if (!duration || !PtInRect(&all_, p)) return Nothing;
    if (p.y >= over_.top - S(2)) return Overview;
    int a = xOf(selStart), b = xOf(selEnd), near_ = S(5), tab = S(11);
    bool grip = p.y < ruler_.bottom + S(14) || p.y > wave_.bottom - S(14);
    // The grips point away from the selection, so both stay reachable when it is tiny.
    bool onA = p.x <= a + (a == b ? 0 : near_) && p.x >= a - (grip ? tab : near_);
    bool onB = p.x >= b - (a == b ? 0 : near_) && p.x <= b + (grip ? tab : near_);
    if (onA && onB) return p.x < (a + b) / 2 ? StartHandle : EndHandle;
    if (onA) return StartHandle;
    if (onB) return EndHandle;
    if (p.y < ruler_.bottom) return Ruler;
    return Wave;
}

void Timeline::paint(Canvas& c, const Theme& t, const Fonts& f, Waveform& w, bool waveWanted, Hit hot) {
    c.fill(all_, t.bg);
    if (!duration) return;
    int a = std::clamp<int>(xOf(selStart), wave_.left, wave_.right), b = std::clamp<int>(xOf(selEnd), wave_.left, wave_.right);
    c.fill(wave_, t.waveBg);
    if (b > a) c.fill({a, wave_.top, b, wave_.bottom}, t.waveSel);

    // ruler: a "nice" step that leaves room for the labels
    static const double steps[] = {.001, .002, .005, .01, .02, .05, .1, .2, .5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 900, 1800, 3600, 7200, 14400};
    double usPx = usPerPixel(), step = 14400;
    for (double s : steps)
        if (s * 1e6 / usPx >= S(78)) { step = s; break; }
    double su = step * 1e6;
    for (double m = std::floor(start_ / su) * su; m <= start_ + span_; m += su) {
        for (int k = 1; k < 5; k++) {
            int x = xOf((i64)(m + su * k / 5));
            if (x >= wave_.left && x < wave_.right) c.vline(x, ruler_.bottom - S(3), ruler_.bottom, t.border);
        }
        int x = xOf((i64)m);
        if (x < wave_.left || x >= wave_.right) continue;
        c.vline(x, ruler_.bottom - S(7), ruler_.bottom, t.dim);
        i64 ms = (i64)(m / 1000 + .5);
        wchar_t lab[48];
        int hh = (int)(ms / 3600000), mm = (int)(ms / 60000 % 60), ss = (int)(ms / 1000 % 60);
        int n = hh ? swprintf_s(lab, L"%d:%02d:%02d", hh, mm, ss) : swprintf_s(lab, L"%d:%02d", mm, ss);
        int dec = step < .01 ? 3 : step < .1 ? 2 : step < 1 ? 1 : 0;
        if (dec) {
            wchar_t fr[8];
            swprintf_s(fr, L".%03d", (int)(ms % 1000));
            fr[dec + 1] = 0;
            wcscpy_s(lab + n, 48 - n, fr);
        }
        RECT r = {x + S(3), ruler_.top, std::min<LONG>(x + S(90), ruler_.right + S(10)), ruler_.bottom - S(3)};
        // Labels give way to the handle grips.
        int tw = c.textWidth(lab, f.small_), ga = xOf(selStart), gb = xOf(selEnd);
        bool hidden = (r.left < ga + S(2) && r.left + tw > ga - S(11)) || (r.left < gb + S(11) && r.left + tw > gb - S(2));
        if (!hidden && tw <= r.right - r.left) c.text(r, lab, f.small_, t.dim, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }

    // waveform
    int W = width(), H = wave_.bottom - wave_.top, mid = wave_.top + H / 2;
    if (waveWanted && w.active() && w.rate() > 0 && W > 0) {
        double spu = w.rate() / 1e6, spc = usPx * spu;
        cols_.resize(W);
        if (spc < 4096) w.requestDetail((i64)(start_ * spu), (i64)((start_ + span_) * spu) + 1, std::max(1, (int)(spc / 2)));
        w.columns(start_ * spu, spc, W, cols_.data());
        // Quiet recordings are magnified for display so there is something to aim at.
        double peak = std::max(w.peakLevel(), 1) / 32767.0, gain = std::min(1 / peak, 12.0) * (H / 2 - S(4)) / 32767.0;
        int pt = 0, pb = 0;
        bool prev = false;
        for (int i = 0; i < W; i++) {
            auto p = cols_[i];
            int x = wave_.left + i;
            if (p.lo > p.hi) { prev = false; continue; }
            int y0 = mid - (int)std::lround(p.hi * gain), y1 = mid - (int)std::lround(p.lo * gain) + 1;
            int d0 = y0, d1 = y1;
            if (prev && spc < 64) {  // join neighbours so single samples read as a line
                if (y0 > pb) d0 = pb;
                if (y1 < pt) d1 = pt;
            }
            pt = y0, pb = y1, prev = true;
            c.vline(x, std::max<int>(d0, wave_.top), std::min<int>(d1, wave_.bottom), x >= a && x < b ? t.waveOn : t.waveOff);
        }
        if (!w.finished()) {
            double done = std::min(1.0, w.samplesDone() / (duration * spu));
            wchar_t s[64];
            swprintf_s(s, L"Reading waveform\x2026 %d%%", (int)(done * 100));
            c.text({wave_.left + S(8), wave_.bottom - S(20), wave_.right, wave_.bottom - S(2)}, s, f.small_, t.dim);
        }
    } else {
        c.fill({wave_.left, mid, a, mid + 1}, t.waveOff);
        c.fill({b, mid, wave_.right, mid + 1}, t.waveOff);
        if (b > a) c.fill({a, mid - S(3), b, mid + S(3)}, t.waveOn);
    }

    // where a lossless cut would really fall
    if (showCut) {
        auto mark = [&](i64 from, i64 to, i64 at) {
            int x0 = std::clamp<int>(xOf(from), wave_.left, wave_.right), x1 = std::clamp<int>(xOf(to), wave_.left, wave_.right);
            for (int y = wave_.top; y < wave_.bottom; y++)  // hatch the extra part
                for (int x = x0; x < x1; x++)
                    if ((x + y) % S(6) == 0) c.fill({x, y, x + 1, y + 1}, t.handle);
            int x = xOf(at);
            if (x >= wave_.left && x <= wave_.right)
                for (int y = wave_.top; y < wave_.bottom; y += S(6)) c.fill({x, y, x + S(1), y + S(3)}, t.handle);
        };
        if (cutStart < selStart) mark(cutStart, selStart, cutStart);
        if (cutEnd > selEnd) mark(selEnd, cutEnd, cutEnd);
    }

    // handles
    auto handle = [&](i64 at, int dir, bool lit) {
        int x = xOf(at);
        if (x < wave_.left - 1 || x > wave_.right + 1) return;
        COLORREF col = lit ? t.playhead : t.handle;
        c.fill({x - (dir < 0 ? S(2) : 0), ruler_.top + S(2), x + (dir > 0 ? S(2) : 0), wave_.bottom}, col);
        int x0 = dir < 0 ? x - S(10) : x, x1 = dir < 0 ? x : x + S(10);
        for (int top : {(int)ruler_.top + S(2), (int)wave_.bottom - S(16)}) {
            RECT g = {x0, top, x1, top + S(16)};
            c.round(g, S(3), col);
            c.fill({dir < 0 ? x - S(3) : x, top, dir < 0 ? x : x + S(3), top + S(16)}, col);
            int gx = (x0 + x1) / 2;
            c.fill({gx, top + S(5), gx + S(1), top + S(11)}, t.bg);
        }
    };
    handle(selStart, -1, hot == StartHandle);
    handle(selEnd, 1, hot == EndHandle);

    // overview: selection and visible window within the whole file
    c.round(over_, S(3), t.waveBg);
    double k = (double)(over_.right - over_.left) / (double)duration;
    RECT s = {over_.left + (int)(selStart * k), over_.top + S(3), over_.left + (int)(selEnd * k) + 1, over_.bottom - S(3)};
    if (zoomed()) {
        int x0 = over_.left + (int)(start_ * k), x1 = std::max<int>(x0 + S(10), over_.left + (int)((start_ + span_) * k));
        if (x1 > over_.right) x0 -= x1 - over_.right, x1 = over_.right;
        c.round({x0, over_.top, x1, over_.bottom}, S(3), hot == Overview ? t.dim : t.waveOff);
    }
    c.fill(s, t.waveOn);
}

RECT Timeline::playheadRect(i64 pos) const {
    int x = xOf(pos);
    return {x - S(6), ruler_.top, x + S(6) + 1, wave_.bottom};
}
void Timeline::paintPlayhead(Canvas& c, const Theme& t, i64 pos) const {
    int x = xOf(pos);
    if (!duration || x < wave_.left - 1 || x > wave_.right) return;
    int w = std::max(1, S(1));
    c.fill({x, ruler_.bottom - S(4), x + w, wave_.bottom}, t.playhead);
    c.triangleDown(x, ruler_.bottom - S(8), S(5), t.playhead);
}
