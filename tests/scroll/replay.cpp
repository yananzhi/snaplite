#include "scroll/Session.h"

#include <algorithm>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>

#ifdef _WIN32
#include "scroll/AutoScroll.h"
#endif

using namespace snap::scroll;

#ifdef _WIN32
void verifyBudgetPng(Image image);
#endif

static void require(bool value, const char* description) {
    if (!value) throw std::runtime_error(description);
}

static std::vector<Pixel> texture(int width, int height, int offset, int period = 0, int repeat = 1) {
    std::vector<Pixel> result(width * height);
    for (int y = 0; y < height; ++y) {
        unsigned int seed = (period ? (y + offset) % period : y + offset) + 1;
        for (int x = 0; x < width; x += repeat) {
            seed = 1664525u * seed + 1013904223u;
            std::fill_n(result.data() + y * width + x, std::min(repeat, width - x), 0xff000000u | (seed >> 8));
        }
    }
    return result;
}

static void synthetic() {
#ifdef _WIN32
    using Action = StepPolicy::Action;
    StepPolicy autoSteps;
    require(autoSteps.next(Status::Waiting, 0) == Action::Wait, "J14 no wheel until stable");
    require(autoSteps.next(Status::Started, 100) == Action::Step, "J14 initial step");
    require(autoSteps.next(Status::Appended, 360) == Action::Wait, "J14 avoid queued steps");
    require(autoSteps.next(Status::Unchanged, 550) == Action::Step, "J14 confirmed next step");
    require(autoSteps.next(Status::Unchanged, 1350) == Action::Step, "J14 second try");
    require(autoSteps.next(Status::Unchanged, 2150) == Action::Step, "J14 third try");
    require(autoSteps.next(Status::Unchanged, 2950) == Action::End, "J14 three misses");
    require(StepPolicy{}.next(Status::Uncertain, 0) == Action::Stop, "J14 one uncertain");
#endif
    constexpr int w = 241, h = 256;
    auto a = texture(w, h, 0);
    auto b = texture(w, h, 91);
    Session live;
    require(live.sample(a.data(), w, h, 0) == Status::Waiting, "first frame must settle");
    require(live.sample(a.data(), w, h, 80) == Status::Started, "first stable frame");
    require(live.sample(b.data(), w, h, 160) == Status::Waiting && live.height() == h, "moving");
    require(live.sample(b.data(), w, h, 240) == Status::Appended, "odd displacement");
    require(live.image().pixels == texture(w, h + 91, 0), "J06 no stationary margins");
    require(live.sample(b.data(), w, h, 10240) == Status::Unchanged, "J10 idle 10 seconds");
    require(live.undo() && live.image().pixels == a, "undo restores all pixels");
    require(live.sample(b.data(), w, h, 10320) == Status::Unchanged && live.height() == h,
            "undo must not immediately recommit");
    live.realign();
    require(live.sample(b.data(), w, h, 10400) == Status::Waiting, "manual retry");
    require(live.sample(b.data(), w, h, 10480) == Status::Appended, "retry confirms alignment");
    auto thumb = live.thumbnail(90, 150);
    require(thumb.width == 90 && thumb.height == 129, "preview aspect ratio");
    Session limited({}, h + 90);
    require(limited.pushStable(a.data(), w, h) == Status::Started &&
            limited.pushStable(b.data(), w, h) == Status::Limit && limited.image().pixels == a,
            "configured height limit preserves the last complete segment");
    Session text;
    std::vector<Pixel> lines(96 * 96);
    for (int y = 0; y < 96; ++y)
        std::fill_n(lines.data() + y * 96, 96, y % 2 ? 0xffffffffu : 0xff000000u);
    text.pushStable(lines.data(), 96, 96);
    require(text.thumbnail(48, 48).pixels == std::vector<Pixel>(48 * 48, 0xff808080u),
            "downsampling must retain thin text lines between sampling rows");
    require(live.pushStable(a.data(), w + 1, h) == Status::Invalid, "dimension change");
    require(live.pushStable(a.data(), std::numeric_limits<int>::max(), h) == Status::Invalid,
            "reject overflow before accessing pixels");

    Session periodic;
    periodic.pushStable(texture(w, h, 0, 16).data(), w, h);
    require(periodic.pushStable(texture(w, h, 9, 16).data(), w, h) == Status::Uncertain,
            "J05 ambiguous periodic data");
    Session flat;
    flat.pushStable(std::vector<Pixel>(w * h, 0xff000000u).data(), w, h);
    require(flat.pushStable(std::vector<Pixel>(w * h, 0xffffffffu).data(), w, h) == Status::Uncertain,
            "J05 textureless data");
    std::rotate(b.begin(), b.begin() + 6, b.end());
    Session drift;
    drift.pushStable(a.data(), w, h);
    require(drift.pushStable(b.data(), w, h) == Status::Uncertain, "horizontal drift");
}

