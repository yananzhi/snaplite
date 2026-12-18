#pragma once

#include <webp/demux.h>
#include <webp/encode.h>
#include <webp/mux.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace snap::record {

struct Dimensions { int width, height; };
Dimensions fit(int width, int height, int maxSide);
uint64_t commitLimit(uint64_t baseline, Dimensions size);

// Monotonic capture ticks, in milliseconds. The first frame is always t=0.
class Timeline {
    int64_t first_ = -1, pause_ = -1, skipped_ = 0;
    int duration_;
public:
    explicit Timeline(int durationMs = 30000) : duration_(durationMs) {}
    void start(int64_t now) { if (first_ < 0) first_ = now; }
    void pause(int64_t now) { if (first_ >= 0 && pause_ < 0) pause_ = now; }
    void resume(int64_t now) {
        if (pause_ >= 0) { skipped_ += now - pause_; pause_ = -1; }
    }
    int at(int64_t now) const;
};

struct Frame {
    int ms;
    std::vector<uint32_t> pixels;
};

// Own a libwebp allocation, including during playback.
struct Animation {
    WebPData data{};
    ~Animation() { WebPDataClear(&data); }
    Animation() = default;
    Animation(const Animation&) = delete;
    Animation& operator=(const Animation&) = delete;
};

class Encoder {
    std::unique_ptr<WebPAnimEncoder, decltype(&WebPAnimEncoderDelete)> encoder_;
    WebPConfig config_{};
    Dimensions size_;
    int last_ = -1;
public:
    Encoder(Dimensions size, bool lossless, int quality = 80);
    void add(const Frame& frame);
    void finish(Animation& output, int endMs);
};

class Player {
    std::unique_ptr<WebPAnimDecoder, decltype(&WebPAnimDecoderDelete)> decoder_;
    int until_ = 0;
    int previous_ = -1;
    uint8_t* pixels_ = nullptr;
public:
    WebPAnimInfo info{};
    int duration = 0;
    explicit Player(const Animation& animation);
    const uint8_t* pixels(int ms);
    int frameEndMs() const { return until_; }
};

class Recorder {
    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<Frame> queue_;
    int last_ = -1, end_ = -1;
    bool cancelled_ = false;
    std::thread worker_;
    void run(Dimensions size, bool lossless, int quality);
public:
    explicit Recorder(Dimensions size, bool lossless = true, int quality = 80);
    ~Recorder();
    // Only read output and failed after observing done.
    Animation output;
    std::atomic<bool> done{false};
    bool failed = false;
    unsigned dropped = 0;
    void submit(Frame frame);
    void stop(int endMs);
    void cancel();
};

} // namespace snap::record
