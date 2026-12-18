#include "Recorder.h"
#include <algorithm>
#include <stdexcept>

namespace snap::record {
namespace {
void require(bool ok) {
    if (!ok) throw std::runtime_error("Invalid WebP frame or encoder failure");
}

struct Picture : WebPPicture {
    Picture() { require(WebPPictureInit(this)); }
    ~Picture() { WebPPictureFree(this); }
};
}

Dimensions fit(int width, int height, int maxSide) {
    require(width > 0 && height > 0 && maxSide > 0);
    const int side = std::max(width, height);
    if (side <= maxSide) return {width, height};
    auto scale = [=](int x) {
        return std::max(1, int((int64_t(x) * maxSide + side / 2) / side));
    };
    return {scale(width), scale(height)};
}

uint64_t commitLimit(uint64_t baseline, Dimensions size) {
    // Assemble allocates its output while the mux still owns all compressed
    // frames. Count growth since launch twice and reserve space for draining
    // three queued frames plus one in flight. Keep the original hard cutoff.
    constexpr uint64_t MiB = 1024 * 1024;
    const uint64_t frameBytes = uint64_t(size.width) * size.height * 4;
    const uint64_t reserve = std::clamp(8 * frameBytes, 32 * MiB, 64 * MiB);
    return std::min(320 * MiB, (384 * MiB + baseline - reserve) / 2);
}

int Timeline::at(int64_t now) const {
    if (first_ < 0) return 0;
    return int(std::clamp<int64_t>((pause_ < 0 ? now : pause_) - first_ - skipped_, 0, duration_));
}

Encoder::Encoder(Dimensions size, bool lossless, int quality)
    : encoder_(nullptr, WebPAnimEncoderDelete), size_(size) {
    WebPAnimEncoderOptions options;
    require(WebPAnimEncoderOptionsInit(&options));
    options.anim_params.loop_count = 0;
    encoder_.reset(WebPAnimEncoderNew(size.width, size.height, &options));
    require(encoder_ != nullptr && WebPConfigInit(&config_));
    config_.lossless = lossless;
    config_.quality = float(std::clamp(quality, 1, 100));
    config_.method = lossless ? 0 : 3;
    require(WebPValidateConfig(&config_));
}

void Encoder::add(const Frame& f) {
    if (f.ms <= last_) return;
    require(encoder_ && f.pixels.size() == size_t(size_.width) * size_.height);
    Picture p;
    p.width = size_.width;
    p.height = size_.height;
    p.use_argb = 1;
    require(WebPPictureImportBGRA(&p, reinterpret_cast<const uint8_t*>(f.pixels.data()), p.width * 4));
    require(WebPAnimEncoderAdd(encoder_.get(), &p, f.ms, &config_));
    last_ = f.ms;
}

void Encoder::finish(Animation& output, int endMs) {
    require(encoder_ && last_ >= 0 && !output.data.bytes);
    require(WebPAnimEncoderAdd(encoder_.get(), nullptr, std::max(last_ + 1, endMs), nullptr));
    require(WebPAnimEncoderAssemble(encoder_.get(), &output.data));
    encoder_.reset();
}

Player::Player(const Animation& animation) : decoder_(nullptr, WebPAnimDecoderDelete) {
    WebPAnimDecoderOptions options;
    require(WebPAnimDecoderOptionsInit(&options));
    options.color_mode = MODE_BGRA;
    decoder_.reset(WebPAnimDecoderNew(&animation.data, &options));
    require(decoder_ && WebPAnimDecoderGetInfo(decoder_.get(), &info));
    require(info.frame_count && info.canvas_width && info.canvas_height);
    // libwebp emits a regular still image (loop count 1) when the viewport never changed.
    require(info.frame_count == 1 || info.loop_count == 0);
    // Walk the container for duration without decoding or caching all frames.
    WebPIterator it;
    auto* demux = WebPAnimDecoderGetDemuxer(decoder_.get());
    require(WebPDemuxGetFrame(demux, 1, &it));
    do { duration += it.duration; } while (WebPDemuxNextFrame(&it));
    WebPDemuxReleaseIterator(&it);
    require(duration > 0 || info.frame_count == 1);
    pixels(0);
}

const uint8_t* Player::pixels(int ms) {
    if (info.frame_count == 1 && pixels_) return pixels_;
    if (duration) ms %= duration;
    if (ms < previous_) {
        WebPAnimDecoderReset(decoder_.get());
        until_ = 0;
    }
    previous_ = ms;
    while (ms >= until_) {
        require(WebPAnimDecoderGetNext(decoder_.get(), &pixels_, &until_));
        if (info.frame_count == 1) break;
    }
    return pixels_;
}

Recorder::Recorder(Dimensions size, bool lossless, int quality) {
    worker_ = std::thread(&Recorder::run, this, size, lossless, quality);
}

Recorder::~Recorder() {
    cancel();
    worker_.join();
}

void Recorder::submit(Frame frame) {
    std::lock_guard lock(mutex_);
    if (frame.ms <= last_ || end_ >= 0 || cancelled_ || done) return;
    last_ = frame.ms;
    if (queue_.size() == 3) {
        // Preserve an unconsumed first frame. Other timestamps stay untouched.
        queue_.erase(queue_.begin() + (queue_.front().ms == 0 ? 1 : 0));
        ++dropped;
    }
    queue_.push_back(std::move(frame));
    ready_.notify_one();
}

void Recorder::stop(int endMs) {
    std::lock_guard lock(mutex_);
    if (end_ < 0) end_ = std::max(1, endMs);
    ready_.notify_one();
}

void Recorder::cancel() {
    std::lock_guard lock(mutex_);
    cancelled_ = true;
    queue_.clear();
    ready_.notify_one();
}

void Recorder::run(Dimensions size, bool lossless, int quality) {
    try {
        Encoder encoder(size, lossless, quality);
        for (;;) {
            std::unique_lock lock(mutex_);
            ready_.wait(lock, [&] { return !queue_.empty() || cancelled_ || end_ >= 0; });
            if (cancelled_) break;
            if (queue_.empty()) {
                const auto endMs = end_;
                lock.unlock();
                encoder.finish(output, endMs);
                break;
            }
            Frame frame = std::move(queue_.front());
            queue_.pop_front();
            lock.unlock();
            encoder.add(frame);
        }
    } catch (...) {
        failed = true;
    }
    done = true;
}
} // namespace snap::record