static void budget() {
    constexpr int w = 2000, h = 1000, step = 500;
    // Keep the test PNG compact while preserving a distinct texture in each row.
    auto strip = [](int y) { return texture(w, h, y, 0, 10); };
    Session s;
    for (int y = 0; y <= 24000 - h; y += step) {
        const auto result = s.pushStable(strip(y).data(), w, h);
        require(result == (y ? Status::Appended : Status::Started), "J11 stitching within budget");
    }
    require(s.height() == 24000, "J11 maximum height");
    require(s.pushStable(strip(23500).data(), w, h) == Status::Limit, "J11 overflow");
    require(s.height() == 24000 && s.thumbnail(100, 1200).height == 1200, "J11 retain output");
    auto result = s.image();
    require(result.width == w && result.height == 24000 && result.pixels.size() == 48000000, "J11 final size");
    for (int y = 0; y < result.height; y += h) {
        const auto expected = strip(y);
        require(std::equal(expected.begin(), expected.end(), result.pixels.data() + y * w),
                "J11 missing or duplicated rows");
    }
    require(s.undo() && s.height() == 23500, "undo after limit");
    s = Session{};
#ifdef _WIN32
    verifyBudgetPng(std::move(result));
#endif
}

static void adjustEdges() {
    constexpr int w = 320, h = 240, step = 63;
    constexpr int left = 30, right = 47, top = 24, bottom = 48;
    auto page = [](int offset, Pixel animation) {
        auto image = texture(w, h, offset);
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x)
            if (x < left || x >= w - right || y < top || y >= h - bottom)
                image[y * w + x] = animation;
        return image;
    };
    Session s;
    const auto first = page(0, 0xff101010);
    const auto second = page(step, 0xff101010);
    const auto next = page(2 * step, 0xffefefef);
    require(s.pushStable(first.data(), w, h) == Status::Started &&
            s.pushStable(second.data(), w, h) == Status::Appended, "J08 first page pair");
    const auto before = s.image();
    require(s.pushStable(next.data(), w, h) == Status::Uncertain &&
            s.image().pixels == before.pixels, "J08 dynamic edges must not join");
    require(!s.configure({w - 10, right, {}, false}, w, h) &&
            !s.configure({0, 0, Bands{top, h}, true}, w, h) &&
            !s.configure({0, 0, {}, true}, w, h) &&
            s.image().pixels == before.pixels, "J08 invalid crop changed document");
    const Alignment adjust{left, right, Bands{top, bottom}, true};
    require(s.configure(adjust, w, h), "J08 calibrate");
    const auto flicker = page(2 * step, 0xff111111);
    require(s.sample(next.data(), w, h, 0) == Status::Waiting &&
            s.sample(flicker.data(), w, h, 90) == Status::Appended, "J08 ignore side and footer flicker");
    const auto result = s.image();
    require(result.width == w - left - right && result.height == h + step * 2 - top - bottom,
            "J08 wrong crop dimensions");
    const auto original = texture(w, h + 2 * step, 0);
    for (int y = 0; y < result.height; ++y)
        require(std::equal(result.pixels.begin() + y * result.width,
                           result.pixels.begin() + (y + 1) * result.width,
                           original.begin() + (top + y) * w + left), "J08 body mismatch");
    const auto preview = s.thumbnail(w, result.height);
    require(preview.pixels == result.pixels, "J08 inconsistent preview");
    require(s.configure({left, right, Bands{top, bottom}, false}, w, h) &&
            s.height() == h + 2 * step, "J08 retain header and footer");
    require(s.image().pixels.front() == first[left] &&
            s.image().pixels.back() == flicker.back(), "J08 retained stationary bars");
    require(s.configure({}, w, h) && s.undo() && s.image().pixels == before.pixels,
            "J08 reset and undo must restore original pixels");
    require(s.configure(adjust, w, h) && s.pushStable(page(1000, 0xff664422).data(), w, h) ==
            Status::Uncertain && s.configure({}, w, h) && s.image().pixels == before.pixels,
            "J08 failed adjusted retry dropped original rows");
}

