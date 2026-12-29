#include "waveform.h"
#include <cmath>
#include <emmintrin.h>

typedef Waveform::Peak Peak;
static const Peak kEmpty = {32767, -32768};

template <class T> static void scan(const T* p, int n, T& lo, T& hi) {
    for (int i = 0; i < n; i++) {
        if (p[i] < lo) lo = p[i];
        if (p[i] > hi) hi = p[i];
    }
}
static void scan(const float* p, int n, float& lo, float& hi) {
    int i = 0;
    if (n >= 8) {
        __m128 l = _mm_set1_ps(lo), h = _mm_set1_ps(hi);
        for (; i + 4 <= n; i += 4) {
            __m128 v = _mm_loadu_ps(p + i);
            l = _mm_min_ps(v, l);  // operand order keeps the old value on NaN
            h = _mm_max_ps(v, h);
        }
        alignas(16) float a[4], b[4];
        _mm_store_ps(a, l);
        _mm_store_ps(b, h);
        for (int k = 0; k < 4; k++) lo = std::min(lo, a[k]), hi = std::max(hi, b[k]);
    }
    for (; i < n; i++) {
        if (p[i] < lo) lo = p[i];
        if (p[i] > hi) hi = p[i];
    }
}
static void scan(const int16_t* p, int n, int16_t& lo, int16_t& hi) {
    int i = 0;
    if (n >= 16) {
        __m128i l = _mm_set1_epi16(lo), h = _mm_set1_epi16(hi);
        for (; i + 8 <= n; i += 8) {
            __m128i v = _mm_loadu_si128((const __m128i*)(p + i));
            l = _mm_min_epi16(l, v);
            h = _mm_max_epi16(h, v);
        }
        alignas(16) int16_t a[8], b[8];
        _mm_store_si128((__m128i*)a, l);
        _mm_store_si128((__m128i*)b, h);
        for (int k = 0; k < 8; k++) lo = std::min(lo, a[k]), hi = std::max(hi, b[k]);
    }
    for (; i < n; i++) {
        if (p[i] < lo) lo = p[i];
        if (p[i] > hi) hi = p[i];
    }
}

static int16_t to16(double v) { return (int16_t)std::clamp(v * 32767.0, -32767.0, 32767.0); }

// Envelope over all channels of samples [off, off+n).
template <class T, class Conv> static Peak envelopeT(const AVFrame* f, int off, int n, T init, Conv conv) {
    int ch = f->ch_layout.nb_channels;
    T lo = ((const T*)f->extended_data[0])[0], hi = lo;
    (void)init;
    if (av_sample_fmt_is_planar((AVSampleFormat)f->format)) {
        lo = hi = ((const T*)f->extended_data[0])[off];
        for (int c = 0; c < ch; c++) scan((const T*)f->extended_data[c] + off, n, lo, hi);
    } else {
        const T* p = (const T*)f->extended_data[0] + (size_t)off * ch;
        lo = hi = p[0];
        scan(p, n * ch, lo, hi);
    }
    return {conv(lo), conv(hi)};
}

static Peak envelope(const AVFrame* f, int off, int n) {
    switch (av_get_packed_sample_fmt((AVSampleFormat)f->format)) {
        case AV_SAMPLE_FMT_FLT: return envelopeT<float>(f, off, n, 0.f, [](float v) { return to16(v); });
        case AV_SAMPLE_FMT_S16: return envelopeT<int16_t>(f, off, n, 0, [](int16_t v) { return v; });
        case AV_SAMPLE_FMT_S32: return envelopeT<int32_t>(f, off, n, 0, [](int32_t v) { return (int16_t)(v >> 16); });
        case AV_SAMPLE_FMT_U8: return envelopeT<uint8_t>(f, off, n, 0, [](uint8_t v) { return (int16_t)((v - 128) * 256); });
        case AV_SAMPLE_FMT_DBL: return envelopeT<double>(f, off, n, 0., [](double v) { return to16(v); });
        case AV_SAMPLE_FMT_S64: return envelopeT<int64_t>(f, off, n, 0, [](int64_t v) { return (int16_t)(v >> 48); });
        default: return {0, 0};
    }
}

