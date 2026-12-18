#include "record/Recorder.h"
#include <chrono>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace snap::record;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)

namespace {

constexpr Dimensions size{960, 540};

Frame frame(int index, int ms) {
    Frame f{ms, std::vector<uint32_t>(size.width * size.height, 0xfff2f6ff)};
    // Distinct, lossless colour identifier and a moving stripe.
    f.pixels[0] = 0xff405000u + index;
    for (int y = 0; y < size.height; ++y) {
        auto begin = f.pixels.begin() + y * size.width + 1 + index * 20;
        std::fill_n(begin, 12, 0xff0840c8u);
    }
    return f;
}

void verify(const Animation& result, const std::vector<int>& ends, const char* output) {
    Player preview(result);
    CHECK(int(preview.info.canvas_width) == size.width && int(preview.info.canvas_height) == size.height);
    CHECK(preview.info.frame_count == ends.size() && preview.duration == ends.back());
    std::unique_ptr<WebPAnimDecoder, decltype(&WebPAnimDecoderDelete)> decoder(
        WebPAnimDecoderNew(&result.data, nullptr), WebPAnimDecoderDelete);
    CHECK(decoder);
    int ms = 0;
    for (size_t i = 0; i < ends.size(); ++i) {
        auto expected = frame(int(i), ms);
        CHECK(std::memcmp(preview.pixels(ms), expected.pixels.data(), expected.pixels.size() * 4) == 0);
        uint8_t* rgba = nullptr;
        CHECK(WebPAnimDecoderGetNext(decoder.get(), &rgba, &ms));
        CHECK(ms == ends[i]);
        CHECK(rgba[0] == 0x40 && rgba[1] == 0x50 && rgba[2] == i && rgba[3] == 255);
    }
    CHECK(!WebPAnimDecoderHasMoreFrames(decoder.get()));
    CHECK(preview.pixels(ms + 17)[0] == 0);
    std::ofstream out(output, std::ios::binary);
    out.write(reinterpret_cast<const char*>(result.data.bytes), result.data.size);
    CHECK(out);
}

void await(Recorder& recorder) {
    using namespace std::chrono_literals;
    for (int i = 0; i < 2000 && !recorder.done; ++i) std::this_thread::sleep_for(5ms);
    CHECK(recorder.done);
}

void replay() {
    Timeline clock;
    clock.start(10000);
    clock.pause(10800);
    CHECK(clock.at(11600) == 800);
    clock.resume(11800);
    CHECK(clock.at(12400) == 1400);
    CHECK(fit(1919, 1079, 1280).height == 720);
    CHECK(fit(3840, 2160, 1280).width == 1280);
    CHECK(fit(320, 200, 1280).width == 320);
    CHECK(fit(1, 8000, 1280).width == 1);

    Animation full;
    Encoder sequence(size, true);
    std::vector<int> ends;
    for (int i = 0; i < 30; ++i) {
        sequence.add(frame(i, i * 100));
        ends.push_back((i + 1) * 100);
    }
    sequence.finish(full, 3000);
    verify(full, ends, "sequence.webp");

    Animation drop;
    Encoder skipped(size, true);
    skipped.add(frame(0, 0));
    skipped.add(frame(1, 100));
    skipped.add(frame(4, 100));
    skipped.add(frame(4, 99));
    skipped.add(frame(2, 300));
    skipped.add(frame(3, 400));
    skipped.finish(drop, 500);
    verify(drop, {100, 300, 400, 500}, "drop.webp");

    // A producer faster than the encoder must retain both endpoints and the real elapsed time.
    Recorder burst(size);
    for (int i = 0; i < 30; ++i) burst.submit(frame(i, i * 100));
    burst.stop(3000);
    await(burst);
    CHECK(!burst.failed);
    Player player(burst.output);
    CHECK(player.duration == 3000 && player.info.frame_count + burst.dropped == 30);
    CHECK(player.pixels(0)[0] == 0 && player.pixels(2999)[0] == 29);

    Recorder paused(size);
    paused.submit(frame(0, 0));
    paused.submit(frame(1, 800));
    paused.stop(clock.at(12400));
    paused.stop(2500);
    await(paused);
    CHECK(!paused.failed);
    verify(paused.output, {800, 1400}, "pause.webp");

    Recorder still(size);
    still.submit(frame(0, 0));
    still.submit(frame(0, 100));
    still.stop(200);
    await(still);
    CHECK(!still.failed && Player(still.output).info.frame_count == 1);

    Recorder single(size);
    const auto original = frame(7, 0);
    single.submit(original);
    single.stop(100);
    await(single);
    CHECK(!single.failed && single.output.data.size);
    Player photo(single.output);
    CHECK(photo.info.frame_count == 1);
    CHECK(std::memcmp(photo.pixels(0), original.pixels.data(), original.pixels.size() * 4) == 0);
    CHECK(std::memcmp(photo.pixels(500), original.pixels.data(), original.pixels.size() * 4) == 0);
    std::cout << "R04: single input resolves to one lossless still image.\n";

    Recorder empty(size);
    empty.stop(0);
    await(empty);
    CHECK(empty.failed && !empty.output.data.size);
    Recorder invalid(size);
    invalid.submit({0, {}});
    invalid.stop(500);
    await(invalid);
    CHECK(invalid.failed && !invalid.output.data.size);

    Recorder aborted(size);
    aborted.submit(frame(0, 0));
    aborted.cancel();
    await(aborted);
    CHECK(!aborted.output.data.size);
}
}

int main() {
    try {
        replay();
        std::cout << "WebP: timing, BGRA, looping, static, cancel and failure checks passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
