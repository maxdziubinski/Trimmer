#include "media.h"
#include <share.h>

std::string utf8(const std::wstring& s) {
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string r(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), &r[0], n, nullptr, nullptr);
    return r;
}

std::wstring wide(const char* s) {
    if (!s || !*s) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring r(n ? n - 1 : 0, 0);
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s, -1, &r[0], n);
    return r;
}

std::wstring sysPath(const std::wstring& p) {
    if (p.size() < 240 || !p.compare(0, 4, L"\\\\?\\")) return p;
    if (!p.compare(0, 2, L"\\\\")) return L"\\\\?\\UNC" + p.substr(1);
    return p.size() > 2 && p[1] == L':' ? L"\\\\?\\" + p : p;
}

std::wstring avErr(int code) {
    switch (code) {
        case AVERROR_INVALIDDATA: return L"The file is damaged or not a supported media format.";
        case AVERROR(ENOENT): return L"The file could not be found.";
        case AVERROR(EACCES): return L"Access to the file was denied.";
        case AVERROR(ENOSPC): return L"There is not enough space on the disk.";
        case AVERROR(ENOMEM): return L"Not enough memory.";
    }
    char buf[256] = {};
    av_strerror(code, buf, sizeof buf);
    return wide(buf);
}

bool loadMediaLibs() {
    static std::mutex m;
    static bool ok = false;
    std::lock_guard<std::mutex> lk(m);
    if (ok) return true;
    wchar_t exe[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
    std::wstring dir(exe, n);
    dir.resize(dir.find_last_of(L'\\') + 1);
    // Order matters only for clarity: each library also finds its dependencies here.
    const wchar_t* libs[] = {FF_DLL_AVUTIL, FF_DLL_SWRESAMPLE, FF_DLL_SWSCALE, FF_DLL_AVCODEC, FF_DLL_AVFORMAT};
    for (auto l : libs)
        if (!LoadLibraryExW((dir + L"lib\\" + l).c_str(), nullptr,
                            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32))
            return false;
    av_log_set_level(getenv("TRIMMER_LOG") ? AV_LOG_INFO : AV_LOG_QUIET);
    return ok = true;
}

static int interruptCb(void* p) { return p && ((Abort*)p)->load(std::memory_order_relaxed); }

int openInput(const std::wstring& path, AVFormatContext** out, Abort* abort, int extraFlags, int blockSize) {
    AVFormatContext* f = avformat_alloc_context();
    if (!f) return AVERROR(ENOMEM);
    f->interrupt_callback = {interruptCb, abort};
    f->flags |= extraFlags;
    AVDictionary* o = nullptr;
    if (blockSize) av_dict_set_int(&o, "blocksize", blockSize, 0);
    int r = avformat_open_input(&f, utf8(path).c_str(), nullptr, &o);
    av_dict_free(&o);
    if (r < 0) return r;
    r = avformat_find_stream_info(f, nullptr);
    if (r < 0) {
        avformat_close_input(&f);
        return r;
    }
    *out = f;
    return 0;
}

static int bitsOf(const AVCodecParameters* p) {
    if (p->bits_per_raw_sample) return p->bits_per_raw_sample;
    if (int b = av_get_exact_bits_per_sample(p->codec_id)) return b;
    return 0;
}

int probeMedia(const std::wstring& path, MediaInfo& info, std::wstring& err, Abort* abort) {
    AVFormatContext* f = nullptr;
    int r = openInput(path, &f, abort);
    if (r < 0) {
        err = avErr(r);
        return r;
    }
    info = MediaInfo();
    info.path = path;
    info.demuxer = f->iformat->name;
    info.startUs = f->start_time == AV_NOPTS_VALUE ? 0 : f->start_time;
    info.fileSize = f->pb ? avio_size(f->pb) : 0;
    info.bitrate = f->bit_rate;

    for (unsigned i = 0; i < f->nb_streams; i++) {
        AVStream* s = f->streams[i];
        StreamInfo si;
        si.index = i;
        si.type = s->codecpar->codec_type;
        si.codec = s->codecpar->codec_id;
        si.cover = (s->disposition & (AV_DISPOSITION_ATTACHED_PIC | AV_DISPOSITION_TIMED_THUMBNAILS)) != 0;
        info.streams.push_back(si);
    }
    // av_find_best_stream may return cover art; only accept real video.
    int v = av_find_best_stream(f, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (v >= 0 && !info.streams[v].cover && avcodec_find_decoder(info.streams[v].codec) &&
        f->streams[v]->codecpar->width > 0)
        info.video = v;
    int a = av_find_best_stream(f, AVMEDIA_TYPE_AUDIO, -1, info.video, nullptr, 0);
    if (a >= 0 && avcodec_find_decoder(info.streams[a].codec) && f->streams[a]->codecpar->sample_rate > 0) info.audio = a;

    // Image and text files are "media" to FFmpeg, but there is nothing to trim.
    bool still = strstr(f->iformat->name, "_pipe") || !strcmp(f->iformat->name, "image2") || !strcmp(f->iformat->name, "tty");
    if ((info.video < 0 && info.audio < 0) || still) {
        avformat_close_input(&f);
        err = L"The file contains no audio or video that can be played.";
        return AVERROR_STREAM_NOT_FOUND;
    }

    i64 dur = f->duration == AV_NOPTS_VALUE ? 0 : f->duration;
    if (dur <= 0 || f->duration_estimation_method == AVFMT_DURATION_FROM_BITRATE) {
        // Headerless streams (raw AAC, some MP3) only have a guessed duration.
        // Reading packets without decoding is fast and gives the true one.
        AVPacket* p = av_packet_alloc();
        i64 end = 0;
        int main = info.video >= 0 ? info.video : info.audio;
        while ((r = av_read_frame(f, p)) >= 0) {
            if (p->stream_index == main && p->pts != AV_NOPTS_VALUE)
                end = std::max(end, tsToUs(p->pts + p->duration, f->streams[main]->time_base, info.startUs));
            av_packet_unref(p);
        }
        av_packet_free(&p);
        if (abort && *abort) {
            avformat_close_input(&f);
            return AVERROR_EXIT;
        }
        if (end > 0) dur = end;
    }
    info.durationUs = dur;

    if (info.video >= 0) {
        AVStream* s = f->streams[info.video];
        AVCodecParameters* p = s->codecpar;
        info.vcodec = p->codec_id;
        AVRational sar = av_guess_sample_aspect_ratio(f, s, nullptr);
        info.width = p->width;
        info.height = p->height;
        if (sar.num > 0 && sar.den > 0) info.width = (int)av_rescale(p->width, sar.num, sar.den);
        if (auto sd = av_packet_side_data_get(p->coded_side_data, p->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX))
            if (sd->size >= 36) {
                double deg = -av_display_rotation_get((const int32_t*)sd->data);
                if (deg == deg) info.rotation = ((int)(deg / 90 + (deg < 0 ? -0.5 : 0.5)) * 90 % 360 + 360) % 360;
            }
        if (info.rotation % 180) std::swap(info.width, info.height);
        AVRational fr = av_guess_frame_rate(f, s, nullptr);
        info.fps = fr.num > 0 && fr.den > 0 ? av_q2d(fr) : 25.0;
        if (info.fps > 1000) info.fps = 25;
        info.frameUs = (i64)(1e6 / info.fps + 0.5);
        if (auto d = av_pix_fmt_desc_get((AVPixelFormat)p->format)) info.vbits = d->comp[0].depth;
        info.hdr = p->color_trc == AVCOL_TRC_SMPTE2084 || p->color_trc == AVCOL_TRC_ARIB_STD_B67;
    }
    if (info.audio >= 0) {
        AVCodecParameters* p = f->streams[info.audio]->codecpar;
        info.acodec = p->codec_id;
        info.rate = p->sample_rate;
        info.channels = p->ch_layout.nb_channels;
        info.abitrate = p->bit_rate ? p->bit_rate : (info.video < 0 ? f->bit_rate : 0);
        info.abits = bitsOf(p);
    }
    avformat_close_input(&f);
    if (info.durationUs <= 0) {
        err = L"The file is empty or its duration could not be determined.";
        return AVERROR_INVALIDDATA;
    }
    return 0;
}

void seekInput(AVFormatContext* fmt, int stream, i64 us, i64 startUs) {
    i64 abs = std::max<i64>(us, 0) + startUs;
    AVRational tb = fmt->streams[stream]->time_base;
    i64 ts = av_rescale_q_rnd(abs, US_TB, tb, AV_ROUND_DOWN);
    // Transport and program streams are searched by timestamp, which can miss the
    // very first packets; the beginning is simply byte zero.
    if (us <= 0 && (fmt->iformat->flags & AVFMT_TS_DISCONT) && av_seek_frame(fmt, -1, 0, AVSEEK_FLAG_BYTE) >= 0) return;
    if (av_seek_frame(fmt, stream, ts, AVSEEK_FLAG_BACKWARD) >= 0) return;
    if (avformat_seek_file(fmt, -1, INT64_MIN, abs, abs, 0) >= 0) return;
    if (av_seek_frame(fmt, stream, INT64_MIN / 4, AVSEEK_FLAG_ANY) >= 0) return;
    av_seek_frame(fmt, -1, 0, AVSEEK_FLAG_BYTE);
}

// ---------------------------------------------------------------- StreamDecoder

AVPixelFormat StreamDecoder::getFormat(AVCodecContext* c, const AVPixelFormat* list) {
    auto self = (StreamDecoder*)c->opaque;
    for (auto p = list; *p != AV_PIX_FMT_NONE; p++)
        if (*p == AV_PIX_FMT_D3D11) {
            self->hwOffered_ = true;
            return *p;
        }
    // Called again without D3D11 when the driver rejected the stream.
    if (self->hwOffered_) self->hwFailed_ = true;
    return avcodec_default_get_format(c, list);
}

int StreamDecoder::open(const MediaInfo& info, int stream, Abort* abort, int threads, AVBufferRef* hw) {
    close();
    abort_ = abort;
    index_ = stream;
    startUs = info.startUs;
    int r = openInput(info.path, &fmt, abort);
    if (r < 0) return r;
    if (stream >= (int)fmt->nb_streams) return AVERROR_STREAM_NOT_FOUND;
    st = fmt->streams[stream];
    for (unsigned i = 0; i < fmt->nb_streams; i++) fmt->streams[i]->discard = (int)i == stream ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
    const AVCodec* codec = avcodec_find_decoder(st->codecpar->codec_id);
    if (st->codecpar->codec_id == AV_CODEC_ID_AV1 && !hw)  // the native AV1 decoder is hardware-only
        if (auto c = avcodec_find_decoder_by_name("libdav1d")) codec = c;
    if (st->codecpar->codec_id == AV_CODEC_ID_AV1 && hw)
        if (auto c = avcodec_find_decoder_by_name("av1")) codec = c;
    if (!codec) return AVERROR_DECODER_NOT_FOUND;
    dec = avcodec_alloc_context3(codec);
    pkt_ = av_packet_alloc();
    if (!dec || !pkt_) return AVERROR(ENOMEM);
    if ((r = avcodec_parameters_to_context(dec, st->codecpar)) < 0) return r;
    dec->pkt_timebase = st->time_base;
    dec->thread_count = threads;
    dec->opaque = this;
    if (hw) {
        dec->hw_device_ctx = av_buffer_ref(hw);
        dec->get_format = getFormat;
        dec->extra_hw_frames = 4;
    }
    hwOffered_ = hwFailed_ = draining_ = false;
    return avcodec_open2(dec, codec, nullptr);
}

void StreamDecoder::close() {
    avcodec_free_context(&dec);
    if (fmt) avformat_close_input(&fmt);
    if (pkt_) av_packet_free(&pkt_);
    st = nullptr;
}

int StreamDecoder::next(AVFrame* f) {
    for (;;) {
        if (abort_ && *abort_) return AVERROR_EXIT;
        int r = avcodec_receive_frame(dec, f);
        if (r >= 0) return 1;
        if (r == AVERROR_EOF) return 0;
        if (r == AVERROR(ENOMEM)) return r;
        if (draining_) {
            if (r == AVERROR(EAGAIN)) return 0;
            continue;  // a damaged frame while draining; keep collecting
        }
        r = av_read_frame(fmt, pkt_);
        if (r == AVERROR(EAGAIN)) continue;
        if (r < 0) {
            draining_ = true;
            avcodec_send_packet(dec, nullptr);
            continue;
        }
        // Damaged packets are skipped, matching what players do.
        if (pkt_->stream_index == index_) avcodec_send_packet(dec, pkt_);
        av_packet_unref(pkt_);
    }
}

i64 StreamDecoder::pts(const AVFrame* f) const {
    i64 t = f->best_effort_timestamp != AV_NOPTS_VALUE ? f->best_effort_timestamp : f->pts;
    return t == AV_NOPTS_VALUE ? AV_NOPTS_VALUE : tsToUs(t, st->time_base, startUs);
}

int StreamDecoder::seek(i64 us, i64 preroll, AVFrame* f) {
    // Containers without a keyframe index (MPEG-TS, some AVI) can land after the
    // wanted keyframe, so step further back until the first frame is early enough.
    static const i64 back[] = {0, 2 * SEC, 10 * SEC, 40 * SEC, INT64_MAX / 4};
    int r = 0;
    for (i64 b : back) {
        i64 to = us - preroll - b;
        seekInput(fmt, index_, to, startUs);
        avcodec_flush_buffers(dec);
        draining_ = false;
        r = next(f);
        if (r < 0) return r;
        if (r == 1) {
            i64 t = pts(f);
            if (t == AV_NOPTS_VALUE || t <= us + 500) return 1;
        }
        if (to <= 0) break;
    }
    return r;
}

// ---------------------------------------------------------------- audio

i64 SampleClock::place(i64 ptsUs, int samples, int rate) {
    i64 pos = ptsUs == AV_NOPTS_VALUE ? AV_NOPTS_VALUE : av_rescale(ptsUs, rate, SEC);
    if (expected != AV_NOPTS_VALUE && (pos == AV_NOPTS_VALUE || llabs(pos - expected) < rate / 20)) pos = expected;
    if (pos == AV_NOPTS_VALUE) pos = 0;
    expected = pos + samples;
    return pos;
}

int AudioReader::open(const MediaInfo& info, int stream, Abort* abort) {
    int r = d_.open(info, stream, abort);
    if (r < 0) return r;
    rate = d_.dec->sample_rate;
    channels = d_.dec->ch_layout.nb_channels;
    if (!held_) held_ = av_frame_alloc();
    heldResult_ = -2;
    clock_.reset();
    return rate > 0 && channels > 0 ? 0 : AVERROR_INVALIDDATA;
}

void AudioReader::seek(i64 sample) {
    av_frame_unref(held_);
    clock_.reset();
    // Lossy codecs need a few frames of run-in before their output is correct.
    heldResult_ = d_.seek(toUs(sample, rate), SEC / 5, held_);
}

int AudioReader::read(AVFrame* f, i64* pos) {
    int r;
    if (heldResult_ != -2) {
        r = heldResult_;
        heldResult_ = -2;
        if (r == 1) {
            av_frame_unref(f);
            av_frame_move_ref(f, held_);
        }
    } else {
        r = d_.next(f);
    }
    if (r == 1) *pos = clock_.place(d_.pts(f), f->nb_samples, rate);
    return r;
}
