#include "exporter.h"
extern "C" {
#include <libavutil/intreadwrite.h>
}

const OutFormat kFormats[] = {
    {"mp4", L"MP4", "mp4", L".mp4", true, AV_CODEC_ID_H264, AV_CODEC_ID_AAC},
    {"mkv", L"MKV", "matroska", L".mkv", true, AV_CODEC_ID_H264, AV_CODEC_ID_AAC},
    {"mov", L"MOV", "mov", L".mov", true, AV_CODEC_ID_H264, AV_CODEC_ID_AAC},
    {"webm", L"WebM", "webm", L".webm", true, AV_CODEC_ID_VP9, AV_CODEC_ID_OPUS},
    {"mp3", L"MP3", "mp3", L".mp3", false, AV_CODEC_ID_NONE, AV_CODEC_ID_MP3},
    {"m4a", L"M4A (AAC)", "ipod", L".m4a", false, AV_CODEC_ID_NONE, AV_CODEC_ID_AAC},
    {"wav", L"WAV", "wav", L".wav", false, AV_CODEC_ID_NONE, AV_CODEC_ID_PCM_S16LE},
    {"flac", L"FLAC", "flac", L".flac", false, AV_CODEC_ID_NONE, AV_CODEC_ID_FLAC},
    {"ogg", L"OGG (Vorbis)", "ogg", L".ogg", false, AV_CODEC_ID_NONE, AV_CODEC_ID_VORBIS},
    {"opus", L"Opus", "opus", L".opus", false, AV_CODEC_ID_NONE, AV_CODEC_ID_OPUS},
};
const int kFormatCount = ARRAYSIZE(kFormats);

// File extensions that can be written back in kind, with the codecs to use when
// the source codec itself cannot be encoded or stored.
static const struct { const wchar_t* ext; const char* muxer; AVCodecID v, a; } kContainers[] = {
    {L".mp4", "mp4", AV_CODEC_ID_H264, AV_CODEC_ID_AAC},      {L".m4v", "mp4", AV_CODEC_ID_H264, AV_CODEC_ID_AAC},
    {L".mov", "mov", AV_CODEC_ID_H264, AV_CODEC_ID_AAC},      {L".qt", "mov", AV_CODEC_ID_H264, AV_CODEC_ID_AAC},
    {L".mkv", "matroska", AV_CODEC_ID_H264, AV_CODEC_ID_AAC}, {L".webm", "webm", AV_CODEC_ID_VP9, AV_CODEC_ID_OPUS},
    {L".avi", "avi", AV_CODEC_ID_MPEG4, AV_CODEC_ID_MP3},     {L".wmv", "asf", AV_CODEC_ID_WMV2, AV_CODEC_ID_WMAV2},
    {L".asf", "asf", AV_CODEC_ID_WMV2, AV_CODEC_ID_WMAV2},    {L".ts", "mpegts", AV_CODEC_ID_H264, AV_CODEC_ID_AAC},
    {L".mts", "mpegts", AV_CODEC_ID_H264, AV_CODEC_ID_AC3},   {L".m2ts", "mpegts", AV_CODEC_ID_H264, AV_CODEC_ID_AC3},
    {L".mpg", "vob", AV_CODEC_ID_MPEG2VIDEO, AV_CODEC_ID_MP2}, {L".mpeg", "vob", AV_CODEC_ID_MPEG2VIDEO, AV_CODEC_ID_MP2},
    {L".vob", "vob", AV_CODEC_ID_MPEG2VIDEO, AV_CODEC_ID_AC3}, {L".flv", "flv", AV_CODEC_ID_H264, AV_CODEC_ID_AAC},
    {L".3gp", "3gp", AV_CODEC_ID_H264, AV_CODEC_ID_AAC},
    {L".mp3", "mp3", AV_CODEC_ID_NONE, AV_CODEC_ID_MP3},      {L".mp2", "mp2", AV_CODEC_ID_NONE, AV_CODEC_ID_MP2},
    {L".wav", "wav", AV_CODEC_ID_NONE, AV_CODEC_ID_PCM_S16LE}, {L".w64", "w64", AV_CODEC_ID_NONE, AV_CODEC_ID_PCM_S16LE},
    {L".flac", "flac", AV_CODEC_ID_NONE, AV_CODEC_ID_FLAC},   {L".m4a", "ipod", AV_CODEC_ID_NONE, AV_CODEC_ID_AAC},
    {L".m4b", "ipod", AV_CODEC_ID_NONE, AV_CODEC_ID_AAC},     {L".aac", "adts", AV_CODEC_ID_NONE, AV_CODEC_ID_AAC},
    {L".ogg", "ogg", AV_CODEC_ID_NONE, AV_CODEC_ID_VORBIS},   {L".oga", "ogg", AV_CODEC_ID_NONE, AV_CODEC_ID_VORBIS},
    {L".opus", "opus", AV_CODEC_ID_NONE, AV_CODEC_ID_OPUS},   {L".wma", "asf", AV_CODEC_ID_NONE, AV_CODEC_ID_WMAV2},
    {L".mka", "matroska", AV_CODEC_ID_NONE, AV_CODEC_ID_AAC}, {L".aiff", "aiff", AV_CODEC_ID_NONE, AV_CODEC_ID_PCM_S16BE},
    {L".aif", "aiff", AV_CODEC_ID_NONE, AV_CODEC_ID_PCM_S16BE}, {L".ac3", "ac3", AV_CODEC_ID_NONE, AV_CODEC_ID_AC3},
    {L".eac3", "eac3", AV_CODEC_ID_NONE, AV_CODEC_ID_EAC3},   {L".caf", "caf", AV_CODEC_ID_NONE, AV_CODEC_ID_PCM_S16BE},
    {L".wv", "wv", AV_CODEC_ID_NONE, AV_CODEC_ID_NONE},       {L".amr", "amr", AV_CODEC_ID_NONE, AV_CODEC_ID_NONE},
};

// ------------------------------------------------------------------ planning

static bool canStore(const char* muxer, AVCodecID codec) {
    const AVOutputFormat* f = av_guess_format(muxer, nullptr, nullptr);
    return f && codec != AV_CODEC_ID_NONE && avformat_query_codec(f, codec, FF_COMPLIANCE_NORMAL) == 1;
}

static const char* encoderName(AVCodecID id) {
    switch (id) {
        case AV_CODEC_ID_H264: return "libx264";
        case AV_CODEC_ID_HEVC: return "libx265";
        case AV_CODEC_ID_VP9: return "libvpx-vp9";
        case AV_CODEC_ID_MP3: return "libmp3lame";
        case AV_CODEC_ID_OPUS: return "libopus";
        case AV_CODEC_ID_VORBIS: return "libvorbis";
        default: return nullptr;
    }
}
static const AVCodec* encoderFor(AVCodecID id) {
    if (id == AV_CODEC_ID_NONE) return nullptr;
    auto n = encoderName(id);
    return n ? avcodec_find_encoder_by_name(n) : avcodec_find_encoder(id);
}

static bool isPcm(AVCodecID id) { return id >= AV_CODEC_ID_PCM_S16LE && id < AV_CODEC_ID_ADPCM_IMA_QT; }
static bool isLosslessAudio(AVCodecID id) { return isPcm(id) || id == AV_CODEC_ID_FLAC || id == AV_CODEC_ID_ALAC; }
static bool isIntraOnly(AVCodecID id) {
    auto d = avcodec_descriptor_get(id);
    return d && (d->props & AV_CODEC_PROP_INTRA_ONLY);
}

static std::wstring extOf(const std::wstring& p) {
    size_t d = p.find_last_of(L'.'), s = p.find_last_of(L"\\/");
    if (d == std::wstring::npos || (s != std::wstring::npos && d < s)) return {};
    std::wstring e = p.substr(d);
    for (auto& c : e) c = towlower(c);
    return e;
}

