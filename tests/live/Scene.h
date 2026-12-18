#pragma once
#include "record/Recorder.h"
#include <algorithm>
#include <string_view>

namespace {
constexpr snap::record::Dimensions size{1280, 720};
struct Scene {
    std::string_view mode;
    std::vector<uint32_t> pixels;
    explicit Scene(std::string_view name) : mode(name), pixels(size.width * size.height) {}

    void draw(int index) {
        if (mode == "static") index = 0;
        if (mode == "noise") {
            // Deterministic, incompressible stress case, not a typical desktop.
            uint32_t state = 0xe9014d33u + index;
            for (auto& p : pixels) {
                state ^= state << 13;
                state ^= state >> 17;
                state ^= state << 5;
                p = 0xff000000u | (state & 0xffffffu);
            }
        } else {
            // Fixed heading, alternating rows, columns and pseudo-glyphs.
            for (int y = 0; y < size.height; ++y) {
                auto* line = pixels.data() + y * size.width;
                if (y < 48) {
                    std::fill_n(line, size.width, 0xff163553u);
                    continue;
                }
                const int sy = y - 48 + index * 17, row = sy / 36, v = sy % 36;
                std::fill_n(line, size.width, !v ? 0xffe3e7eeu : row % 2 ? 0xfff5f7fau : 0xffffffffu);
                for (int x = 0; x < size.width; x += 160) {
                    line[x] = 0xffe3e7eeu;
                    if (v < 10 || v >= 26) continue;
                    uint32_t seed = (row * 137u + x + v) * 2654435761u;
                    for (int i = 0; i < 11; ++i) {
                        seed = seed * 1664525u + 1013904223u;
                        for (int bit = 0; bit < 7; ++bit)
                            if (seed & (0x10000u << bit)) line[x + 12 + i * 10 + bit] = 0xff27384au;
                    }
                }
            }
        }
        pixels[0] = 0xff003300u + index;
    }
};
}