static void inertia() {
    constexpr int w = 241, h = 256;
    Session live;
    auto sample = [&](int y, int ms) { return live.sample(texture(w, h, y).data(), w, h, ms); };
    require(sample(0, 0) == Status::Waiting && sample(0, 80) == Status::Started, "J09 initial view");
    for (int i = 1; i <= 10; ++i) {
        require(sample(i * 24, 80 + i * 80) == Status::Waiting && live.height() == h,
                "J09 committed a moving frame before settling");
    }
    // The final frame has only 16 rows of overlap with the first. A retained
    // intermediate frame is needed to recover a complete 240-pixel advance.
    auto settled = texture(w, h, 240);
    for (int y = 0; y < 4; ++y)
        std::fill_n(settled.data() + w * y, 4, 0xff000000u);
    require(live.sample(settled.data(), w, h, 960) == Status::Appended &&
            live.image().pixels == texture(w, h + 240, 0), "J09 bridge with small local animation");
    const auto trusted = live.image().pixels;
    for (int i = 1; i <= 6; ++i) sample(240 + i * 16, 960 + i * 80);
    require(sample(240, 1520) == Status::Waiting && sample(240, 1600) == Status::Unchanged &&
            live.image().pixels == trusted, "J09 reversed inertia left unconfirmed pixels");
    auto gradient = texture(w, h, 0);
    for (int y = 0; y < h; ++y)
        std::fill_n(gradient.data() + y * w, w, 0xff000000u | (y * 0x010101u));
    require(live.sample(gradient.data(), w, h, 1680) == Status::Waiting &&
            live.sample(gradient.data(), w, h, 1760) == Status::Uncertain &&
            live.image().pixels == trusted, "J09 textureless gradient must not append");
}

#ifdef _WIN32
static void takeover() {
    struct FakeTarget {
        int* sent;
        bool locate(RECT) { return true; }
        AutoState check(std::int64_t) { return AutoState::Moving; }
        bool wheel() { ++*sent; return true; }
    };
    constexpr int w = 241, h = 256;
    for (int scenario = 0; scenario < 3; ++scenario) {
        Session live;
        int sent = 0;
        Automatic<FakeTarget> control({&sent});
        require(control.start({0, 0, w, h}, 0), "J14 start");
        auto sample = [&](int y, int ms) {
            const auto state = live.sample(texture(w, h, y).data(), w, h, ms);
            return control.tick(state, ms);
        };
        require(sample(0, 0) == AutoState::Moving && sent == 0 &&
                sample(0, 80) == AutoState::Moving && sent == 1, "J14 wait for initial stable image");
        if (scenario == 0) {
            require(sample(0, 880) == AutoState::Moving && sample(0, 1680) == AutoState::Moving &&
                    sample(0, 2480) == AutoState::End && sent == 3, "J14 three attempts without motion");
        } else if (scenario == 1) {
            require(sample(400, 160) == AutoState::Moving && sample(400, 240) == AutoState::Stopped &&
                    sent == 1, "J14 stop on one unconfirmed overlap");
        } else {
            control.stop();
        }
        const int atStop = sent;
        require(!control.active() && sample(0, 2600) == AutoState::Off &&
                sample(0, 2680) == AutoState::Off && live.height() == h, "J14 stop not sticky");
        require(sample(90, 2800) == AutoState::Off && sample(90, 2880) == AutoState::Off &&
                live.image().pixels == texture(w, h + 90, 0) && sent == atStop,
                "J14 manual takeover, no additional wheel messages");
        require(live.undo() && live.height() == h && live.image().pixels == texture(w, h, 0),
                "J14 manual correction failed");
    }
}
#endif

