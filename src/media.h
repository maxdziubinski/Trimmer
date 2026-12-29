// FFmpeg access layer: library loading, probing, seeking, single-stream decoding.
#pragma once
#include "common.h"

// Loads the FFmpeg DLLs from the "lib" folder beside the executable. They are
// delay-loaded, so starting the program costs nothing until a file is opened.
bool loadMediaLibs();

struct StreamInfo {
    int index = -1;
    AVMediaType type = AVMEDIA_TYPE_UNKNOWN;
    AVCodecID codec = AV_CODEC_ID_NONE;
    bool cover = false;  // attached picture, not a real video track
};

struct MediaInfo {
    std::wstring path;
    std::string demuxer;
    i64 startUs = 0, durationUs = 0, fileSize = 0;
    std::vector<StreamInfo> streams;
    int video = -1, audio = -1;  // default stream indices

    AVCodecID vcodec = AV_CODEC_ID_NONE, acodec = AV_CODEC_ID_NONE;
    int width = 0, height = 0;  // as displayed: rotation and pixel aspect applied
    int rotation = 0;           // clockwise degrees: 0, 90, 180, 270
    double fps = 0;
    i64 frameUs = 0;
    int vbits = 8;
    bool hdr = false;
    int rate = 0, channels = 0, abits = 0;
    i64 abitrate = 0, bitrate = 0;

    bool hasVideo() const { return video >= 0; }
    bool hasAudio() const { return audio >= 0; }
};

typedef std::atomic<bool> Abort;

// Opens a container and reads stream headers. Returns 0 or an AVERROR code.
int openInput(const std::wstring& path, AVFormatContext** out, Abort* abort, int extraFlags = 0, int blockSize = 0);
int probeMedia(const std::wstring& path, MediaInfo& info, std::wstring& err, Abort* abort);
// Seeks so that reading resumes at or before `us`. Never fails outright: files
// without working seek support are rewound to the beginning instead.
void seekInput(AVFormatContext* fmt, int stream, i64 us, i64 startUs);

inline i64 tsToUs(i64 ts, AVRational tb, i64 startUs) { return av_rescale_q(ts, tb, US_TB) - startUs; }

// Decodes one stream of a file, ignoring all others.
class StreamDecoder {
public:
    AVFormatContext* fmt = nullptr;
    AVCodecContext* dec = nullptr;
    AVStream* st = nullptr;
    i64 startUs = 0;

    ~StreamDecoder() { close(); }
    int open(const MediaInfo& info, int stream, Abort* abort, int threads = 1, AVBufferRef* hwDevice = nullptr);
    void close();
    // Next frame: 1 = frame, 0 = end of stream, <0 = error/aborted.
    int next(AVFrame* f);
    // Positions at or before `us - preroll` and returns the first decoded frame.
    int seek(i64 us, i64 preroll, AVFrame* f);
    i64 pts(const AVFrame* f) const;
    bool hwFailed() const { return hwFailed_; }

private:
    static AVPixelFormat getFormat(AVCodecContext* c, const AVPixelFormat* list);
    AVPacket* pkt_ = nullptr;
    Abort* abort_ = nullptr;
    int index_ = -1;
    bool draining_ = false, hwOffered_ = false, hwFailed_ = false;
};

// Turns container timestamps (often rounded to 1 ms) into continuous sample positions.
struct SampleClock {
    i64 expected = AV_NOPTS_VALUE;
    void reset() { expected = AV_NOPTS_VALUE; }
    i64 place(i64 ptsUs, int samples, int rate);
};

// Sequential audio reader with sample-accurate seeking.
class AudioReader {
public:
    int rate = 0, channels = 0;
    ~AudioReader() { av_frame_free(&held_); }
    int open(const MediaInfo& info, int stream, Abort* abort);
    // The next read() returns a frame starting at or before `sample`.
    void seek(i64 sample);
    // Returns 1/0/<0 like StreamDecoder::next; *pos is the frame's first sample.
    int read(AVFrame* f, i64* pos);

private:
    StreamDecoder d_;
    SampleClock clock_;
    AVFrame* held_ = nullptr;
    int heldResult_ = -2;  // -2 = nothing held
};