ExportPlan planExport(const MediaInfo& info, const std::string& format, bool precise) {
    ExportPlan p;
    AVCodecID defV = AV_CODEC_ID_NONE, defA = AV_CODEC_ID_NONE;
    bool convert = false;  // a named target: its codec is part of the request
    bool audioOnly = !info.hasVideo() || format == "audio";
    const OutFormat* of = nullptr;
    for (auto& f : kFormats)
        if (format == f.id) of = &f;

    if (of) {
        convert = true;
        if (!of->video) audioOnly = true;
        p.muxer = of->muxer, p.ext = of->ext, defV = of->vcodec, defA = of->acodec;
    } else if (!audioOnly || !info.hasVideo()) {
        // Original format, if this program can write it.
        std::wstring ext = extOf(info.path);
        for (auto& c : kContainers)
            if (ext == c.ext) {
                AVCodecID main = info.hasVideo() ? info.vcodec : info.acodec;
                AVCodecID def = info.hasVideo() ? c.v : c.a;
                if (canStore(c.muxer, main) || (def != AV_CODEC_ID_NONE && precise))
                    p.muxer = c.muxer, p.ext = c.ext, defV = c.v, defA = c.a;
            }
    }
    if (p.muxer.empty() && audioOnly) {
        // The natural container of the audio track.
        static const struct { AVCodecID id; const char* m; const wchar_t* e; } nat[] = {
            {AV_CODEC_ID_AAC, "ipod", L".m4a"},   {AV_CODEC_ID_ALAC, "ipod", L".m4a"}, {AV_CODEC_ID_MP3, "mp3", L".mp3"},
            {AV_CODEC_ID_MP2, "mp2", L".mp2"},    {AV_CODEC_ID_OPUS, "opus", L".opus"}, {AV_CODEC_ID_VORBIS, "ogg", L".ogg"},
            {AV_CODEC_ID_FLAC, "flac", L".flac"}, {AV_CODEC_ID_AC3, "ac3", L".ac3"},    {AV_CODEC_ID_EAC3, "eac3", L".eac3"},
            {AV_CODEC_ID_WMAV2, "asf", L".wma"},  {AV_CODEC_ID_WMAV1, "asf", L".wma"},  {AV_CODEC_ID_WMAPRO, "asf", L".wma"},
        };
        defA = AV_CODEC_ID_AAC;
        for (auto& n : nat)
            if (n.id == info.acodec) p.muxer = n.m, p.ext = n.e;
        if (p.muxer.empty() && isPcm(info.acodec)) p.muxer = "wav", p.ext = L".wav", defA = AV_CODEC_ID_PCM_S16LE;
        if (p.muxer.empty()) p.muxer = "matroska", p.ext = L".mka";
    } else if (p.muxer.empty()) {
        p.muxer = "matroska", p.ext = L".mkv", defV = AV_CODEC_ID_H264, defA = AV_CODEC_ID_AAC;
    }
    p.video = !audioOnly;
    const char* mux = p.muxer.c_str();

    if (p.video) {
        StreamPlan v;
        v.index = info.video;
        v.type = AVMEDIA_TYPE_VIDEO;
        bool store = canStore(mux, info.vcodec);
        if (store && (!precise || isIntraOnly(info.vcodec))) {
            v.codec = info.vcodec;
        } else {
            v.encode = true;
            v.codec = defV;
            // Stay with the source's codec family where an encoder exists.
            bool same = info.vcodec == AV_CODEC_ID_H264 || info.vcodec == AV_CODEC_ID_HEVC;
            if (same && store) v.codec = info.vcodec;
            // 10-bit H.264 plays almost nowhere; HEVC keeps the depth.
            if (v.codec == AV_CODEC_ID_H264 && info.vbits > 8 && info.vcodec != AV_CODEC_ID_H264 && canStore(mux, AV_CODEC_ID_HEVC))
                v.codec = AV_CODEC_ID_HEVC;
        }
        p.streams.push_back(v);
        if (!v.encode)  // further video tracks can only come along as copies
            for (auto& s : info.streams)
                if (s.type == AVMEDIA_TYPE_VIDEO && !s.cover && s.index != info.video) {
                    if (canStore(mux, s.codec) && !precise) p.streams.push_back({s.index, s.type, false, false, s.codec});
                    else p.droppedOther++;
                }
    }

    auto planAudio = [&](int index, AVCodecID codec) {
        StreamPlan a;
        a.index = index;
        a.type = AVMEDIA_TYPE_AUDIO;
        bool store = canStore(mux, codec);
        bool sameEnc = store && encoderFor(codec);
        bool targetOk = store;
        if (convert && audioOnly && codec != of->acodec) {
            // "WAV" accepts any PCM and "M4A" also Apple Lossless; otherwise the
            // named codec is what was asked for.
            targetOk = store && ((isPcm(codec) && isPcm(of->acodec)) || (codec == AV_CODEC_ID_ALAC && of->acodec == AV_CODEC_ID_AAC));
            sameEnc = sameEnc && targetOk;
        }
        if (audioOnly && isLosslessAudio(codec) && sameEnc) {
            // Decoding and re-encoding is bit-identical here, exact to the sample,
            // and avoids the stale headers a FLAC packet copy would leave behind.
            a.encode = a.lossless = true;
            a.codec = codec;
        } else if (targetOk && (!precise || !encoderFor(codec))) {
            a.codec = codec;
        } else {
            a.encode = true;
            a.codec = sameEnc && targetOk ? codec : defA;
            if (p.muxer == "wav" && a.codec == AV_CODEC_ID_PCM_S16LE && info.abits > 16 && isLosslessAudio(codec))
                a.codec = AV_CODEC_ID_PCM_S24LE;
            a.lossless = isLosslessAudio(codec) && isLosslessAudio(a.codec);
        }
        p.streams.push_back(a);
    };
    if (audioOnly) {
        if (info.hasAudio()) planAudio(info.audio, info.acodec);
    } else {
        for (auto& s : info.streams)
            if (s.type == AVMEDIA_TYPE_AUDIO) {
                if (canStore(mux, s.codec) || (avcodec_find_decoder(s.codec) && encoderFor(defA))) planAudio(s.index, s.codec);
                else p.droppedOther++;
            }
    }

    // Covers, subtitles and embedded fonts are only ever copied.
    bool coverOk = p.muxer == "mp3" || p.muxer == "flac" || p.muxer == "ipod" || p.muxer == "mp4";
    for (auto& s : info.streams) {
        if (s.cover && coverOk && (s.codec == AV_CODEC_ID_MJPEG || s.codec == AV_CODEC_ID_PNG))
            p.streams.push_back({s.index, AVMEDIA_TYPE_ATTACHMENT, false, false, s.codec});
        if (!p.video) continue;
        if (s.type == AVMEDIA_TYPE_SUBTITLE) {
            if (canStore(mux, s.codec)) p.streams.push_back({s.index, s.type, false, false, s.codec});
            else p.droppedSubs++;
        }
        if (s.type == AVMEDIA_TYPE_ATTACHMENT && p.muxer == "matroska")
            p.streams.push_back({s.index, AVMEDIA_TYPE_DATA, false, false, s.codec});
    }
    p.ok = p.find(AVMEDIA_TYPE_VIDEO) || p.find(AVMEDIA_TYPE_AUDIO);
    return p;
}

// ------------------------------------------------------------- cut analysis

static i64 packetTime(const AVPacket* p, const AVStream* s, i64 startUs) {
    i64 t = p->pts != AV_NOPTS_VALUE ? p->pts : p->dts;
    return t == AV_NOPTS_VALUE ? AV_NOPTS_VALUE : tsToUs(t, s->time_base, startUs);
}
static i64 packetDts(const AVPacket* p, const AVStream* s, i64 startUs) {
    i64 t = p->dts != AV_NOPTS_VALUE ? p->dts : p->pts;
    return t == AV_NOPTS_VALUE ? AV_NOPTS_VALUE : tsToUs(t, s->time_base, startUs);
}
// Typed timestamps have 1 ms resolution, so a cut this close to a frame means that frame.
static i64 tolerance(const MediaInfo& info) { return info.frameUs ? std::min<i64>(1500, info.frameUs / 4) : 1500; }

