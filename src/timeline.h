// The ruler, waveform, selection handles and overview bar.
#pragma once
#include "gfx.h"
#include "waveform.h"

std::wstring formatTime(i64 us, i64 total);
bool parseTime(const std::wstring& s, i64& us);

class Timeline {
public:
    enum Hit { Nothing, Wave, Ruler, StartHandle, EndHandle, Overview };

    // model
    i64 duration = 0, selStart = 0, selEnd = 0, minSpan = 5000;
    // a video stream copy that cannot start or end exactly at the selection
    bool showCut = false;
    i64 cutStart = 0, cutEnd = 0;

    void reset(i64 dur, i64 minimumSpan);
    void place(RECT r, int dpi);
    RECT bounds() const { return all_; }
    RECT waveRect() const { return wave_; }

    double viewStart() const { return start_; }
    double viewSpan() const { return span_; }
    bool zoomed() const { return span_ < (double)duration - 1; }
    void zoom(double factor, i64 around);
    void show(double start, double span);
    void pan(double us) { show(start_ + us, span_); }
    void ensureVisible(i64 us);

    int xOf(i64 us) const;
    i64 timeAt(int x) const;
    double usPerPixel() const { return span_ / std::max(1, width()); }
    Hit hit(POINT p) const;
    i64 overviewTime(int x) const;

    void paint(Canvas& c, const Theme& t, const Fonts& f, Waveform& w, bool waveWanted, Hit hot);
    void paintPlayhead(Canvas& c, const Theme& t, i64 pos) const;
    RECT playheadRect(i64 pos) const;

private:
    int S(int v) const { return MulDiv(v, dpi_, 96); }
    int width() const { return wave_.right - wave_.left; }
    RECT all_ = {}, ruler_ = {}, wave_ = {}, over_ = {};
    int dpi_ = 96;
    double start_ = 0, span_ = 1;
    std::vector<Waveform::Peak> cols_;
};
