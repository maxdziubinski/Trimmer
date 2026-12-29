// Trimming and export. Every output stream is either copied packet by packet or
// decoded, cut to the exact sample/frame and re-encoded; one demuxer feeds both.
#pragma once
#include "media.h"

struct OutFormat {
    const char* id;
    const wchar_t* label;
    const char* muxer;
    const wchar_t* ext;
    bool video;
    AVCodecID vcodec, acodec;
};
// Conversion targets. Besides these, "original" keeps the source format and
// "audio" extracts the source's audio track without converting it.
extern const OutFormat kFormats[];
extern const int kFormatCount;

struct ExportSettings {
    std::wstring output;
    std::string format = "original";
    i64 start = 0, end = 0;
    bool precise = false;
};

struct StreamPlan {
    int index = -1;
    AVMediaType type = AVMEDIA_TYPE_UNKNOWN;
    bool encode = false;
    bool lossless = false;  // re-encoded, but bit-identical (PCM, FLAC, ALAC)
    AVCodecID codec = AV_CODEC_ID_NONE;
};

// What an export will do, decided before it starts so the interface can say so.
struct ExportPlan {
    std::string muxer;
    std::wstring ext;
    std::vector<StreamPlan> streams;
    bool video = false;
    bool ok = false;
    int droppedSubs = 0, droppedOther = 0;

    const StreamPlan* find(AVMediaType t) const {
        for (auto& s : streams)
            if (s.type == t) return &s;
        return nullptr;
    }
    // An audio-only packet copy whose container can record how many samples to skip
    // at each end, making the cut exact in players with gapless support.
    bool gaplessCopy() const {
        auto a = find(AVMEDIA_TYPE_AUDIO);
        if (video || !a || a->encode) return false;
        return (a->codec == AV_CODEC_ID_MP3 && muxer == "mp3") || (a->codec == AV_CODEC_ID_AAC && muxer == "ipod") ||
               (a->codec == AV_CODEC_ID_OPUS && (muxer == "opus" || muxer == "ogg"));
    }
    bool copiesVideo() const { auto v = find(AVMEDIA_TYPE_VIDEO); return video && v && !v->encode; }
};
ExportPlan planExport(const MediaInfo& info, const std::string& format, bool precise);

// Where a stream copy of the video would really begin and end.
struct CutPoints {
    bool valid = false;
    i64 start = 0, end = 0;
    i64 frame = 0;  // the frame visible at the requested start
    i64 dts = 0;    // decode time of the first copied packet, closed up against the next one
};
CutPoints findCutPoints(const MediaInfo& info, i64 start, i64 end, Abort* abort);

struct ExportResult {
    bool ok = false, cancelled = false;
    std::wstring error;
    i64 start = 0, end = 0;  // boundaries actually written, on the source timeline
    bool videoCopied = false, audioCopied = false;
    bool gapless = false;  // exact through skip markers, see ExportPlan::gaplessCopy
    int droppedSubs = 0;
};
// Blocking; run on a worker thread. `progress` goes from 0 to 1000. Writes to a
// temporary file that only takes the final name once complete, unless the target
// is the source itself: then `tempOut` receives the finished temporary file.
ExportResult runExport(const MediaInfo& info, const ExportSettings& s, Abort* abort, std::atomic<int>* progress,
                       std::wstring* tempOut);
bool sameFile(const std::wstring& a, const std::wstring& b);