static CutPoints cutPoints(AVFormatContext* f, const MediaInfo& info, i64 start, i64 end, Abort* abort) {
    CutPoints c;
    AVStream* s = f->streams[info.video];
    i64 tol = tolerance(info);
    AVPacket* p = av_packet_alloc();
    i64 best = AV_NOPTS_VALUE, first = AV_NOPTS_VALUE, next = AV_NOPTS_VALUE;
    c.frame = start;
    for (i64 back : {(i64)0, 5 * SEC, 30 * SEC, 120 * SEC, INT64_MAX / 4}) {
        seekInput(f, info.video, start + tol - back, info.startUs);
        while (!(abort && *abort) && av_read_frame(f, p) >= 0) {
            if (p->stream_index != info.video) { av_packet_unref(p); continue; }
            i64 t = packetTime(p, s, info.startUs), d = packetDts(p, s, info.startUs);
            bool key = p->flags & AV_PKT_FLAG_KEY;
            av_packet_unref(p);
            if (t == AV_NOPTS_VALUE) continue;
            if (best != AV_NOPTS_VALUE && next == AV_NOPTS_VALUE && t > best) next = d;
            if (key && t <= start + tol) best = t, next = AV_NOPTS_VALUE;
            if (t <= start + tol && (c.frame == start || t > c.frame)) c.frame = t;
            if (key && first == AV_NOPTS_VALUE) first = t;
            if (d > start + tol && (next != AV_NOPTS_VALUE || best == AV_NOPTS_VALUE)) break;
        }
        if (best != AV_NOPTS_VALUE || start - back <= 0 || (abort && *abort)) break;
    }
    // Nothing at or before the start (video begins late): use the first keyframe.
    c.start = best != AV_NOPTS_VALUE ? best : first;
    c.valid = c.start != AV_NOPTS_VALUE && !(abort && *abort);
    c.dts = next != AV_NOPTS_VALUE ? next - info.frameUs : c.start;
    c.end = end;
    if (c.valid) {
        // Simulate the end rule of the copy loop: frames after the cut are only
        // kept when frames before it depend on them.
        i64 held = AV_NOPTS_VALUE;
        i64 last = AV_NOPTS_VALUE;
        seekInput(f, info.video, std::max(c.start, end - SEC), info.startUs);
        while (!(abort && *abort) && av_read_frame(f, p) >= 0) {
            if (p->stream_index != info.video) { av_packet_unref(p); continue; }
            i64 t = packetTime(p, s, info.startUs), d = packetDts(p, s, info.startUs);
            i64 dur = p->duration > 0 ? av_rescale_q(p->duration, s->time_base, US_TB) : info.frameUs;
            av_packet_unref(p);
            if (t == AV_NOPTS_VALUE) continue;
            if (d >= end - tol) break;
            if (t >= end - tol) held = std::max(held, t + dur);
            else last = std::max({last, held, t + dur});
        }
        if (last != AV_NOPTS_VALUE && last > end + std::max(tol, info.frameUs / 2)) c.end = last;
    }
    av_packet_free(&p);
    return c;
}

CutPoints findCutPoints(const MediaInfo& info, i64 start, i64 end, Abort* abort) {
    AVFormatContext* f = nullptr;
    if (!info.hasVideo() || openInput(info.path, &f, abort, AVFMT_FLAG_GENPTS) < 0) return {};
    for (unsigned i = 0; i < f->nb_streams; i++)
        if ((int)i != info.video) f->streams[i]->discard = AVDISCARD_ALL;
    CutPoints c = cutPoints(f, info, start, end, abort);
    avformat_close_input(&f);
    return c;
}

// ---------------------------------------------------------------- exporting

template <class T> static std::vector<T> supported(const AVCodec* c, AVCodecConfig what) {
    const void* list = nullptr;
    int n = 0;
    std::vector<T> v;
    if (avcodec_get_supported_config(nullptr, c, what, 0, &list, &n) >= 0 && list)
        v.assign((const T*)list, (const T*)list + n);
    return v;
}

namespace {

struct Job;

// State of one output stream.
struct Track {
    StreamPlan plan;
    Job* job = nullptr;
    AVStream *in = nullptr, *out = nullptr;
    AVCodecContext *dec = nullptr, *enc = nullptr;
    bool done = false, started = false;
    i64 lastDts = AV_NOPTS_VALUE;

    // copy
    std::vector<AVPacket*> pending;

    // audio encode
    SampleClock clock;
    SwrContext* swr = nullptr;
    AVAudioFifo* fifo = nullptr;
    AVChannelLayout inLayout = {};
    int inFormat = -1, inRate = 0;
    i64 cursor = 0, first = 0, last = 0;  // source samples
    i64 outPts = 0;

    // video encode
    SwsContext* sws = nullptr;
    AVFrame* held = nullptr;
    i64 heldUs = 0;
    AVRational encTb = {};
    bool cfr = false;
    i64 lastPts = AV_NOPTS_VALUE;

    ~Track() {
        for (auto p : pending) av_packet_free(&p);
        avcodec_free_context(&dec);
        avcodec_free_context(&enc);
        swr_free(&swr);
        if (fifo) av_audio_fifo_free(fifo);
        av_channel_layout_uninit(&inLayout);
        sws_freeContext(sws);
        av_frame_free(&held);
    }
};

struct Job {
    const MediaInfo& info;
    const ExportSettings& set;
    ExportPlan plan;
    Abort* abort;
    AVFormatContext *in = nullptr, *out = nullptr;
    std::vector<std::unique_ptr<Track>> tracks;
    std::vector<Track*> byInput;
    AVPacket *pkt = nullptr, *opkt = nullptr;
    AVFrame *frame = nullptr, *conv = nullptr;
    i64 base = 0, end = 0, tol = 0;
    i64 zero = 0;       // source time that becomes 0 in the output; `base` except in AVI
    bool avi = false;   // no presentation times, no track offsets: everything follows decode order
    i64 written = 0;
    bool audioCopyOnly = false, gapless = false;
    i64 realStart = AV_NOPTS_VALUE;  // set when it differs from `base`
    i64 maxEnd = 0;
    std::wstring error;

    Job(const MediaInfo& i, const ExportSettings& s, Abort* a) : info(i), set(s), abort(a) {}
    ~Job() {
        tracks.clear();
        av_packet_free(&pkt);
        av_packet_free(&opkt);
        av_frame_free(&frame);
        av_frame_free(&conv);
        if (out) {
            if (out->pb) avio_closep(&out->pb);
            avformat_free_context(out);
        }
        if (in) avformat_close_input(&in);
    }

