#include "live/Capture.h"
#include <algorithm>
#include <barrier>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <stdexcept>

using namespace snap::record;
using namespace std::chrono_literals;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)

namespace {
// Compiled only into this test executable. The recorder's queue, timeline,
// ownership and encoding implementation are exactly the production source.
struct Probe {
    bool block = false, fail = false;
    std::atomic<bool> entered{false}, resume{false};
    int added = 0, ended = 0, assembled = 0, freed = 0;
};
Probe* probe = nullptr;

void wait(const std::atomic<bool>& flag) {
    for (int i = 0; i < 5000 && !flag; ++i) std::this_thread::sleep_for(1ms);
    CHECK(flag);
}

struct ScopedProbe : Probe {
    ScopedProbe() { probe = this; }
    ~ScopedProbe() { probe = nullptr; }
};
}

extern "C" int TestEncoderAdd(WebPAnimEncoder* enc, WebPPicture* picture, int ms, const WebPConfig* cfg) {
    if (probe && !picture) ++probe->ended;
    if (probe && picture) {
        ++probe->added;
        if (probe->block && !probe->entered.exchange(true)) {
            for (int i = 0; i < 10000 && !probe->resume; ++i) std::this_thread::sleep_for(1ms);
            if (!probe->resume) return 0;
        }
        if (probe->fail) return 0;
    }
    return WebPAnimEncoderAdd(enc, picture, ms, cfg);
}

extern "C" int TestEncoderAssemble(WebPAnimEncoder* enc, WebPData* data) {
    if (probe) ++probe->assembled;
    return WebPAnimEncoderAssemble(enc, data);
}

extern "C" void TestPictureFree(WebPPicture* picture) {
    if (probe) ++probe->freed;
    WebPPictureFree(picture);
}

namespace {
constexpr Dimensions chart{320, 200};

Frame motion(int id) {
    Frame f{id * 100, std::vector<uint32_t>(chart.width * chart.height)};
    uint32_t state = 773u + id;
    for (auto& p : f.pixels) {
        state = state * 1664525u + 1013904223u;
        p = 0xff000000u | (state >> 8);
    }
    f.pixels[0] = 0xff334400u + id;
    return f;
}

void pressure() {
    ScopedProbe p;
    p.block = true;
    Recorder writer(chart);
    writer.submit(motion(0));
    wait(p.entered);
    // The worker has dequeued exactly the first frame and is blocked. Thus every
    // accepted, undropped frame after it must still be waiting in the queue.
    unsigned peak = 0;
    for (unsigned id = 1; id < 30; ++id) {
        writer.submit(motion(id));
        CHECK(writer.dropped <= id);
        peak = std::max(peak, id - writer.dropped);
    }
    writer.stop(3000);
    p.resume = true;
    wait(writer.done);
    CHECK(!writer.failed && peak <= 3 && writer.dropped > 0);
    CHECK(p.ended == 1 && p.assembled == 1 && p.added == p.freed);
    Player player(writer.output);
    CHECK(player.info.frame_count + writer.dropped == 30 && player.duration == 3000);
    CHECK(player.info.frame_count == peak + 1);
    unsigned decoded = 0;
    int previous = -1;
    for (int i = 0; i < 30; ++i) {
        const auto* pixels = player.pixels(i * 100);
        const int id = pixels[0];
        if (id == previous) continue;
        CHECK(id == i && id > previous);
        const auto expected = motion(id);
        CHECK(!std::memcmp(pixels, expected.pixels.data(), expected.pixels.size() * 4));
        previous = id;
        ++decoded;
    }
    CHECK(previous == 29 && decoded == player.info.frame_count);
    std::printf("R07 peak pending %u, dropped %u, decoded %u, duration %d ms\n",
                peak, writer.dropped, decoded, player.duration);
}

void races() {
    // Stop and deadline compete while an encoding call is held. Exercise
    // cancellation and a failed libwebp call separately and together.
    for (bool fail : {false, true}) for (bool cancel : {false, true}) {
        ScopedProbe p;
        p.block = true;
        p.fail = fail;
        {
            Recorder writer(chart);
            writer.submit(motion(0));
            wait(p.entered);
            writer.submit(motion(1));
            writer.submit(motion(2));
            Timeline clock;
            clock.start(0);
            std::barrier gate(3);
            std::jthread stop([&]{ gate.arrive_and_wait(); writer.stop(29990); });
            std::jthread timeout([&]{ gate.arrive_and_wait(); writer.stop(clock.at(30010)); });
            gate.arrive_and_wait();
            stop.join();
            timeout.join();
            if (cancel) writer.cancel();
            p.resume = true;
            wait(writer.done);
            CHECK(writer.failed == fail);
            if (fail || cancel) {
                CHECK(!writer.output.data.size && !writer.output.data.bytes);
                CHECK(p.ended == 0 && p.assembled == 0);
            } else {
                Player player(writer.output);
                CHECK(player.duration == 29990 || player.duration == 30000);
                CHECK(player.info.frame_count == 3 && p.ended == 1 && p.assembled == 1);
            }
        }
        CHECK(p.added == p.freed);
    }
    std::puts("R05 concurrent stop/timeout: 4 failure/cancel combinations, zero or one assembly; all pictures freed");
}

class ChartSource final : public snap::live::FrameSource {
    int frame_ = 0;
public:
    bool read(snap::live::Surface& s, int64_t& stamp) override {
        // Fixed small syntax-coloured text above an animated checkerboard.
        for (int y = 0; y < s.size.height; ++y) {
            auto* row = s.bits + size_t(y) * s.size.width;
            for (int x = 0; x < s.size.width; ++x) {
                const bool dark = ((x + 5 * frame_) / 16 + y / 16) % 2;
                row[x] = y < 84 ? 0xfff7f8fau : dark ? 0xff204060u : 0xffedbc69u;
            }
        }
        const HDC dc = s.dc();
        auto font = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, ANSI_CHARSET,
                                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, FIXED_PITCH, L"Consolas");
        CHECK(font);
        auto old = SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(76, 38, 154));
        const BOOL a = TextOutW(dc, 12, 10, L"int answer = 42;", 16);
        SetTextColor(dc, RGB(0, 87, 124));
        const BOOL b = TextOutW(dc, 12, 32, L"if (x != 0) return x;", 21);
        SetTextColor(dc, RGB(150, 35, 16));
        const BOOL c = TextOutW(dc, 12, 54, L"SN-704182  2026-12-16", 21);
        SelectObject(dc, old);
        DeleteObject(font);
        CHECK(a && b && c && GdiFlush());
        stamp = 100 * frame_++;
        return true;
    }
};

