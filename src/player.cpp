#include "player.h"
#include "video.h"
#include <audioclient.h>
#include <deque>
#include <mmdeviceapi.h>
#include <timeapi.h>

using Microsoft::WRL::ComPtr;
constexpr i64 kEpochStep = 1 << 20;  // loop passes count up within one play command

// ----------------------------------------------------------- audio output

namespace {
class AudioOut {
public:
    int rate = 48000, size = 0;
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    ~AudioOut() { close(); CloseHandle(event); }

    void open(bool silent) {
        if (opened_) return;
        opened_ = true;
        if (!silent && openDevice()) return;
        client_.Reset(), render_.Reset(), clock_.Reset();
        rate = 48000;  // no device: a timer keeps playback (and video) going
        size = rate / 5;
        written_ = 0;
    }
    void close() {
        if (client_) client_->Stop();
        client_.Reset(), render_.Reset(), clock_.Reset();
        opened_ = false;
        started_ = 0;
    }
    bool real() const { return client_ != nullptr; }
    int writable() {
        if (!client_) return (int)(size - (written_ - played()));
        UINT32 pad = 0;
        return FAILED(client_->GetCurrentPadding(&pad)) ? -1 : size - (int)pad;
    }
    bool write(const float* s, int n) {
        written_ += n;
        if (!client_ || !n) return true;
        BYTE* p;
        if (FAILED(render_->GetBuffer(n, &p))) return false;
        memcpy(p, s, (size_t)n * 8);
        return SUCCEEDED(render_->ReleaseBuffer(n, 0));
    }
    void start() { started_ = nowUs(); if (client_) client_->Start(); }
    void reset() {
        if (client_) client_->Stop(), client_->Reset();
        started_ = 0;
        written_ = 0;
    }
    i64 played() {
        if (!client_) return started_ ? std::min(written_, (nowUs() - started_) * rate / SEC) : 0;
        UINT64 pos = 0;
        if (!started_ || FAILED(clock_->GetPosition(&pos, nullptr))) return 0;
        return std::min(written_, (i64)((double)pos * rate / (double)freq_));
    }

private:
    bool openDevice() {
        ComPtr<IMMDeviceEnumerator> en;
        ComPtr<IMMDevice> dev;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) ||
            FAILED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) ||
            FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)client_.GetAddressOf())))
            return false;
        WAVEFORMATEX* mix = nullptr;
        if (SUCCEEDED(client_->GetMixFormat(&mix)) && mix) {
            rate = mix->nSamplesPerSec;
            CoTaskMemFree(mix);
        }
        WAVEFORMATEX f = {WAVE_FORMAT_IEEE_FLOAT, 2, (DWORD)rate, (DWORD)rate * 8, 8, 32, 0};
        UINT32 frames = 0;
        if (FAILED(client_->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                       AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                       2000000, 0, &f, nullptr)) ||
            FAILED(client_->SetEventHandle(event)) || FAILED(client_->GetBufferSize(&frames)) ||
            FAILED(client_->GetService(IID_PPV_ARGS(&render_))) || FAILED(client_->GetService(IID_PPV_ARGS(&clock_))) ||
            FAILED(clock_->GetFrequency(&freq_)))
            return false;
        size = (int)frames;
        written_ = 0;
        return true;
    }
    ComPtr<IAudioClient> client_;
    ComPtr<IAudioRenderClient> render_;
    ComPtr<IAudioClock> clock_;
    UINT64 freq_ = 1;
    i64 written_ = 0, started_ = 0;
    bool opened_ = false;
};
}  // namespace

// ------------------------------------------------------------- UI thread

void Player::open(const MediaInfo& info, HWND video, HWND notify, UINT msg) {
    close();
    info_ = info;
    video_ = video;
    notify_ = notify;
    msg_ = msg;
    abort_ = false;
    quit_ = false;
    cmd_ = Command();
    playing_ = false;
    pausedPos_ = 0;
    shownPts_ = -1;
    readyEpoch_ = -1;
    clock_ = Clock();
    acmd_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    at_ = std::thread(&Player::audioThread, this);
    if (info.hasVideo()) vt_ = std::thread(&Player::videoThread, this);
    open_ = true;
}