    int fail(int r, const wchar_t* what) {
        if (error.empty() && !(abort && *abort)) error = std::wstring(what) + L" " + avErr(r);
        return r;
    }
    int write(Track& t, AVPacket* p, AVRational tb);
    int openAudioEncoder(Track& t);
    int openVideoEncoder(Track& t, const AVFrame* f);
    int setup(const std::wstring& tmp);
    int copyPacket(Track& t, AVPacket* p);
    int copyAudioOnly(Track& t, AVPacket* p);
    int decodePacket(Track& t, AVPacket* p);
    int audioFrame(Track& t, AVFrame* f);
    int audioSilence(Track& t, i64 samples);
    int convertAudio(Track& t, const uint8_t** data, int n);
    int drainFifo(Track& t, bool flush);
    int videoFrame(Track& t, AVFrame* f);
    int encodeVideo(Track& t, AVFrame* f, i64 us);
    int encode(Track& t, AVFrame* f);
    int finish(Track& t);
    int headerWritten = 0;
    std::vector<std::pair<Track*, AVPacket*>> early;  // packets made before the header
    int writeHeader();
};

int Job::write(Track& t, AVPacket* p, AVRational tb) {
    p->stream_index = t.out ? t.out->index : 0;
    if (!headerWritten) {
        // Encoders for video are opened on their first frame, which must come
        // before the header; anything ready earlier waits here.
        AVPacket* c = av_packet_alloc();
        if (!c) return AVERROR(ENOMEM);
        av_packet_move_ref(c, p);
        c->time_base = tb;
        early.push_back({&t, c});
        return 0;
    }
    av_packet_rescale_ts(p, tb, t.out->time_base);
    p->pos = -1;
    if (p->dts != AV_NOPTS_VALUE) {
        // Rounding between time bases can make neighbours collide.
        if (t.lastDts != AV_NOPTS_VALUE && p->dts <= t.lastDts && t.plan.type != AVMEDIA_TYPE_SUBTITLE) {
            i64 d = t.lastDts + 1;
            if (p->pts != AV_NOPTS_VALUE && p->pts < d) p->pts = d;
            p->dts = d;
        }
        t.lastDts = p->dts;
    }
    int r = av_interleaved_write_frame(out, p);
    // A copied packet the muxer finds malformed is damage in the source: leave it
    // out, as a player would. Errors from the disk are different and final.
    if (!t.enc && (r == AVERROR_INVALIDDATA || r == AVERROR(EINVAL))) return 0;
    if (r >= 0) written++;
    return r < 0 ? fail(r, L"Writing the output file failed.") : 0;
}

int Job::writeHeader() {
    for (auto& tp : tracks)
        if (tp->enc) {
            int r = avcodec_parameters_from_context(tp->out->codecpar, tp->enc);
            if (r < 0) return fail(r, L"Could not set up the output.");
            // Rotation lives in the container, not in the encoded pictures.
            auto src = tp->in->codecpar;
            if (tp->plan.type == AVMEDIA_TYPE_VIDEO)
                if (auto sd = av_packet_side_data_get(src->coded_side_data, src->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX))
                    if (auto d = av_packet_side_data_new(&tp->out->codecpar->coded_side_data, &tp->out->codecpar->nb_coded_side_data,
                                                         AV_PKT_DATA_DISPLAYMATRIX, sd->size, 0))
                        memcpy(d->data, sd->data, sd->size);
            tp->out->time_base = tp->enc->time_base;
        }
    AVDictionary* o = nullptr;
    if (!strcmp(out->oformat->name, "wav")) av_dict_set(&o, "rf64", "auto", 0);
    if (!strcmp(out->oformat->name, "matroska")) av_dict_set(&o, "default_mode", "passthrough", 0);
    int r = avformat_write_header(out, &o);
    av_dict_free(&o);
    if (r < 0) return fail(r, L"The output format rejected these streams.");
    headerWritten = 1;
    for (auto& tp : tracks)
        if (tp->plan.type == AVMEDIA_TYPE_ATTACHMENT && tp->in->attached_pic.data) {
            if ((r = av_packet_ref(opkt, &tp->in->attached_pic)) < 0) return r;
            opkt->pts = opkt->dts = 0;
            opkt->stream_index = tp->out->index;
            r = av_interleaved_write_frame(out, opkt);
            if (r < 0) return fail(r, L"Writing the cover image failed.");
        }
    for (auto& e : early) {
        r = write(*e.first, e.second, e.second->time_base);
        av_packet_free(&e.second);
        if (r < 0) return r;
    }
    early.clear();
    return 0;
}

static i64 pickBitrate(AVCodecID codec, int ch, int rate, i64 srcRate, bool sameCodec) {
    i64 kb;
    i64 src = sameCodec ? srcRate / 1000 : 0;
    switch (codec) {
        case AV_CODEC_ID_MP3: {
            static const int v1[] = {128, 160, 192, 224, 256, 320};
            kb = std::max<i64>(src, ch == 1 ? 128 : (sameCodec ? 192 : 256));
            i64 pick = 320;
            for (int b : v1)
                if (b >= kb - 2) { pick = b; break; }
            kb = std::min<i64>(pick, rate < 16000 ? 64 : rate < 32000 ? 160 : 320);
            break;
        }
        case AV_CODEC_ID_AAC: kb = std::min<i64>(std::max<i64>(src * 11 / 10, 128 * ch), std::min(6 * rate / 1000 * ch, 256 * ch)); break;
        case AV_CODEC_ID_OPUS: kb = std::min<i64>(std::max<i64>(src, 96 * ch), 256 * ch); break;
        case AV_CODEC_ID_WMAV2: kb = std::min<i64>(std::max<i64>(src, 96 * ch), 320); break;
        case AV_CODEC_ID_MP2: kb = ch == 1 ? 192 : 384; break;
        case AV_CODEC_ID_AC3: kb = std::min<i64>(std::max<i64>(src, ch > 2 ? 448 : 192), 640); break;
        case AV_CODEC_ID_EAC3: kb = std::max<i64>(src, ch > 2 ? 448 : 192); break;
        default: kb = 0;
    }
    return kb * 1000;
}

int Job::openAudioEncoder(Track& t) {
    const AVCodec* c = encoderFor(t.plan.codec);
    if (!c) return fail(AVERROR_ENCODER_NOT_FOUND, L"No audio encoder is available.");
    AVCodecContext* e = t.enc = avcodec_alloc_context3(c);
    AVCodecContext* d = t.dec;
    bool same = d->codec_id == t.plan.codec;

    e->sample_rate = d->sample_rate;
    auto rates = supported<int>(c, AV_CODEC_CONFIG_SAMPLE_RATE);
    if (!rates.empty()) {
        int best = 0, top = 0;
        for (int r : rates) {
            top = std::max(top, r);
            if (r >= d->sample_rate && (!best || r < best)) best = r;
        }
        e->sample_rate = best ? best : top;
    }

    int ch = d->ch_layout.nb_channels;
    if (t.plan.codec == AV_CODEC_ID_MP3 || t.plan.codec == AV_CODEC_ID_WMAV2 || t.plan.codec == AV_CODEC_ID_MP2) ch = std::min(ch, 2);
    if (ch == d->ch_layout.nb_channels && d->ch_layout.order == AV_CHANNEL_ORDER_NATIVE) av_channel_layout_copy(&e->ch_layout, &d->ch_layout);
    else av_channel_layout_default(&e->ch_layout, ch);
    auto layouts = supported<AVChannelLayout>(c, AV_CODEC_CONFIG_CHANNEL_LAYOUT);
    if (!layouts.empty()) {
        const AVChannelLayout* pick = nullptr;
        for (auto& l : layouts)
            if (!av_channel_layout_compare(&l, &e->ch_layout)) pick = &l;
        for (auto& l : layouts)
            if (!pick && l.nb_channels == ch) pick = &l;
        if (!pick) {
            av_channel_layout_uninit(&e->ch_layout);
            av_channel_layout_default(&e->ch_layout, std::min(ch, 2));
        } else {
            av_channel_layout_copy(&e->ch_layout, pick);
        }
    }

    // Sample format: same depth as the source where possible.
    auto fmts = supported<AVSampleFormat>(c, AV_CODEC_CONFIG_SAMPLE_FORMAT);
    int bits = d->bits_per_raw_sample ? d->bits_per_raw_sample : av_get_exact_bits_per_sample(d->codec_id);
    bool lossySource = !isLosslessAudio(d->codec_id);
    AVSampleFormat want = d->sample_fmt;
    if (!isPcm(t.plan.codec) && isLosslessAudio(t.plan.codec)) want = bits > 16 && !lossySource ? AV_SAMPLE_FMT_S32 : AV_SAMPLE_FMT_S16;
    e->sample_fmt = fmts.empty() ? want : fmts[0];
    for (auto f : fmts)
        if (av_get_packed_sample_fmt(f) == av_get_packed_sample_fmt(want)) e->sample_fmt = f;
    if (isLosslessAudio(t.plan.codec) && av_get_bytes_per_sample(e->sample_fmt) == 4 && bits > 16 && bits <= 24) e->bits_per_raw_sample = bits;

    e->bit_rate = pickBitrate(t.plan.codec, e->ch_layout.nb_channels, e->sample_rate, t.in->codecpar->bit_rate, same);
    if (t.plan.codec == AV_CODEC_ID_VORBIS) {
        e->flags |= AV_CODEC_FLAG_QSCALE;
        e->global_quality = 7 * FF_QP2LAMBDA;
    }
    e->time_base = {1, e->sample_rate};
    if (out->oformat->flags & AVFMT_GLOBALHEADER) e->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    int r = avcodec_open2(e, c, nullptr);
    if (r < 0) return fail(r, L"The audio encoder could not be started.");
    t.fifo = av_audio_fifo_alloc(e->sample_fmt, e->ch_layout.nb_channels, 8192);
    if (!t.fifo) return AVERROR(ENOMEM);
    t.first = t.cursor = toSamples(zero, d->sample_rate);
    t.last = toSamples(end, d->sample_rate);
    return 0;
}

int Job::openVideoEncoder(Track& t, const AVFrame* f) {
    const AVCodec* c = encoderFor(t.plan.codec);
    if (!c) return fail(AVERROR_ENCODER_NOT_FOUND, L"No video encoder is available.");
    AVCodecContext* e = t.enc = avcodec_alloc_context3(c);
    e->width = f->width;
    e->height = f->height;
    e->sample_aspect_ratio = av_guess_sample_aspect_ratio(in, t.in, (AVFrame*)f);
    auto fmts = supported<AVPixelFormat>(c, AV_CODEC_CONFIG_PIX_FORMAT);
    AVPixelFormat src = (AVPixelFormat)f->format;
    e->pix_fmt = src;
    if (!fmts.empty() && std::find(fmts.begin(), fmts.end(), src) == fmts.end()) {
        fmts.push_back(AV_PIX_FMT_NONE);
        e->pix_fmt = avcodec_find_best_pix_fmt_of_list(fmts.data(), src, 0, nullptr);
    }
    auto desc = av_pix_fmt_desc_get(e->pix_fmt);
    if (desc && !(desc->flags & AV_PIX_FMT_FLAG_RGB)) {  // chroma-subsampled encoders need even sizes
        e->width &= ~((1 << desc->log2_chroma_w) - 1);
        e->height &= ~((1 << desc->log2_chroma_h) - 1);
    }
    e->color_range = f->color_range;
    e->color_primaries = f->color_primaries;
    e->color_trc = f->color_trc;
    e->colorspace = f->colorspace;
    e->chroma_sample_location = f->chroma_location;
    if (e->colorspace == AVCOL_SPC_RGB) e->colorspace = AVCOL_SPC_UNSPECIFIED;

    AVRational fr = av_guess_frame_rate(in, t.in, nullptr);
    if (fr.num <= 0 || fr.den <= 0) fr = {25, 1};
    e->framerate = fr;
    // Keeping the source's clock preserves variable frame rates exactly. Only
    // containers built around a fixed rate get one.
    t.cfr = plan.muxer == "avi" || t.plan.codec == AV_CODEC_ID_MPEG2VIDEO;
    t.encTb = e->time_base = t.cfr ? av_inv_q(fr) : t.in->time_base;
    if (!t.cfr && (t.plan.codec == AV_CODEC_ID_MPEG4 || t.plan.codec == AV_CODEC_ID_WMV2) && e->time_base.den > 65535)
        t.encTb = e->time_base = {1, 1000};

    // Every encoder thread and look-ahead slot holds whole frames. Above 1080p that
    // would reach several gigabytes, so trade a little speed for bounded memory.
    int cpus = std::max(1, (int)std::thread::hardware_concurrency());
    bool large = (i64)e->width * e->height > 2200000;
    AVDictionary* o = nullptr;
    switch (t.plan.codec) {
        case AV_CODEC_ID_H264:
            av_dict_set(&o, "preset", "medium", 0);
            av_dict_set(&o, "crf", "17", 0);
            if (large) av_dict_set(&o, "x264-params", "rc-lookahead=20:sync-lookahead=4", 0);
            if (plan.muxer == "avi") e->max_b_frames = 0;
            break;
        case AV_CODEC_ID_HEVC:
            av_dict_set(&o, "preset", "fast", 0);
            av_dict_set(&o, "crf", "18", 0);
            av_dict_set(&o, "x265-params", "log-level=none", 0);
            if (plan.muxer == "mp4" || plan.muxer == "mov") e->codec_tag = MKTAG('h', 'v', 'c', '1');
            break;
        case AV_CODEC_ID_VP9:
            av_dict_set(&o, "crf", "22", 0);
            av_dict_set(&o, "deadline", "good", 0);
            av_dict_set(&o, "cpu-used", "4", 0);
            av_dict_set(&o, "row-mt", "1", 0);
            av_dict_set(&o, "tile-columns", "2", 0);
            break;
        default:
            e->flags |= AV_CODEC_FLAG_QSCALE;
            e->global_quality = 2 * FF_QP2LAMBDA;
            e->gop_size = 60;
            if (t.plan.codec == AV_CODEC_ID_MPEG2VIDEO) e->gop_size = 15, e->strict_std_compliance = FF_COMPLIANCE_UNOFFICIAL;
    }
    if ((f->flags & AV_FRAME_FLAG_INTERLACED) && (t.plan.codec == AV_CODEC_ID_H264 || t.plan.codec == AV_CODEC_ID_MPEG2VIDEO)) {
        e->flags |= AV_CODEC_FLAG_INTERLACED_DCT | AV_CODEC_FLAG_INTERLACED_ME;
        e->field_order = f->flags & AV_FRAME_FLAG_TOP_FIELD_FIRST ? AV_FIELD_TT : AV_FIELD_BB;
    }
    for (auto type : {AV_FRAME_DATA_MASTERING_DISPLAY_METADATA, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL})
        if (auto sd = av_frame_get_side_data(f, type))
            av_frame_side_data_clone(&e->decoded_side_data, &e->nb_decoded_side_data, sd, 0);
    e->thread_count = large && t.plan.codec == AV_CODEC_ID_H264 ? std::min(cpus, 8) : 0;
    if (c->capabilities & AV_CODEC_CAP_ENCODER_REORDERED_OPAQUE) e->flags |= AV_CODEC_FLAG_COPY_OPAQUE;
    e->flags |= AV_CODEC_FLAG_FRAME_DURATION;
    if (out->oformat->flags & AVFMT_GLOBALHEADER) e->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    int r = avcodec_open2(e, c, &o);
    av_dict_free(&o);
    if (r < 0) return fail(r, L"The video encoder could not be started.");
    t.out->avg_frame_rate = fr;
    t.out->sample_aspect_ratio = e->sample_aspect_ratio;
    return 0;
}

// Tags that describe the whole source file and would be wrong for an excerpt.
static void copyTags(AVDictionary** dst, const AVDictionary* src) {
    const AVDictionaryEntry* e = nullptr;
    while ((e = av_dict_iterate(src, e))) {
        static const char* drop[] = {"DURATION", "BPS", "NUMBER_OF_", "_STATISTICS", "TLEN", "CUESHEET", "timecode",
                                     "iTunSMPB", "encoder", "major_brand", "minor_version", "compatible_brands", "WM/EncodingTime",
                                     "METADATA_BLOCK_PICTURE"};
        bool skip = false;
        for (auto d : drop) skip |= !_strnicmp(e->key, d, strlen(d));
        if (!skip) av_dict_set(dst, e->key, e->value, 0);
    }
}

int Job::setup(const std::wstring& tmp) {
    int r = openInput(info.path, &in, abort, AVFMT_FLAG_GENPTS, 1 << 20);
    if (r < 0) return fail(r, L"The source file could not be opened.");
    pkt = av_packet_alloc();
    opkt = av_packet_alloc();
    frame = av_frame_alloc();
    conv = av_frame_alloc();
    if (!pkt || !opkt || !frame || !conv) return AVERROR(ENOMEM);

    plan = planExport(info, set.format, set.precise);
    if (!plan.ok) return fail(AVERROR_STREAM_NOT_FOUND, L"This file has no stream that fits the chosen format.");
    tol = info.hasVideo() ? tolerance(info) : 0;
    base = set.start;
    end = set.end;

    i64 readFrom = base;
    zero = base;
    if (plan.video) {
        CutPoints c = cutPoints(in, info, base, end, abort);
        if (*abort) return AVERROR_EXIT;
        StreamPlan& v = plan.streams[0];
        if (!c.valid) return fail(AVERROR_INVALIDDATA, L"No keyframe was found in the video.");
        // An exact cut that happens to fall on clean boundaries needs no re-encode.
        if (set.precise && v.encode && canStore(plan.muxer.c_str(), info.vcodec) && llabs(c.start - base) <= tol && c.end == end &&
            (v.codec == info.vcodec || set.format == "original")) {
            v.encode = false;
            v.codec = info.vcodec;
        }
        avi = plan.muxer == "avi";
        // Formats with a fixed frame grid can only begin on a frame.
        if (!v.encode) base = c.start;
        else if (avi || v.codec == AV_CODEC_ID_MPEG2VIDEO) base = std::max<i64>(0, c.frame);
        zero = avi && !v.encode ? c.dts : base;
        readFrom = std::min(c.start, base);
        if (base >= end) return fail(AVERROR_INVALIDDATA, L"The selection contains no video.");
    }

    r = avformat_alloc_output_context2(&out, nullptr, plan.muxer.c_str(), utf8(tmp).c_str());
    if (r < 0) return fail(r, L"The output format is not available.");
    copyTags(&out->metadata, in->metadata);
    byInput.assign(in->nb_streams, nullptr);
    for (unsigned i = 0; i < in->nb_streams; i++) in->streams[i]->discard = AVDISCARD_ALL;

    for (auto& sp : plan.streams) {
        auto t = std::make_unique<Track>();
        t->plan = sp;
        t->job = this;
        t->in = in->streams[sp.index];
        t->out = avformat_new_stream(out, nullptr);
        if (!t->out) return AVERROR(ENOMEM);
        copyTags(&t->out->metadata, t->in->metadata);
        t->out->disposition = t->in->disposition;
        t->out->sample_aspect_ratio = t->in->sample_aspect_ratio;
        t->in->discard = AVDISCARD_DEFAULT;
        byInput[sp.index] = t.get();
        if (sp.encode) {
            const AVCodec* dc = avcodec_find_decoder(t->in->codecpar->codec_id);
            if (t->in->codecpar->codec_id == AV_CODEC_ID_AV1) dc = avcodec_find_decoder_by_name("libdav1d");
            if (!dc) return fail(AVERROR_DECODER_NOT_FOUND, L"A stream cannot be decoded.");
            t->dec = avcodec_alloc_context3(dc);
            if ((r = avcodec_parameters_to_context(t->dec, t->in->codecpar)) < 0) return r;
            t->dec->pkt_timebase = t->in->time_base;
            // More decoder threads only hold more frames in memory; encoding is the slow part.
            t->dec->thread_count = sp.type == AVMEDIA_TYPE_VIDEO ? 4 : 1;
            if ((r = avcodec_open2(t->dec, dc, nullptr)) < 0) return fail(r, L"A stream cannot be decoded.");
            if (sp.type == AVMEDIA_TYPE_AUDIO && (r = openAudioEncoder(*t)) < 0) return r;
        } else {
            if ((r = avcodec_parameters_copy(t->out->codecpar, t->in->codecpar)) < 0) return r;
            unsigned tag = 0;
            // Keep the source's codec tag only where the target container knows it.
            if (out->oformat->codec_tag && av_codec_get_id(out->oformat->codec_tag, t->in->codecpar->codec_tag) == t->in->codecpar->codec_id)
                tag = t->in->codecpar->codec_tag;
            t->out->codecpar->codec_tag = tag;
            t->out->time_base = t->in->time_base;
            t->out->avg_frame_rate = t->in->avg_frame_rate;
            t->out->r_frame_rate = t->in->r_frame_rate;
        }
        // Sparse, pictures-only and font streams never hold up completion.
        if (sp.type != AVMEDIA_TYPE_VIDEO && sp.type != AVMEDIA_TYPE_AUDIO) t->done = true;
        tracks.push_back(std::move(t));
    }
    audioCopyOnly = !plan.video && !plan.streams[0].encode;
    gapless = plan.gaplessCopy();

    for (unsigned i = 0; i < in->nb_chapters && plan.video; i++) {
        AVChapter* c = in->chapters[i];
        i64 s = std::max(tsToUs(c->start, c->time_base, info.startUs), base), e = std::min(tsToUs(c->end, c->time_base, info.startUs), end);
        if (e <= s) continue;
        auto arr = (AVChapter**)av_realloc_array(out->chapters, out->nb_chapters + 1, sizeof(AVChapter*));
        auto n = (AVChapter*)av_mallocz(sizeof(AVChapter));
        if (!arr || !n) return AVERROR(ENOMEM);
        out->chapters = arr;
        n->id = c->id;
        n->time_base = US_TB;
        n->start = s - base;
        n->end = e - base;
        av_dict_copy(&n->metadata, c->metadata, 0);
        out->chapters[out->nb_chapters++] = n;
    }

    AVDictionary* io = nullptr;
    av_dict_set_int(&io, "blocksize", 1 << 20, 0);  // large writes: far fewer system calls for big copies
    r = avio_open2(&out->pb, utf8(tmp).c_str(), AVIO_FLAG_WRITE, nullptr, &io);
    av_dict_free(&io);
    if (r < 0)
        return fail(r, L"The output file could not be created.");

    // Start reading a little early: lossy audio needs run-in to decode correctly.
    int ref = plan.streams[0].index;
    seekInput(in, ref, readFrom - SEC / 2, info.startUs);
    bool waitVideo = false;
    for (auto& t : tracks) waitVideo |= t->plan.type == AVMEDIA_TYPE_VIDEO && t->plan.encode;
    return waitVideo || audioCopyOnly ? 0 : writeHeader();
}

static void setSkip(AVPacket* p, uint32_t start, uint32_t end) {
    size_t size = 0;
    uint8_t* d = av_packet_get_side_data(p, AV_PKT_DATA_SKIP_SAMPLES, &size);
    if (!d || size < 10) d = av_packet_new_side_data(p, AV_PKT_DATA_SKIP_SAMPLES, 10);
    if (!d) return;
    memset(d, 0, 10);
    for (int i = 0; i < 4; i++) d[i] = (uint8_t)(start >> (8 * i)), d[4 + i] = (uint8_t)(end >> (8 * i));
}

// Copies audio packets into a file of their own. Decoders need a little run-in, so
// one or more packets before the cut come along; where the container can say so,
// they and the unwanted ends of the outer packets are marked to be skipped.
int Job::copyAudioOnly(Track& t, AVPacket* p) {
    AVRational tb = t.in->time_base;
    int rate = std::max(1, t.in->codecpar->sample_rate);
    auto timeOf = [&](const AVPacket* q) { return packetTime(q, t.in, info.startUs); };
    auto durOf = [&](const AVPacket* q) { return q->duration > 0 ? av_rescale_q(q->duration, tb, US_TB) : 0; };
    i64 us = timeOf(p), dur = durOf(p);
    if (us >= end - 100) {
        t.done = true;
        return 0;
    }
    if (!t.started) {
        AVCodecID id = t.plan.codec;
        bool runIn = gapless || id == AV_CODEC_ID_VORBIS || id == AV_CODEC_ID_WMAV1 || id == AV_CODEC_ID_WMAV2 || id == AV_CODEC_ID_WMAPRO;
        if (us + dur <= base + 20) {
            if (!runIn) return 0;
            // MP3 frames borrow up to 511 bytes from their predecessors, Opus needs
            // 80 ms to converge, the others overlap with one neighbour.
            size_t bytes = 0, keep = 0;
            i64 span = 0;
            AVPacket* c = av_packet_alloc();
            if (!c) return AVERROR(ENOMEM);
            av_packet_move_ref(c, p);
            t.pending.push_back(c);
            for (size_t i = t.pending.size(); i-- > 0; keep++) {
                bool enough = id == AV_CODEC_ID_MP3 ? bytes >= 600 || keep >= 3 : id == AV_CODEC_ID_OPUS ? span >= 80000 : keep >= 1;
                if (enough) break;
                bytes += t.pending[i]->size;
                span += durOf(t.pending[i]);
            }
            while (t.pending.size() > keep) {
                av_packet_free(&t.pending.front());
                t.pending.erase(t.pending.begin());
            }
            return 0;
        }
        t.started = true;
        AVPacket* first = t.pending.empty() ? p : t.pending[0];
        if (gapless) {
            i64 skip = std::max<i64>(0, av_rescale(base - timeOf(first), rate, SEC));
            if (id == AV_CODEC_ID_MP3) setSkip(first, (uint32_t)skip, 0);
            auto par = t.out->codecpar;
            if (id == AV_CODEC_ID_OPUS && par->extradata_size >= 19) {
                skip = std::min<i64>(av_rescale(skip, 48000, rate), 65535);
                AV_WL16(par->extradata + 10, (uint16_t)skip);
                par->initial_padding = (int)skip;
            }
        } else {
            realStart = std::max<i64>(0, us);
            base = timeOf(first);
        }
        int r = writeHeader();
        if (r < 0) return r;
    }
    auto emit = [&](AVPacket* q) {
        i64 off = av_rescale_q(base + info.startUs, US_TB, tb);
        if (q->pts != AV_NOPTS_VALUE) q->pts -= off;
        if (q->dts != AV_NOPTS_VALUE) q->dts -= off;
        return write(t, q, tb);
    };
    int r = 0;
    for (auto& c : t.pending) {
        if (r >= 0) r = emit(c);
        av_packet_free(&c);
    }
    t.pending.clear();
    if (r < 0) return r;
    i64 over = us + dur - end;
    if (over > 0 && (gapless || t.plan.codec == AV_CODEC_ID_VORBIS)) {
        p->duration = std::max<i64>(1, p->duration - av_rescale_q(over, US_TB, tb));
        if (gapless) setSkip(p, 0, (uint32_t)av_rescale(over, rate, SEC));
        maxEnd = end;
    } else {
        maxEnd = us + dur;
    }
    return emit(p);
}

int Job::copyPacket(Track& t, AVPacket* p) {
    i64 us = packetTime(p, t.in, info.startUs);
    i64 dts = packetDts(p, t.in, info.startUs);
    i64 dur = p->duration > 0 ? av_rescale_q(p->duration, t.in->time_base, US_TB) : 0;
    if (us == AV_NOPTS_VALUE) return 0;
    auto shift = [&](AVPacket* q) {
        i64 off = av_rescale_q(zero + info.startUs, US_TB, t.in->time_base);
        if (q->pts != AV_NOPTS_VALUE) q->pts -= off;
        if (q->dts != AV_NOPTS_VALUE) q->dts -= off;
        if (avi && t.plan.type == AVMEDIA_TYPE_VIDEO) {
            if (t.lastDts == AV_NOPTS_VALUE) q->dts = 0;
            q->pts = q->dts;
        }
    };
    auto emit = [&](AVPacket* q) {
        i64 e = packetTime(q, t.in, info.startUs) + (q->duration > 0 ? av_rescale_q(q->duration, t.in->time_base, US_TB) : info.frameUs);
        if (t.plan.type != AVMEDIA_TYPE_SUBTITLE && t.plan.index == plan.streams[0].index) maxEnd = std::max(maxEnd, e);
        shift(q);
        return write(t, q, t.in->time_base);
    };

    if (t.plan.type == AVMEDIA_TYPE_VIDEO) {
        if (!t.started) {
            if (!(p->flags & AV_PKT_FLAG_KEY) || us < base - 50) return 0;
            t.started = true;
        }
        if (us < base - 50) return 0;  // leading pictures that refer to the previous GOP
        if (dts >= end - tol) {
            t.done = true;
            return 0;
        }
        // Frames past the end are kept only if an earlier frame needs them.
        if (us >= end - tol) {
            AVPacket* c = av_packet_alloc();
            if (!c) return AVERROR(ENOMEM);
            av_packet_move_ref(c, p);
            t.pending.push_back(c);
            return 0;
        }
        for (auto& c : t.pending) {
            int r = emit(c);
            av_packet_free(&c);
            if (r < 0) return r;
        }
        t.pending.clear();
        return emit(p);
    }

    if (t.plan.type == AVMEDIA_TYPE_AUDIO) {
        if (audioCopyOnly) return copyAudioOnly(t, p);
        if (us >= end - 100) t.done = true;
        // AVI cannot delay a track, so take whichever packet starts closest.
        return (avi ? us + dur / 2 : us) < zero || t.done ? 0 : emit(p);
    }

    // Subtitles: keep those visible inside the range, clipped to its start.
    if (us >= end || us + dur <= base) return 0;
    if (us < base) {
        i64 cut = av_rescale_q(base - us, US_TB, t.in->time_base);
        if (p->pts != AV_NOPTS_VALUE) p->pts += cut;
        p->dts = p->pts;
        p->duration = std::max<i64>(1, p->duration - cut);
    }
    return emit(p);
}

int Job::encode(Track& t, AVFrame* f) {
    int r = avcodec_send_frame(t.enc, f);
    if (r < 0 && r != AVERROR_EOF) return fail(r, L"Encoding failed.");
    for (;;) {
        r = avcodec_receive_packet(t.enc, opkt);
        if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return 0;
        if (r < 0) return fail(r, L"Encoding failed.");
        if ((r = write(t, opkt, t.enc->time_base)) < 0) return r;
    }
}

int Job::drainFifo(Track& t, bool flush) {
    bool variable = !t.enc->frame_size || (t.enc->codec->capabilities & AV_CODEC_CAP_VARIABLE_FRAME_SIZE);
    int size = variable ? 4096 : t.enc->frame_size;
    while (av_audio_fifo_size(t.fifo) >= size || (flush && av_audio_fifo_size(t.fifo) > 0)) {
        AVFrame* f = av_frame_alloc();
        if (!f) return AVERROR(ENOMEM);
        f->nb_samples = std::min(size, av_audio_fifo_size(t.fifo));
        f->format = t.enc->sample_fmt;
        f->sample_rate = t.enc->sample_rate;
        av_channel_layout_copy(&f->ch_layout, &t.enc->ch_layout);
        int r = av_frame_get_buffer(f, 0);
        if (r >= 0) {
            av_audio_fifo_read(t.fifo, (void**)f->extended_data, f->nb_samples);
            f->pts = t.outPts;
            t.outPts += f->nb_samples;
            r = encode(t, f);
        }
        av_frame_free(&f);
        if (r < 0) return r;
    }
    return 0;
}

int Job::convertAudio(Track& t, const uint8_t** data, int n) {
    int cap = swr_get_out_samples(t.swr, n);
    if (cap <= 0) return 0;
    uint8_t** buf = nullptr;
    int r = av_samples_alloc_array_and_samples(&buf, nullptr, t.enc->ch_layout.nb_channels, cap, t.enc->sample_fmt, 0);
    if (r < 0) return r;
    int got = swr_convert(t.swr, buf, cap, data, n);
    if (got > 0 && av_audio_fifo_write(t.fifo, (void**)buf, got) < got) got = AVERROR(ENOMEM);
    av_freep(&buf[0]);
    av_freep(&buf);
    if (got < 0) return got;
    return drainFifo(t, false);
}

int Job::audioSilence(Track& t, i64 samples) {
    uint8_t** buf = nullptr;
    int chunk = 4096;
    int r = av_samples_alloc_array_and_samples(&buf, nullptr, t.inLayout.nb_channels, chunk, (AVSampleFormat)t.inFormat, 0);
    if (r < 0) return r;
    av_samples_set_silence(buf, 0, chunk, t.inLayout.nb_channels, (AVSampleFormat)t.inFormat);
    while (samples > 0 && r >= 0 && !*abort) {
        int n = (int)std::min<i64>(samples, chunk);
        r = convertAudio(t, (const uint8_t**)buf, n);
        samples -= n;
    }
    av_freep(&buf[0]);
    av_freep(&buf);
    return r;
}

int Job::audioFrame(Track& t, AVFrame* f) {
    int rate = t.dec->sample_rate;
    i64 ts = f->best_effort_timestamp != AV_NOPTS_VALUE ? f->best_effort_timestamp : f->pts;
    i64 pos = t.clock.place(ts == AV_NOPTS_VALUE ? AV_NOPTS_VALUE : tsToUs(ts, t.in->time_base, info.startUs), f->nb_samples, rate);
    i64 s = std::max(pos, t.cursor), e = std::min(pos + f->nb_samples, t.last);
    if (pos >= t.last) t.done = true;
    if (s >= e) return 0;

    if (!t.swr || f->format != t.inFormat || f->sample_rate != t.inRate || av_channel_layout_compare(&f->ch_layout, &t.inLayout)) {
        swr_free(&t.swr);
        t.inFormat = f->format;
        t.inRate = f->sample_rate;
        av_channel_layout_copy(&t.inLayout, &f->ch_layout);
        AVChannelLayout il = {};
        if (f->ch_layout.order == AV_CHANNEL_ORDER_NATIVE) av_channel_layout_copy(&il, &f->ch_layout);
        else av_channel_layout_default(&il, f->ch_layout.nb_channels);
        int r = swr_alloc_set_opts2(&t.swr, &t.enc->ch_layout, t.enc->sample_fmt, t.enc->sample_rate, &il, (AVSampleFormat)f->format, f->sample_rate, 0, nullptr);
        av_channel_layout_uninit(&il);
        if (r < 0) return r;
        // Reducing depth to 16 bits without dither would add audible distortion to quiet passages.
        if (av_get_bytes_per_sample(t.enc->sample_fmt) == 2 && av_get_bytes_per_sample((AVSampleFormat)f->format) > 2)
            av_opt_set_int(t.swr, "dither_method", SWR_DITHER_TRIANGULAR, 0);
        if ((r = swr_init(t.swr)) < 0) return fail(r, L"The audio could not be converted.");
    }
    if (s > t.cursor) {  // a gap in the source, or audio that starts late: keep everything in sync
        int r = audioSilence(t, s - t.cursor);
        if (r < 0) return r;
    }
    int off = (int)(s - pos), n = (int)(e - s);
    int ch = f->ch_layout.nb_channels, bps = av_get_bytes_per_sample((AVSampleFormat)f->format);
    bool planar = av_sample_fmt_is_planar((AVSampleFormat)f->format);
    std::vector<const uint8_t*> d(planar ? ch : 1);
    for (size_t i = 0; i < d.size(); i++) d[i] = f->extended_data[i] + (size_t)off * bps * (planar ? 1 : ch);
    int r = convertAudio(t, d.data(), n);
    t.cursor = e;
    if (&t == tracks[0].get()) maxEnd = std::max(maxEnd, toUs(e, rate));
    if (t.cursor >= t.last) t.done = true;
    return r;
}

int Job::encodeVideo(Track& t, AVFrame* f, i64 us) {
    int r;
    if (!t.enc && (r = openVideoEncoder(t, f)) < 0) return r;
    AVCodecContext* e = t.enc;
    AVFrame* o = f;
    if (f->format != e->pix_fmt || f->width != e->width || f->height != e->height) {
        t.sws = sws_getCachedContext(t.sws, f->width, f->height, (AVPixelFormat)f->format, e->width, e->height, e->pix_fmt,
                                     SWS_BICUBIC | SWS_ACCURATE_RND, nullptr, nullptr, nullptr);
        if (!t.sws) return fail(AVERROR(EINVAL), L"The picture format could not be converted.");
        av_frame_unref(conv);
        conv->format = e->pix_fmt;
        conv->width = e->width;
        conv->height = e->height;
        if ((r = av_frame_get_buffer(conv, 0)) < 0) return r;
        av_frame_copy_props(conv, f);
        sws_scale(t.sws, f->data, f->linesize, 0, f->height, conv->data, conv->linesize);
        o = conv;
    }
    i64 pts = av_rescale_q_rnd(us, US_TB, t.encTb, AV_ROUND_NEAR_INF);
    if (t.lastPts != AV_NOPTS_VALUE && pts <= t.lastPts) {
        if (!t.cfr) return 0;  // two frames on one tick: the container cannot hold both
        pts = t.lastPts + 1;
    }
    t.lastPts = pts;
    o->pts = pts;
    i64 dur = f->duration > 0 ? av_rescale_q(f->duration, t.in->time_base, US_TB) : info.frameUs;
    dur = std::min(dur, end - base - us);
    o->duration = std::max<i64>(1, av_rescale_q(dur, US_TB, t.encTb));
    maxEnd = std::max(maxEnd, base + us + dur);
    o->pict_type = AV_PICTURE_TYPE_NONE;  // let the encoder choose, not the source
    return encode(t, o);
}

int Job::videoFrame(Track& t, AVFrame* f) {
    i64 ts = f->best_effort_timestamp != AV_NOPTS_VALUE ? f->best_effort_timestamp : f->pts;
    if (ts == AV_NOPTS_VALUE) return 0;
    i64 us = tsToUs(ts, t.in->time_base, info.startUs);
    if (us >= end - tol) t.done = true;
    if (us <= base + tol && !t.started) {
        // Remember the picture on screen at the start point; it opens the clip.
        if (!t.held && !(t.held = av_frame_alloc())) return AVERROR(ENOMEM);
        av_frame_unref(t.held);
        av_frame_move_ref(t.held, f);
        return 0;
    }
    int r = 0;
    if (!t.started) {
        t.started = true;
        if (t.held && t.held->buf[0]) {
            t.held->duration = av_rescale_q(us - base, US_TB, t.in->time_base);
            r = encodeVideo(t, t.held, 0);
            av_frame_free(&t.held);
        }
    }
    if (r >= 0 && !t.done) r = encodeVideo(t, f, us - base);
    if (r >= 0 && !headerWritten && t.enc) r = writeHeader();
    return r;
}

int Job::decodePacket(Track& t, AVPacket* p) {
    int r = avcodec_send_packet(t.dec, p);
    (void)r;  // damaged packets are skipped, as in playback
    for (;;) {
        r = avcodec_receive_frame(t.dec, frame);
        if (r < 0) return r == AVERROR(ENOMEM) ? r : 0;
        r = t.plan.type == AVMEDIA_TYPE_VIDEO ? videoFrame(t, frame) : audioFrame(t, frame);
        av_frame_unref(frame);
        if (r < 0) return r;
        if (t.done || *abort) return 0;
    }
}

int Job::finish(Track& t) {
    if (!t.plan.encode) return 0;
    int r;
    if (!t.done && (r = decodePacket(t, nullptr)) < 0) return r;
    if (t.plan.type == AVMEDIA_TYPE_VIDEO) {
        if (!t.started && t.held && t.held->buf[0]) {  // the clip is a single picture
            t.held->duration = av_rescale_q(end - base, US_TB, t.in->time_base);
            if ((r = encodeVideo(t, t.held, 0)) < 0) return r;
        }
        if (!t.enc) return fail(AVERROR_INVALIDDATA, L"No picture could be decoded in the selection.");
        if (!headerWritten && (r = writeHeader()) < 0) return r;
    } else {
        if (t.swr && (r = convertAudio(t, nullptr, 0)) < 0) return r;
        // The WMA encoder keeps its last block unless something follows it.
        if (t.plan.codec == AV_CODEC_ID_WMAV2 && t.swr && (r = audioSilence(t, t.dec->sample_rate / 20)) < 0) return r;
        if ((r = drainFifo(t, true)) < 0) return r;
    }
    return encode(t, nullptr);
}

}  // namespace