void compare(Dimensions input, Dimensions expected, bool lossless) {
    const auto target = fit(input.width, input.height, 1280);
    CHECK(target.width == expected.width && target.height == expected.height);
    const bool original = input.width == target.width;
    const int count = original ? 6 : 2;
    std::vector<Frame> reference;
    snap::live::Capture camera({0, 0, input.width, input.height}, target);
    Encoder encoder(target, lossless);
    for (int i = 0; i < count; ++i) {
        const auto* surface = camera.grab(false);
        CHECK(surface && !camera.pending() && camera.timestamp() == i * 100);
        CHECK(surface->size.width == expected.width && surface->size.height == expected.height);
        reference.push_back({i * 100, {surface->bits, surface->bits + surface->count()}});
        encoder.add(reference.back());
    }
    Animation data;
    encoder.finish(data, count * 100);
    Player player(data);
    CHECK(int(player.info.canvas_width) == expected.width && int(player.info.canvas_height) == expected.height);
    CHECK(int(player.info.frame_count) == count && player.duration == count * 100);
    uint64_t error = 0;
    for (const auto& frame : reference) {
        const auto* pixels = player.pixels(frame.ms);
        const auto* expectedBytes = reinterpret_cast<const uint8_t*>(frame.pixels.data());
        for (size_t j = 0; j < frame.pixels.size() * 4; ++j) {
            const int delta = pixels[j] - expectedBytes[j];
            error += delta * delta;
        }
    }
    CHECK(!lossless || error == 0);
    std::printf("R09 %dx%d -> %dx%d %s, %d frames, %zu bytes",
                input.width, input.height, target.width, target.height,
                lossless ? "lossless" : "lossy", count, data.data.size);
    if (error) {
        const auto mse = double(error) / (count * target.width * target.height * 3);
        std::printf(", RGB PSNR %.2f dB", 10 * std::log10(255.0 * 255 / mse));
    } else std::printf(", exact pixels");
    std::puts("");
    if (original) {
        std::ofstream out(lossless ? "chart-lossless.webp" : "chart-lossy.webp", std::ios::binary);
        out.write(reinterpret_cast<const char*>(data.data.bytes), data.data.size);
        CHECK(out);
    }
}
}

std::unique_ptr<snap::live::FrameSource> snap::live::FrameSource::open(const RECT&, bool) {
    return std::make_unique<ChartSource>();
}

int main() try {
    races();
    pressure();
    compare({3840,2160}, {1280,720}, true);
    compare({1919,1079}, {1280,720}, true);
    compare({320,200}, {320,200}, true);
    compare({320,200}, {320,200}, false);
    return 0;
} catch (const std::exception& err) {
    std::fprintf(stderr, "%s\n", err.what());
    return 1;
}