static void replay(bool automatic) {
    constexpr int w = 960, h = 540, top = 64, bottom = 36;
    constexpr int count = 8, step = 176, total = h + (count - 1) * step;
    // Build the entire reference first. Repeated 88 px rows have common
    // whitespace and dividers, with distinct content in each column.
    auto expected = texture(w, total, 0, 0, 4);
    std::fill_n(expected.begin(), top * w, 0xfff3f6fcu);
    std::fill_n(expected.end() - bottom * w, bottom * w, 0xffe5f5eeu);
    for (int y = top; y < total - bottom; ++y) {
        const int row = (y - top) % 88;
        for (int x = 0; x < w; ++x) {
            auto& pixel = expected[y * w + x];
            if (row == 87) pixel = 0xffdfe6eeu;
            else if (row < 22 || row > 66 || x % 192 < 40) pixel = 0xffffffffu;
        }
    }
    std::vector<std::vector<Pixel>> frames(count, std::vector<Pixel>(w * h));
    for (int i = 0; i < count; ++i) {
        auto& f = frames[i];
        std::copy_n(expected.begin(), top * w, f.begin());
        std::copy_n(expected.begin() + (top + i * step) * w, (h - top - bottom) * w, f.begin() + top * w);
        std::copy_n(expected.end() - bottom * w, bottom * w, f.end() - bottom * w);
    }
    const auto bands = automatic ? std::optional<Bands>{} : std::optional{Bands{top, bottom}};
    Session gap(bands);
    gap.pushStable(frames[0].data(), w, h);
    require(gap.pushStable(frames[4].data(), w, h) == Status::Uncertain, "J03 overshoot");
    require(gap.image().pixels == frames[0], "J03 keep last accepted screen");

    Session s(bands);
    require(s.pushStable(frames[0].data(), w, h) == Status::Started, "J01 initial frame");
    for (int i = 1; i < count; ++i) {
        const auto status = s.pushStable(frames[i].data(), w, h);
        const auto m = s.lastMatch();
        require(status == Status::Appended && m.dy == step, "J01 expected 176 px");
        require(m.fixed.top == top && m.fixed.bottom == bottom, "J01 incorrect fixed bands");
        require(s.height() == h + step * i, "J01 incorrect height");
        if (i == 1) {
            for (int n = 0; n < 5; ++n)
                require(s.pushStable(frames[1].data(), w, h) == Status::Unchanged, "J02 duplicate");
        }
        if (i == 2) {
            require(s.pushStable(frames[1].data(), w, h) == Status::Backward, "J04 backward");
            require(s.pushStable(frames[2].data(), w, h) == Status::Unchanged, "J04 resume");
        }
    }
    const Image result = s.image();
    require(result.width == w && result.height == total && result.pixels == expected,
            automatic ? "J01 automatic alignment pixel mismatch" : "J01 fixed alignment pixel mismatch");
    require(s.undo() && s.height() == total - step, "J10 undo last segment");
    require(s.pushStable(frames.back().data(), w, h) == Status::Appended &&
            s.image().pixels == expected, "J10 restore last segment");
}

int main(int argc, char** argv) {
    try {
        if (argc == 1) {
            synthetic();
            adjustEdges();
            inertia();
#ifdef _WIN32
            takeover();
#endif
        } else if (std::string_view(argv[1]) == "--budget") {
            budget();
        } else if (std::string_view(argv[1]) == "--replay") {
            replay(false);
            replay(true);
        } else {
            throw std::invalid_argument("usage: stitch_replay [--replay|--budget]");
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