bool sameFile(const std::wstring& a, const std::wstring& b) {
    auto open = [](const std::wstring& p) {
        return CreateFileW(sysPath(p).c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    };
    HANDLE x = open(a), y = open(b);
    BY_HANDLE_FILE_INFORMATION i, j;
    bool same = x != INVALID_HANDLE_VALUE && y != INVALID_HANDLE_VALUE && GetFileInformationByHandle(x, &i) &&
                GetFileInformationByHandle(y, &j) && i.dwVolumeSerialNumber == j.dwVolumeSerialNumber &&
                i.nFileIndexHigh == j.nFileIndexHigh && i.nFileIndexLow == j.nFileIndexLow;
    if (x != INVALID_HANDLE_VALUE) CloseHandle(x);
    if (y != INVALID_HANDLE_VALUE) CloseHandle(y);
    return same;
}

ExportResult runExport(const MediaInfo& info, const ExportSettings& s, Abort* abort, std::atomic<int>* progress, std::wstring* tempOut) {
    ExportResult res;
    std::wstring tmp;
    for (int i = 0;; i++) {  // never reuse a file that already exists
        tmp = s.output + L".part" + (i ? std::to_wstring(i) : L"");
        if (GetFileAttributesW(sysPath(tmp).c_str()) == INVALID_FILE_ATTRIBUTES) break;
    }
    int r;
    bool created = false;
    {
        Job j(info, s, abort);
        r = j.setup(tmp);
        created = j.out && j.out->pb;
        i64 span = std::max<i64>(1, j.end - j.base);
        while (r >= 0) {
            if (*abort) { r = AVERROR_EXIT; break; }
            bool all = true;
            for (auto& t : j.tracks) all &= t->done;
            if (all) break;
            r = av_read_frame(j.in, j.pkt);
            if (r == AVERROR(EAGAIN)) { r = 0; continue; }
            if (r < 0) {  // end of file, or an unreadable tail: keep what there is
                r = *abort ? AVERROR_EXIT : 0;
                break;
            }
            Track* t = j.pkt->stream_index < (int)j.byInput.size() ? j.byInput[j.pkt->stream_index] : nullptr;
            if (t && t->plan.type != AVMEDIA_TYPE_ATTACHMENT && t->plan.type != AVMEDIA_TYPE_DATA) {
                i64 at = packetDts(j.pkt, t->in, info.startUs);
                if (at != AV_NOPTS_VALUE) {
                    progress->store((int)std::clamp<i64>((at - j.base) * 1000 / span, 0, 999));
                    // A track that ended early must not keep us reading to the end of the file.
                    if (at > j.end + 10 * SEC) { av_packet_unref(j.pkt); break; }
                }
                if (!t->done || t->plan.type == AVMEDIA_TYPE_SUBTITLE)
                    r = t->plan.encode ? j.decodePacket(*t, j.pkt) : j.copyPacket(*t, j.pkt);
            }
            av_packet_unref(j.pkt);
        }
        if (r >= 0 && !*abort)
            for (auto& t : j.tracks)
                if ((r = j.finish(*t)) < 0) break;
        if (r >= 0 && *abort) r = AVERROR_EXIT;
        if (r >= 0 && (j.maxEnd <= j.base || !j.written)) {
            r = AVERROR_INVALIDDATA;
            j.error = L"The selection contains no media data.";
        }
        if (r >= 0) {
            r = av_write_trailer(j.out);
            if (r >= 0 && j.out->pb) {
                avio_flush(j.out->pb);
                r = j.out->pb->error;
            }
            int c = avio_closep(&j.out->pb);
            if (r >= 0) r = c;
            if (r < 0) j.fail(r, L"Finishing the output file failed.");
        }
        res.start = j.realStart != AV_NOPTS_VALUE ? j.realStart : j.base;
        res.gapless = j.gapless;
        res.end = j.maxEnd;
        res.droppedSubs = j.plan.droppedSubs;
        for (auto& t : j.tracks) {
            if (t->plan.type == AVMEDIA_TYPE_VIDEO) res.videoCopied = !t->plan.encode;
            if (t->plan.type == AVMEDIA_TYPE_AUDIO) res.audioCopied = !t->plan.encode;
        }
        res.error = j.error;
        if (r < 0 && res.error.empty()) res.error = avErr(r);
    }
    if (r >= 0) {
        if (sameFile(info.path, s.output)) {
            if (tempOut) *tempOut = tmp;
        } else if (!MoveFileExW(sysPath(tmp).c_str(), sysPath(s.output).c_str(), MOVEFILE_REPLACE_EXISTING)) {
            r = -1;
            res.error = L"The finished file could not be given its final name. Is the existing file open in another program?";
        }
    }
    if (r < 0) {
        if (created) DeleteFileW(sysPath(tmp).c_str());
        res.cancelled = *abort;
        if (res.cancelled) res.error.clear();
        return res;
    }
    progress->store(1000);
    res.ok = true;
    return res;
}