void Player::close() {
    if (!open_) return;
    {
        std::lock_guard<std::mutex> lk(m_);
        quit_ = true;
        abort_ = true;
    }
    vcv_.notify_all();
    SetEvent(acmd_);
    // DXGI may need this thread to answer messages while the video thread shuts down.
    for (auto t : {&vt_, &at_}) {
        if (!t->joinable()) continue;
        HANDLE h = (HANDLE)t->native_handle();
        while (MsgWaitForMultipleObjects(1, &h, FALSE, INFINITE, QS_SENDMESSAGE) == WAIT_OBJECT_0 + 1) {
            MSG msg;
            PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE | (QS_SENDMESSAGE << 16));
        }
        t->join();
    }
    CloseHandle(acmd_);
    acmd_ = nullptr;
    open_ = false;
    playing_ = false;
}

void Player::play(i64 from, i64 until, bool loop, i64 loopStart) {
    if (!open_ || from >= until) return;
    {
        std::lock_guard<std::mutex> lk(m_);
        epoch_ += kEpochStep;
        cmd_.kind = Play;
        cmd_.from = from;
        cmd_.until = until;
        cmd_.loop = loop;
        cmd_.loopStart = loopStart;
        cmd_.epoch = epoch_;
        until_ = until, looping_ = loop;
        loopUntil_ = until;
        loopStart_ = loopStart;
        pausedPos_ = from;
        playing_ = true;
        seq_++;
    }
    vcv_.notify_all();
    SetEvent(acmd_);
}

void Player::setRange(i64 until, i64 loopStart) {
    loopUntil_ = until;
    loopStart_ = loopStart;
}

void Player::pause() {
    if (!playing_) return;
    i64 pos = position();
    // With video, settle on the frame being shown so the picture and the
    // playhead agree.
    seek(info_.hasVideo() && shownPts_ >= 0 && llabs(shownPts_ - pos) < SEC / 2 ? (i64)shownPts_ : pos);
}

bool Player::settle(LPARAM seq) {
    if (playing_ || (unsigned)seq != seq_ || shownPts_ < 0) return false;
    pausedPos_ = std::max<i64>(0, shownPts_);
    return true;
}

bool Player::ended(LPARAM seq) {
    if (!playing_ || (unsigned)seq != seq_) return false;
    std::lock_guard<std::mutex> lk(m_);
    pausedPos_ = cmd_.until;
    playing_ = false;
    cmd_.kind = None;
    seq_++;
    vcv_.notify_all();
    SetEvent(acmd_);
    return true;
}

void Player::seek(i64 us) {
    if (!open_) return;
    {
        std::lock_guard<std::mutex> lk(m_);
        cmd_.kind = Seek;
        cmd_.from = us;
        pausedPos_ = us;
        playing_ = false;
        seq_++;
    }
    vcv_.notify_all();
    SetEvent(acmd_);
}

void Player::step(int frames) {
    if (!open_ || !info_.hasVideo()) return;
    if (playing_) pause();
    {
        std::lock_guard<std::mutex> lk(m_);
        cmd_.steps = cmd_.kind == Step ? cmd_.steps + frames : frames;
        if (cmd_.kind != Step) cmd_.from = pausedPos_;
        cmd_.kind = Step;
        seq_++;
    }
    vcv_.notify_all();
}

void Player::redraw(int w, int h, COLORREF back) {
    w_ = w, h_ = h, back_ = back;
    {
        std::lock_guard<std::mutex> lk(m_);
        redraw_ = true;
    }
    vcv_.notify_all();
}

void Player::publish(i64 media, i64 epoch, bool running) {
    std::lock_guard<std::mutex> lk(cm_);
    i64 now = nowUs();
    // The device reports its position in coarse steps. Steer the running clock
    // towards it gently instead of copying the steps into the playhead.
    if (running && clock_.running && clock_.epoch == epoch) {
        i64 expected = clock_.media + std::min<i64>(now - clock_.at, 60000);
        if (llabs(media - expected) < 25000) media = expected + (media - expected) / 16;
    }
    clock_ = {media, now, epoch, running};
}

// Media time for `epoch`: INT64_MIN before it starts, INT64_MAX once it is over.
i64 Player::mediaTime(i64 epoch, i64* current) {
    std::lock_guard<std::mutex> lk(cm_);
    if (current) *current = clock_.epoch;
    if (clock_.epoch < epoch) return INT64_MIN;
    if (clock_.epoch > epoch) return INT64_MAX;
    // Extrapolate between updates, but never run away from a stalled device.
    return clock_.media + (clock_.running ? std::min<i64>(nowUs() - clock_.at, 60000) : 0);
}

