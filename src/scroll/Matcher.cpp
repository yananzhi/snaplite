#include "scroll/Matcher.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace snap::scroll {
namespace {
constexpr int zones = 5;
constexpr double minScore = 0.96;
constexpr double minLead = 0.04;
using Profile = std::array<float, zones>;

int luma(Pixel p) {
    return int(((p & 255) * 29 + ((p >> 8) & 255) * 150 + ((p >> 16) & 255) * 77) >> 8);
}

bool equalRow(const Pixel* a, const Pixel* b, int width) {
    int changes = 0;
    for (int x = 0; x < width; ++x)
        if (std::abs(luma(a[x]) - luma(b[x])) > 4 && ++changes > width / 200) return false;
    return true;
}

struct View {
    const Pixel* data;
    int width;
    int height;
    int usable; // omit the right-hand scrollbar from matching, not from output

    const Pixel* row(int y) const { return data + y * width; }
};

Bands stationary(View a, View b) {
    Bands band;
    const int limit = a.height / 3;
    while (band.top < limit && equalRow(a.row(band.top), b.row(band.top), a.usable)) ++band.top;
    while (band.bottom < limit) {
        const int y = a.height - 1 - band.bottom;
        if (!equalRow(a.row(y), b.row(y), a.usable)) break;
        ++band.bottom;
    }
    return band;
}

// Runs of white margins or identical table dividers may be stationary AND
// part of the scrolling content. Give them back to the body when they match
// after translating by the candidate displacement as well.
Bands refine(View a, View b, Bands band, int dy) {
    while (band.top > 0) {
        const int y = band.top - 1;
        if (!equalRow(a.row(y + dy), b.row(y), a.usable)) break;
        --band.top;
    }
    while (band.bottom > 0) {
        const int y = a.height - band.bottom;
        if (!equalRow(a.row(y), b.row(y - dy), a.usable)) break;
        --band.bottom;
    }
    return band;
}

// Compact the horizontal and vertical edges of each row into five strips.
// Search integer shifts (including odd offsets) on the compact profiles.
std::vector<Profile> profiles(View frame, Bands band) {
    const int h = frame.height - band.top - band.bottom;
    std::vector<Profile> out(h - 1);
    for (int y = 0; y < h - 1; ++y) {
        const Pixel* row = frame.row(y + band.top);
        for (int z = 0; z < zones; ++z) {
            const int end = (z + 1) * frame.usable / zones;
            int energy = 0;
            for (int x = z * frame.usable / zones; x + 1 < end; x += 3) {
                const int p = luma(row[x]);
                energy += std::abs(p - luma(row[x + 1])) + std::abs(p - luma(row[x + frame.width]));
            }
            out[y][z] = static_cast<float>(energy);
        }
    }
    return out;
}

double coarse(const Profile* a, const Profile* b, int n) {
    float error = 0, total = 0;
    const int step = std::max(1, n / 240);
    for (int i = 0; i < n; i += step) {
        for (int z = 0; z < zones; ++z) {
            const float x = a[i][z], y = b[i][z];
            error += std::abs(x - y);
            total += x + y;
        }
    }
    return total ? 1. - error / total : 0.;
}

// A match needs support from at least three textured strips. Normalizing the
// gradient error avoids high scores caused by large areas of blank background.
double verify(View a, View b, Bands band, int dy) {
    const int end = a.height - band.bottom - dy - 1;
    std::array<double, zones> scores{};
    int used = 0;
    for (int z = 0; z < zones; ++z) {
        const int left = z * a.usable / zones;
        const int right = (z + 1) * a.usable / zones - 1;
        std::int64_t energy = 0, error = 0;
        for (int y = band.top; y < end; ++y) {
            const auto* p = a.row(y + dy);
            const auto* q = b.row(y);
            for (int x = left; x < right; ++x) {
                const int u = luma(p[x]), v = luma(q[x]);
                const int ax = u - luma(p[x + 1]), ay = u - luma(p[x + a.width]);
                const int bx = v - luma(q[x + 1]), by = v - luma(q[x + b.width]);
                const int dx = ax - bx, dyError = ay - by;
                energy += ax * ax + ay * ay + bx * bx + by * by;
                error += dx * dx + dyError * dyError;
            }
        }
        const int area = (end - band.top) * (right - left);
        if (energy > 16LL * area) scores[used++] = 1. - double(error) / double(energy);
        if (used + zones - z - 1 < 3) return 0;
    }
    std::sort(scores.begin(), scores.begin() + used);
    return scores[used - 3]; // third strongest independent vote
}
} // namespace

bool similar(const Pixel* a, const Pixel* b, int width, int height, const Alignment& bounds) {
    if (std::memcmp(a, b, std::size_t(width) * height * sizeof(Pixel)) == 0) return true;
    const auto [top, bottom] = bounds.fixed.value_or(Bands{});
    int changes = 0;
    // Ignore activity in excluded areas while deciding whether the page settled.
    const int limit = (width - bounds.left - bounds.right) * (height - top - bottom) / 800;
    for (int y = top; y < height - bottom; y += 2)
        for (int x = bounds.left; x < width - bounds.right; x += 2) {
            const int i = y * width + x;
            if (std::abs(luma(a[i]) - luma(b[i])) > 8 && ++changes > limit) return false;
        }
    return true;
}

Match align(const Pixel* a, const Pixel* b, int width, int height, const Alignment& bounds) {
    const int bodyWidth = width - bounds.left - bounds.right;
    const int usable = bodyWidth - std::min(bodyWidth / 24, 28);
    const View old{a + bounds.left, width, height, usable}, next{b + bounds.left, width, height, usable};
    const auto& fixed = bounds.fixed;
    const Bands band = fixed ? *fixed : stationary(old, next);
    const int body = height - band.top - band.bottom;
    const int maxShift = body - std::max(64, (body + 3) / 4);
    if (maxShift <= 0) return {};

    const auto p = profiles(old, band), q = profiles(next, band);
    struct Peak { int shift; double score; };
    std::vector<Peak> peaks;
    for (int d = 1; d <= maxShift; ++d) {
        const int n = body - 1 - d;
        peaks.push_back({d, coarse(p.data() + d, q.data(), n)});
        peaks.push_back({-d, coarse(q.data() + d, p.data(), n)});
    }
    // Test the most promising peaks in both directions. Never commit a
    // negative displacement or break a tie in a repeated texture by distance.
    const auto count = std::min<std::size_t>(6, peaks.size());
    std::partial_sort(peaks.begin(), peaks.begin() + count, peaks.end(),
                      [](Peak x, Peak y) { return x.score > y.score; });
    Match best{};
    double runnerUp = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const auto [shift, quality] = peaks[i];
        if (quality < 0.78) break;
        const View first = shift > 0 ? old : next, second = shift > 0 ? next : old;
        const int distance = std::abs(shift);
        const Bands crop = fixed ? band : refine(first, second, band, distance);
        const double score = verify(first, second, crop, distance);
        if (score > best.confidence) {
            runnerUp = best.confidence;
            best = {shift, score, crop};
        } else {
            runnerUp = std::max(runnerUp, score);
        }
        if (runnerUp > 1. - minLead) return {};
    }
    if (best.confidence < minScore || best.confidence - runnerUp < minLead) return {};
    return best;
}

} // namespace snap::scroll
