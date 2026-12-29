// Asynchronous, bounded-memory waveform peaks.
//
// The overview never holds more than kMaxPeaks buckets: when it fills up, pairs
// are merged and the bucket size doubles, so a ten-hour file costs the same as a
// ten-minute one. When the view is zoomed in beyond the overview's resolution, a
// second worker decodes just the visible range.
#pragma once
#include "media.h"

class Waveform {
public:
    struct Peak { int16_t lo, hi; };

    ~Waveform() { stop(); }
    void start(const MediaInfo& info, HWND notify, UINT msg);
    void stop();
    bool active() const { return active_; }
    bool finished() const { return finished_; }
    int rate() const { return rate_; }
    i64 samplesDone() const { return done_; }  // progress
    i64 lastSample() const { return end_; }    // true length once finished
    int peakLevel() const { return maxAbs_; }

    // Asks for peaks of `bucket` samples over [s0,s1); ignored if already covered.
    void requestDetail(i64 s0, i64 s1, int bucket);
    // Fills one peak per column; columns not decoded yet get lo > hi.
    void columns(double firstSample, double samplesPerColumn, int count, Peak* out);
    size_t memoryBytes();

private:
    static constexpr size_t kMaxPeaks = 1 << 20;
    void overviewThread();
    void overviewPart(i64 from, i64 to);
    void detailThread();
    void put(std::vector<Peak>& v, int bucket, i64 pos, const AVFrame* f, i64 from, i64 to, i64 base);

    MediaInfo info_;
    HWND notify_ = nullptr;
    UINT msg_ = 0;
    std::thread overview_, detail_;
    Abort abort_{false};
    std::atomic<bool> finished_{false}, active_{false};
    std::atomic<int> rate_{0}, maxAbs_{0};
    std::atomic<i64> done_{0}, end_{0}, lastPost_{0};

    std::mutex m_;  // guards everything below
    std::condition_variable cv_;
    std::vector<Peak> peaks_;
    int bucket_ = 64;
    std::vector<Peak> det_;
    i64 detStart_ = 0, detEnd_ = 0;
    int detBucket_ = 0;
    struct Request { i64 s0 = 0, s1 = 0; int bucket = 0; } want_;
    bool pending_ = false;
};