static void merge(Peak& a, Peak b) {
    if (b.lo < a.lo) a.lo = b.lo;
    if (b.hi > a.hi) a.hi = b.hi;
}

// Adds the part of frame `f` (first sample `pos`) that lies in [from,to) to `v`,
// whose element 0 starts at sample `base`.
void Waveform::put(std::vector<Peak>& v, int bucket, i64 pos, const AVFrame* f, i64 from, i64 to, i64 base) {
    i64 s = std::max(pos, from), e = std::min(pos + f->nb_samples, to);
    while (s < e) {
        size_t idx = (size_t)((s - base) / bucket);
        i64 stop = std::min(e, base + (i64)(idx + 1) * bucket);
        if (idx >= v.size()) v.resize(idx + 1, kEmpty);
        merge(v[idx], envelope(f, (int)(s - pos), (int)(stop - s)));
        s = stop;
    }
}

void Waveform::start(const MediaInfo& info, HWND notify, UINT msg) {
    stop();
    info_ = info;
    notify_ = notify;
    msg_ = msg;
    abort_ = false;
    finished_ = false;
    active_ = true;
    rate_ = info.rate;
    maxAbs_ = 0;
    done_ = end_ = lastPost_ = 0;
    bucket_ = 64;
    overview_ = std::thread(&Waveform::overviewThread, this);
}

void Waveform::stop() {
    {
        std::lock_guard<std::mutex> lk(m_);
        abort_ = true;
    }
    cv_.notify_all();
    if (overview_.joinable()) overview_.join();
    if (detail_.joinable()) detail_.join();
    std::vector<Peak>().swap(peaks_);
    std::vector<Peak>().swap(det_);
    detBucket_ = 0;
    detStart_ = detEnd_ = 0;
    pending_ = false;
    want_ = Request();
    active_ = false;
}

void Waveform::overviewThread() {
    // Long recordings are read in several places at once. Files with video are
    // not: they can be huge, and jumping around in them would only slow disks down.
    int parts = 1;
    if (!info_.hasVideo() && info_.durationUs > 600 * SEC) parts = std::clamp((int)std::thread::hardware_concurrency() / 2, 1, 4);
    i64 total = toSamples(info_.durationUs, info_.rate);
    std::vector<std::thread> helpers;
    for (int i = 1; i < parts; i++)
        helpers.emplace_back(&Waveform::overviewPart, this, total / parts * i, i + 1 < parts ? total / parts * (i + 1) : INT64_MAX);
    overviewPart(0, parts > 1 ? total / parts : INT64_MAX);
    for (auto& h : helpers) h.join();
    {
        std::lock_guard<std::mutex> lk(m_);
        peaks_.shrink_to_fit();
    }
    if (!abort_) {
        finished_ = true;
        PostMessageW(notify_, msg_, 1, 0);
    }
}

void Waveform::overviewPart(i64 from, i64 to) {
    AudioReader rd;
    AVFrame* f = av_frame_alloc();
    if (f && rd.open(info_, info_.audio, &abort_) >= 0) {
        rate_ = rd.rate;
        if (from > 0) rd.seek(from);
        i64 pos;
        while (rd.read(f, &pos) == 1) {
            i64 s = std::max(pos, from), e = std::min(pos + f->nb_samples, to);
            if (e > s) {
                std::lock_guard<std::mutex> lk(m_);
                // Also keeps a wild timestamp in a damaged file from blowing up the array.
                while (e / bucket_ >= (i64)kMaxPeaks && bucket_ < (1 << 24)) {
                    size_t n = peaks_.size();
                    for (size_t i = 0; i < n; i += 2) {
                        Peak p = peaks_[i];
                        if (i + 1 < n) merge(p, peaks_[i + 1]);
                        peaks_[i / 2] = p;
                    }
                    peaks_.resize((n + 1) / 2);
                    bucket_ *= 2;
                }
                put(peaks_, bucket_, pos, f, s, e, 0);
                int m = maxAbs_;
                for (i64 i = s / bucket_; i <= (e - 1) / bucket_; i++) m = std::max({m, (int)peaks_[(size_t)i].hi, -(int)peaks_[(size_t)i].lo});
                maxAbs_ = m;
                done_ += e - s;
                end_ = std::max<i64>(end_, e);
            }
            bool last = pos + f->nb_samples >= to;
            av_frame_unref(f);
            i64 t = nowUs(), was = lastPost_;
            if (t - was > 120000 && lastPost_.compare_exchange_strong(was, t)) PostMessageW(notify_, msg_, 0, 0);
            if (last) break;
        }
    }
    av_frame_free(&f);
}