i64 Player::position() {
    if (!playing_) return pausedPos_;
    i64 e;
    {
        std::lock_guard<std::mutex> lk(cm_);
        e = clock_.epoch;
    }
    if (e < epoch_) return pausedPos_;
    i64 t = mediaTime(e);
    return t == INT64_MIN || t == INT64_MAX ? (i64)pausedPos_ : std::clamp<i64>(t, 0, looping_ ? info_.durationUs : until_);
}

// ----------------------------------------------------------- audio thread

void Player::audioThread() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    {
        AudioOut out;
        AudioReader rd;
        bool haveAudio = info_.hasAudio() && rd.open(info_, info_.audio, &abort_) >= 0;
        AVFrame* f = av_frame_alloc();
        SwrContext* swr = nullptr;
        AVChannelLayout inLayout = {};
        int inFmt = -1, inRate = 0, outRate = 0;
        std::vector<float> stash;  // converted samples not yet written
        size_t stashPos = 0;
        std::vector<float> mix;

        Command c;
        unsigned seq = 0;
        bool active = false, eof = false;
        struct Segment { i64 frame, media, epoch; };
        std::deque<Segment> segs;
        i64 written = 0, left = 0, cursor = 0, epoch = 0;  // output frames; cursor in source samples
        i64 idleSince = 0;

        auto locate = [&](i64 us) {
            stash.clear();
            stashPos = 0;
            eof = !haveAudio;
            if (haveAudio) {
                cursor = toSamples(us, rd.rate);
                rd.seek(cursor);
            }
            if (swr) swr_init(swr);  // drop filter history
        };
        // Produces up to n stereo frames; fewer only at the end of a non-looping range.
        auto fill = [&](float* dst, int n) {
            int got = 0;
            while (got < n) {
                if (left <= 0) {
                    if (!c.loop) break;
                    i64 a = loopStart_, b = loopUntil_;
                    if (b - a < 1000) b = a + 1000;
                    locate(a);
                    left = std::max<i64>(1, av_rescale(b - a, out.rate, SEC));
                    segs.push_back({written + got, a, ++epoch});
                }
                int want = (int)std::min<i64>(n - got, left);
                size_t have = (stash.size() - stashPos) / 2;
                if (have) {
                    int k = (int)std::min<size_t>(want, have);
                    memcpy(dst + got * 2, stash.data() + stashPos, (size_t)k * 8);
                    stashPos += (size_t)k * 2;
                    got += k;
                    left -= k;
                    continue;
                }
                if (eof) {  // the audio track is shorter than the range
                    memset(dst + got * 2, 0, (size_t)want * 8);
                    got += want;
                    left -= want;
                    continue;
                }
                i64 pos;
                stash.clear();
                stashPos = 0;
                if (rd.read(f, &pos) != 1) {
                    eof = true;
                    continue;
                }
                i64 end = pos + f->nb_samples;
                if (end > cursor) {
                    if (pos > cursor + 1) {
                        i64 gap = std::min<i64>(av_rescale(pos - cursor, out.rate, rd.rate), left);
                        stash.assign((size_t)gap * 2, 0.f);
                    }
                    if (!swr || f->format != inFmt || f->sample_rate != inRate || out.rate != outRate ||
                        av_channel_layout_compare(&f->ch_layout, &inLayout)) {
                        swr_free(&swr);
                        inFmt = f->format, inRate = f->sample_rate, outRate = out.rate;
                        av_channel_layout_copy(&inLayout, &f->ch_layout);
                        AVChannelLayout il = {}, st = AV_CHANNEL_LAYOUT_STEREO;
                        if (f->ch_layout.order == AV_CHANNEL_ORDER_NATIVE) av_channel_layout_copy(&il, &f->ch_layout);
                        else av_channel_layout_default(&il, f->ch_layout.nb_channels);
                        if (swr_alloc_set_opts2(&swr, &st, AV_SAMPLE_FMT_FLT, out.rate, &il, (AVSampleFormat)f->format, f->sample_rate, 0, nullptr) < 0 ||
                            swr_init(swr) < 0)
                            swr_free(&swr);
                        av_channel_layout_uninit(&il);
                    }
                    if (!swr) {
                        eof = true;
                        av_frame_unref(f);
                        continue;
                    }
                    int off = (int)std::max<i64>(0, cursor - pos), cnt = f->nb_samples - off;
                    int ch = f->ch_layout.nb_channels, bps = av_get_bytes_per_sample((AVSampleFormat)f->format);
                    bool planar = av_sample_fmt_is_planar((AVSampleFormat)f->format) != 0;
                    std::vector<const uint8_t*> d(planar ? ch : 1);
                    for (size_t i = 0; i < d.size(); i++) d[i] = f->extended_data[i] + (size_t)off * bps * (planar ? 1 : ch);
                    size_t at = stash.size();
                    int cap = swr_get_out_samples(swr, cnt);
                    stash.resize(at + (size_t)cap * 2);
                    uint8_t* o = (uint8_t*)(stash.data() + at);
                    int r = swr_convert(swr, &o, cap, d.data(), cnt);
                    stash.resize(at + (size_t)std::max(0, r) * 2);
                    cursor = end;
                }
                av_frame_unref(f);
            }
            return got;
        };
        auto pump = [&]() {  // tops up the device buffer; false on device loss
            int n = out.writable();
            if (n < 0) return false;
            if (n == 0) return true;
            mix.resize((size_t)n * 2);
            int got = fill(mix.data(), n);
            float v = volume_;
            v *= v;  // perceived loudness is closer to the square of the slider
            if (v < 0.9999f)
                for (int i = 0; i < got * 2; i++) mix[i] *= v;
            if (!out.write(mix.data(), got)) return false;
            written += got;
            return true;
        };
        auto begin = [&](i64 from, i64 until) {
            out.reset();
            segs.clear();
            written = 0;
            locate(from);
            left = std::max<i64>(1, av_rescale(until - from, out.rate, SEC));
            segs.push_back({0, from, epoch});
        };

        while (!quit_) {
            HANDLE h[2] = {acmd_, out.event};
            DWORD wait = active ? (out.real() ? 200 : 10) : idleSince ? 3000 : INFINITE;
            DWORD w = WaitForMultipleObjects(active && out.real() ? 2 : 1, h, FALSE, wait);
            if (quit_) break;
            if (!active && w == WAIT_TIMEOUT) {  // paused for a while: give the device back
                out.close();
                idleSince = 0;
                continue;
            }
            if (seq_ != seq) {
                {
                    std::lock_guard<std::mutex> lk(m_);
                    c = cmd_;
                    seq = seq_;
                }
                if (active) out.reset();
                active = false;
                idleSince = 1;
                if (c.kind != Play) continue;
                out.open(!haveAudio);
                epoch = c.epoch;
                begin(c.from, c.until);
                bool ok = pump();
                // Hold the sound until the first picture is up, so they start together.
                for (i64 t0 = nowUs(); info_.hasVideo() && readyEpoch_ < c.epoch && !stale(seq) && nowUs() - t0 < 1500000;)
                    WaitForSingleObject(acmd_, 5);
                if (stale(seq)) {
                    SetEvent(acmd_);
                    continue;
                }
                if (ok) out.start();
                active = true;
                publish(c.from, epoch, true);
                continue;
            }
            if (!active) continue;
            bool ok = pump();
            i64 played = out.played();
            while (segs.size() > 1 && segs[1].frame <= played) segs.pop_front();
            i64 media = segs[0].media + av_rescale(played - segs[0].frame, SEC, out.rate);
            if (!ok) {  // device unplugged or changed: carry on with the new default
                out.close();
                out.open(!haveAudio);
                epoch = segs[0].epoch;
                i64 until = c.loop ? (i64)loopUntil_ : c.until;
                if (media < until) {
                    begin(media, until);
                    pump();
                    out.start();
                    continue;
                }
                left = written = played = 0;  // nothing left to play: finish below
            }
            if (!c.loop && left <= 0 && played >= written) {
                publish(c.until, epoch, false);
                active = false;
                idleSince = 1;
                out.reset();
                PostMessageW(notify_, msg_, Ended, (LPARAM)seq);
                continue;
            }
            publish(media, segs[0].epoch, true);
        }
        av_frame_free(&f);
        swr_free(&swr);
        av_channel_layout_uninit(&inLayout);
    }
    CoUninitialize();
}

