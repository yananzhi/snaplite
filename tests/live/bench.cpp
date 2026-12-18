#include "Scene.h"

#include <windows.h>
#include <psapi.h>
#include <chrono>
#include <cstdio>
#include <string_view>
#include <stdexcept>
#include <algorithm>
#include <cstring>

// Run each workload in its own process. Windows tracks the high-water mark
// of the process commit charge, including the transient WebP assembly buffer.
namespace {
using namespace snap::record;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr int frames = 150;
constexpr double mib = 1024.0 * 1024.0;

PROCESS_MEMORY_COUNTERS_EX counters() {
    PROCESS_MEMORY_COUNTERS_EX info{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&info),
                              sizeof(info))) throw std::runtime_error("GetProcessMemoryInfo");
    return info;
}

int run(std::string_view mode) {
    Scene scene(mode);
    scene.draw(0);
    const auto limit = commitLimit(counters().PrivateUsage, size);
    Recorder writer(size);
    int submitted = 0, inputMs[frames]{};
    bool limited = false;
    const auto start = Clock::now();
    auto elapsed = [&] { return int(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count()); };
    for (int i = 0; i < frames; ++i) {
        std::this_thread::sleep_until(start + i * 100ms);
        if (i && counters().PrivateUsage >= limit) {
            limited = true;
            break;
        }
        if (i) scene.draw(i);
        const int ms = elapsed();
        if (ms >= 15000 || (i && ms <= inputMs[i - 1])) throw std::runtime_error("producer lag");
        inputMs[i] = ms;
        writer.submit({ms, scene.pixels});
        ++submitted;
    }
    if (!limited) std::this_thread::sleep_until(start + 15s);
    const int endMs = elapsed();
    const auto stop = Clock::now();
    writer.stop(endMs);
    while (!writer.done) {
        if (Clock::now() - stop > 30s) throw std::runtime_error("stop timeout");
        std::this_thread::sleep_for(1ms);
    }
    if (writer.failed) throw std::runtime_error("encode");
    Player player(writer.output); // includes decoding the first displayable BGRA frame
    const double previewMs = std::chrono::duration<double, std::milli>(Clock::now() - stop).count();
    const auto peak = counters().PeakPagefileUsage;
    const bool still = mode == "static";
    const unsigned count = player.info.frame_count;
    if (int(player.info.canvas_width) != size.width || int(player.info.canvas_height) != size.height ||
        (still ? count != 1 : count != unsigned(submitted) - writer.dropped || player.duration != endMs))
        throw std::runtime_error("container metadata");
    // Validate every reconstructed frame against the exact original. Use the
    // source index encoded in the first pixel to distinguish skips from repeats.
    int previous = -1;
    unsigned decoded = 0;
    for (int i = 0; i < submitted; ++i) {
        const auto* data = player.pixels(inputMs[i]);
        const int index = data[0];
        if (index < previous || index > i) throw std::runtime_error("order");
        if (previous == index) continue;
        scene.draw(index);
        if (std::memcmp(scene.pixels.data(), data, scene.pixels.size() * 4))
            throw std::runtime_error("pixel mismatch");
        ++decoded;
        previous = index;
    }
    if (decoded != count || previous != (still ? 0 : submitted - 1)) throw std::runtime_error("frame count");
    std::printf("%.*s,%d,%u,%u,%d,%d,%zu,%.2f,%.2f,%d,%d\n", int(mode.size()), mode.data(), submitted,
                writer.dropped, decoded, endMs, player.duration, writer.output.data.size,
                peak / mib, previewMs, still, limited);
    if (mode == "scroll" && (limited || peak > 384 * mib || previewMs > 2000)) return 1;
    return 0;
}
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const std::string_view mode(argv[1]);
    if (mode != "scroll" && mode != "static" && mode != "noise") return 2;
    try {
        return run(mode);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s: %s\n", argv[1], e.what());
        return 1;
    }
}
