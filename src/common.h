// Shared includes and small helpers.
#pragma once
#ifndef UNICODE
#define UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#pragma warning(push)
#pragma warning(disable : 4244 4819)
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/hwcontext.h>
#include <libavutil/mastering_display_metadata.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}
#pragma warning(pop)

typedef int64_t i64;

// All media positions are microseconds from the start of the file's timeline.
constexpr i64 SEC = 1000000;
constexpr AVRational US_TB = {1, 1000000};

std::string utf8(const std::wstring& s);
std::wstring wide(const char* s);
std::wstring avErr(int code);
// Win32 file calls need a prefix for paths beyond 260 characters.
std::wstring sysPath(const std::wstring& p);

inline i64 toSamples(i64 us, int rate) { return av_rescale(us, rate, SEC); }
inline i64 toUs(i64 samples, int rate) { return av_rescale(samples, SEC, rate); }
inline i64 nowUs() {
    static const i64 f = [] { LARGE_INTEGER q; QueryPerformanceFrequency(&q); return q.QuadPart; }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (i64)((double)t.QuadPart * 1e6 / (double)f);
}
