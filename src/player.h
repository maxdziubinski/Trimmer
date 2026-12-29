// Playback: one audio thread (WASAPI, or a timer when there is no audio) that
// owns the clock, and one video thread that follows it. Each has its own demuxer
// so neither can stall the other. Both sleep completely while paused.
#pragma once
#include "media.h"

class Player {
public:
    enum Event { Ended = 1, FrameShown = 2, NoVideo = 3 };  // posted as wParam; lParam = generation

    ~Player() { close(); }
    void open(const MediaInfo& info, HWND video, HWND notify, UINT msg);
    void close();
    bool isOpen() const { return open_; }

    // Plays [from, until); when looping, continues from loopStart.
    void play(i64 from, i64 until, bool loop, i64 loopStart);
    void pause();
    void seek(i64 us);  // while paused; shows the video frame at that position
    void step(int frames);
    // Event handlers for the UI; both ignore events from superseded commands.
    bool ended(LPARAM seq);   // playback ran to the end of its range
    bool settle(LPARAM seq);  // snaps the paused position to the frame on screen
    bool playing() const { return playing_; }
    i64 position();
    i64 shownFrame() const { return shownPts_; }
    void setVolume(float v) { volume_ = v; }
    void setRange(i64 until, i64 loopStart);  // follow selection changes while looping
    void redraw(int w, int h, COLORREF back);
    bool usingHardware() const { return hwInUse_; }

private:
    void audioThread();
    void videoThread();
    bool stale(unsigned seq) const { return quit_ || seq_ != seq; }

    MediaInfo info_;
    HWND video_ = nullptr, notify_ = nullptr;
    UINT msg_ = 0;
    bool open_ = false;
    std::thread at_, vt_;
    Abort abort_{false};

    // command, written by the UI thread
    enum Kind { None, Play, Seek, Step };
    struct Command {
        Kind kind = None;
        i64 from = 0, until = 0, loopStart = 0;
        bool loop = false;
        int steps = 0;
        i64 epoch = 0;
    };
    std::mutex m_;
    std::condition_variable vcv_;
    HANDLE acmd_ = nullptr;
    Command cmd_;
    std::atomic<unsigned> seq_{0};
    std::atomic<bool> quit_{false};
    std::atomic<i64> loopUntil_{0}, loopStart_{0};

    // clock, written by the audio thread
    struct Clock { i64 media = 0, at = 0, epoch = -1; bool running = false; };
    Clock clock_;
    std::mutex cm_;
    i64 mediaTime(i64 epoch, i64* current = nullptr);
    void publish(i64 media, i64 epoch, bool running);

    std::atomic<i64> readyEpoch_{-1};  // last epoch whose first picture is on screen
    std::atomic<bool> playing_{false}, hwInUse_{false};
    std::atomic<i64> pausedPos_{0}, shownPts_{-1};
    std::atomic<float> volume_{1.f};
    i64 epoch_ = 0, until_ = 0;  // UI thread only
    bool looping_ = false;

    std::atomic<int> w_{0}, h_{0};
    std::atomic<COLORREF> back_{0};
    std::atomic<bool> redraw_{false};
};