void Waveform::requestDetail(i64 s0, i64 s1, int bucket) {
    if (!active_ || !rate_) return;
    std::lock_guard<std::mutex> lk(m_);
    if (bucket >= bucket_) return;  // the overview is already fine enough
    s0 = std::max<i64>(0, s0);
    if (detBucket_ && detBucket_ <= bucket && detStart_ <= s0 && detEnd_ >= s1) return;
    if (want_.bucket && want_.bucket <= bucket && want_.s0 <= s0 && want_.s1 >= s1) return;
    // Fetch a margin either side so small pans need no new decode.
    i64 margin = (s1 - s0) / 2;
    want_.s0 = std::max<i64>(0, s0 - margin);
    want_.s1 = s1 + margin;
    want_.bucket = bucket;
    pending_ = true;
    if (!detail_.joinable()) detail_ = std::thread(&Waveform::detailThread, this);
    cv_.notify_all();
}

void Waveform::detailThread() {
    AudioReader rd;
    AVFrame* f = av_frame_alloc();
    bool ok = f && rd.open(info_, info_.audio, &abort_) >= 0;
    for (;;) {
        Request q;
        {
            std::unique_lock<std::mutex> lk(m_);
            cv_.wait(lk, [&] { return pending_ || abort_; });
            if (abort_) break;
            q = want_;
            pending_ = false;
        }
        if (!ok) continue;
        std::vector<Peak> v;
        rd.seek(q.s0);
        i64 pos;
        while (rd.read(f, &pos) == 1) {
            put(v, q.bucket, pos, f, q.s0, q.s1, q.s0);
            bool end = pos + f->nb_samples >= q.s1;
            av_frame_unref(f);
            if (end) break;
        }
        {
            std::lock_guard<std::mutex> lk(m_);
            det_.swap(v);
            detStart_ = q.s0;
            detEnd_ = q.s1;
            detBucket_ = q.bucket;
        }
        if (!abort_) PostMessageW(notify_, msg_, 0, 0);
    }
    av_frame_free(&f);
}

void Waveform::columns(double first, double spc, int count, Peak* out) {
    std::lock_guard<std::mutex> lk(m_);
    bool det = detBucket_ && detBucket_ < bucket_ && spc < bucket_ * 2.0;
    for (int i = 0; i < count; i++) {
        double a = first + i * spc, b = a + spc;
        Peak p = kEmpty;
        const std::vector<Peak>* v = &peaks_;
        i64 base = 0;
        int bk = bucket_;
        if (det && a >= (double)detStart_ && b <= (double)detEnd_) v = &det_, base = detStart_, bk = detBucket_;
        double at = (a - base) / bk;
        if (spc < bk * 0.5 && at >= 0 && at + 1 < (double)v->size()) {
            // Several pixels per peak: draw a continuous line instead of stairs.
            const Peak &l = (*v)[(size_t)at], &r = (*v)[(size_t)at + 1];
            double k = at - floor(at);
            if (l.lo <= l.hi && r.lo <= r.hi) p = {(int16_t)(l.lo + (r.lo - l.lo) * k), (int16_t)(l.hi + (r.hi - l.hi) * k)};
        } else if (b > 0) {
            i64 i0 = (i64)(std::max(0.0, a - base) / bk);
            i64 i1 = std::max(i0 + 1, (i64)((b - base) / bk));
            i1 = std::min(i1, (i64)v->size());
            for (i64 k = i0; k < i1; k++) merge(p, (*v)[(size_t)k]);
        }
        out[i] = p;
    }
}

size_t Waveform::memoryBytes() {
    std::lock_guard<std::mutex> lk(m_);
    return (peaks_.capacity() + det_.capacity()) * sizeof(Peak);
}