// ----------------------------------------------------------- video thread

void Player::videoThread() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        auto owner = std::make_unique<VideoRenderer>();
        StreamDecoder d;
        bool ok = owner->init(video_);
        int threads = std::clamp((int)std::thread::hardware_concurrency(), 1, 8);
        auto openDecoder = [&](bool hw) {
            hwInUse_ = false;
            return d.open(info_, info_.video, &abort_, hw ? 1 : threads, hw ? owner->hwDevice() : nullptr) >= 0;
        };
        // Use the GPU only when this codec has a hardware path at all; otherwise a
        // single-threaded software decoder would be the result.
        auto hwPossible = [&] {
            if (!owner->hwDevice()) return false;
            auto codec = avcodec_find_decoder_by_name(info_.vcodec == AV_CODEC_ID_AV1 ? "av1" : avcodec_get_name(info_.vcodec));
            if (!codec) codec = avcodec_find_decoder(info_.vcodec);
            for (int i = 0; codec; i++) {
                auto cfg = avcodec_get_hw_config(codec, i);
                if (!cfg) break;
                if (cfg->pix_fmt == AV_PIX_FMT_D3D11 && (cfg->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)) return true;
            }
            return false;
        };
        bool hw = ok && hwPossible();
        ok = ok && (openDecoder(hw) || (hw && openDecoder(hw = false)));

        owner->setGeometry(info_.rotation, info_.width, info_.height);
        AVFrame *cur = av_frame_alloc(), *next = av_frame_alloc();
        bool haveCur = false, haveNext = false, eof = false;
        i64 curPts = 0, nextPts = 0, lastPresent = 0;
        unsigned seq = 0;

        // After a driver reset every GPU object is dead, the decoder's included.
        int recoveries = 0;
        auto recover = [&] {
            if (!owner->lost() || recoveries++ > 5) return;
            av_frame_unref(cur), av_frame_unref(next);
            haveCur = haveNext = eof = false;
            d.close();
            owner.reset();
            owner = std::make_unique<VideoRenderer>();
            ok = owner->init(video_);
            hw = ok && hwPossible();
            ok = ok && (openDecoder(hw) || (hw && openDecoder(hw = false)));
            owner->setGeometry(info_.rotation, info_.width, info_.height);
        };
        auto present = [&] {
            if (haveCur && owner->upload(cur)) {
                owner->draw(w_, h_, back_);
                shownPts_ = curPts;
                lastPresent = nowUs();
            }
        };
        // If the driver refuses the stream, reopen with the threaded software decoder.
        auto checkHw = [&] {
            if (hw && (d.hwFailed() || (haveCur && cur->format != AV_PIX_FMT_D3D11))) {
                hw = false;
                haveCur = haveNext = false;
                av_frame_unref(cur), av_frame_unref(next);
                ok = openDecoder(false);
                return true;
            }
            hwInUse_ = hw;
            return false;
        };
        auto fetch = [&] {  // decodes the frame after `cur`
            if (haveNext || eof) return haveNext;
            av_frame_unref(next);
            if (d.next(next) != 1) {
                eof = true;
                return false;
            }
            i64 t = d.pts(next);
            nextPts = t == AV_NOPTS_VALUE ? curPts + info_.frameUs : t;
            return haveNext = true;
        };
        auto advance = [&] {
            std::swap(cur, next);
            curPts = nextPts;
            haveNext = false;
            haveCur = true;
        };
        // Makes `cur` the frame visible at `target`. Interrupted by newer commands,
        // but always shows something at a steady pace so scrubbing stays alive.
        auto locate = [&](i64 target, bool show) {
            const i64 tol = 500;
            i64 begun = nowUs();
            for (int attempt = 0; attempt < 2; attempt++) {
                bool near_ = haveCur && curPts <= target + tol && (target - curPts < 3 * SEC / 2 || (haveNext && nextPts > target + tol));
                if (!near_) {
                    haveNext = eof = false;
                    av_frame_unref(next);
                    av_frame_unref(cur);
                    d.dec->skip_frame = AVDISCARD_DEFAULT;
                    int r = d.seek(target, 0, cur);
                    haveCur = r == 1;
                    if (checkHw()) {
                        if (!ok) return false;
                        continue;
                    }
                    if (!haveCur) {
                        // Past the last frame: show the final picture instead of nothing.
                        i64 back = std::max<i64>(0, target - 2 * SEC);
                        if (r < 0 || back == target || d.seek(back, 0, cur) != 1) return false;
                        haveCur = true;
                    }
                    i64 t = d.pts(cur);
                    curPts = t == AV_NOPTS_VALUE ? target : t;
                }
                break;
            }
            for (;;) {
                // Frames nothing refers to can be skipped until close to the target.
                d.dec->skip_frame = target - curPts > SEC / 2 ? AVDISCARD_NONREF : AVDISCARD_DEFAULT;
                if (!fetch() || nextPts > target + tol) break;
                advance();
                if (stale(seq) && show && nowUs() - std::max(lastPresent, begun) > 70000) {
                    present();
                    d.dec->skip_frame = AVDISCARD_DEFAULT;
                    return false;
                }
                if (quit_) return false;
            }
            d.dec->skip_frame = AVDISCARD_DEFAULT;
            if (show) present();
            return true;
        };

        if (!ok) PostMessageW(notify_, msg_, NoVideo, 0);

        while (!quit_) {
            Command c;
            {
                std::unique_lock<std::mutex> lk(m_);
                vcv_.wait(lk, [&] { return quit_ || redraw_ || seq_ != seq; });
                if (quit_) break;
                if (seq_ == seq) {
                    redraw_ = false;
                    lk.unlock();
                    if (ok) owner->draw(w_, h_, back_);
                    if (owner->lost()) {
                        recover();
                        if (ok) locate(pausedPos_, true);
                    }
                    continue;
                }
                c = cmd_;
                seq = seq_;
                cmd_.steps = 0;
                if (cmd_.kind == Step) cmd_.kind = None;
            }
            if (!ok) {
                readyEpoch_ = c.epoch;
                continue;
            }
            if (c.kind == Seek) {
                if (locate(c.from, true) && !stale(seq)) PostMessageW(notify_, msg_, FrameShown, (LPARAM)seq);
            } else if (c.kind == Step) {
                if (!haveCur) locate(c.from, false);
                int n = c.steps;
                bool moved = false;
                for (; n > 0 && fetch(); n--) advance(), moved = true;
                for (; n < 0 && haveCur && curPts > 0; n++) {
                    i64 was = curPts;
                    locate(std::max<i64>(0, curPts - 1000), false);
                    moved = true;
                    if (curPts >= was) break;
                }
                if (moved) {
                    present();
                    pausedPos_ = std::max<i64>(0, curPts);
                    PostMessageW(notify_, msg_, FrameShown, (LPARAM)seq);
                }
            } else if (c.kind == Play) {
                i64 epoch = c.epoch;
                locate(c.from, true);
                readyEpoch_ = c.epoch;
                timeBeginPeriod(1);
                while (!stale(seq)) {
                    if (redraw_.exchange(false)) owner->draw(w_, h_, back_);
                    if (owner->lost()) {
                        recover();
                        if (!ok) break;
                        i64 at = mediaTime(epoch);
                        locate(at == INT64_MIN || at == INT64_MAX ? c.from : at, true);
                    }
                    i64 until = c.loop ? (i64)loopUntil_ : c.until, current;
                    bool more = fetch();
                    i64 t = mediaTime(epoch, &current);
                    auto nap = [&](i64 us) {
                        std::unique_lock<std::mutex> lk(m_);
                        vcv_.wait_for(lk, std::chrono::microseconds(us), [&] { return quit_ || seq_ != seq || redraw_; });
                    };
                    if (t == INT64_MAX) {  // the sound has already looped
                        epoch = current;
                        locate(loopStart_, true);
                        continue;
                    }
                    if (!more || nextPts >= until) {
                        nap(c.loop ? 4000 : 50000);
                        continue;
                    }
                    if (t == INT64_MIN || nextPts > t) {
                        nap(t == INT64_MIN ? 2000 : std::min<i64>(nextPts - t, 20000));
                        continue;
                    }
                    i64 late = t - nextPts;
                    advance();
                    // Far behind (slow decode): skip showing pictures, but never freeze.
                    if (late < info_.frameUs * 3 / 2 || nowUs() - lastPresent > 120000) present();
                    if (late > 3 * SEC) locate(t, true);
                }
                timeEndPeriod(1);
            }
        }
        av_frame_free(&cur);
        av_frame_free(&next);
        d.close();
    }
    CoUninitialize();
}
