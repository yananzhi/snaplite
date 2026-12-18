// By default, simulate a shared desktop surface. --desktop additionally
// draws a synthetic strip over a real display boundary and compares only
// that strip in memory. No desktop pixels are written to disk.
#include "platform/Desktop.h"
#include <dwmapi.h>
#include <iostream>
#include <string_view>

namespace {
using namespace snap;
constexpr int margin = 16;

BOOL CALLBACK monitor(HMONITOR, HDC, LPRECT rect, LPARAM data) {
    auto& screens = *reinterpret_cast<std::vector<Rect>*>(data);
    screens.push_back({rect->left, rect->top, rect->right, rect->bottom});
    return TRUE;
}

Rect seam(const std::vector<Rect>& screens) {
    for (auto a : screens) for (auto b : screens) {
        if (a.r != b.l || std::min(a.w(), b.w()) < 256) continue;
        int lo = std::max(a.t, b.t) + margin, hi = std::min(a.b, b.b) - margin;
        if (hi - lo < 400) continue;
        int y = std::clamp(300, lo, hi - 400);
        return {a.r - 240, y, a.r + 240, y + 400};
    }
    for (auto a : screens) for (auto b : screens) {
        if (a.b != b.t || std::min(a.h(), b.h()) < 216) continue;
        int lo = std::max(a.l, b.l) + margin, hi = std::min(a.r, b.r) - margin;
        if (hi - lo >= 480) return {lo, a.b - 200, lo + 480, a.b + 200};
    }
    return {};
}

uint32_t color(int x, int y) {
    return 0xff000000u | ((x * 7 + y * 11) & 255u) |
           (((x * 3 + y * 5) & 255u) << 8) | (((x * 13 + y) & 255u) << 16);
}

struct Card {
    HWND window{};
    Surface source;
    explicit Card(Rect rect) : source(rect.w() + 2 * margin, rect.h() + 2 * margin) {
        const int w = rect.w() + 2 * margin, h = rect.h() + 2 * margin;
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x)
            source.data[y * w + x] = color(x - margin, y - margin);
        window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
            L"STATIC", L"", WS_POPUP, rect.l - margin, rect.t - margin, w, h,
            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!window) throw std::runtime_error("CreateWindow");
    }
    ~Card() { DestroyWindow(window); }
    void present(Rect rect) const {
        ShowWindow(window, SW_SHOWNOACTIVATE);
        UpdateWindow(window);
        RECT bounds{};
        if (!GetWindowRect(window, &bounds) || bounds.left != rect.l - margin ||
            bounds.top != rect.t - margin || bounds.right != rect.r + margin ||
            bounds.bottom != rect.b + margin) throw std::runtime_error("card geometry");
        HDC target = GetDC(window);
        const BOOL ok = BitBlt(target, 0, 0, rect.w() + 2 * margin, rect.h() + 2 * margin,
                               source.dc, 0, 0, SRCCOPY);
        ReleaseDC(window, target);
        if (!ok || !GdiFlush() || FAILED(DwmFlush())) throw std::runtime_error("present");
    }
};

void verify(const Desktop& desktop, Rect crop) {
    const auto result = extract(desktop, crop);
    int count = 0;
    for (const auto& screen : desktop) {
        const auto part = screen->area.clip(crop);
        if (!part.valid()) continue;
        ++count;
        std::cout << "part " << part.l << ',' << part.t << ' ' << part.w() << 'x' << part.h()
                  << " pitch " << screen->pitch << " offset " << screen->offset.x << ','
                  << screen->offset.y << '\n';
    }
    if (count != 2 || result.width != 480 || result.height != 400)
        throw std::runtime_error("unexpected display split");
    int mismatch = 0;
    for (int y = 0; y < result.height; ++y) for (int x = 0; x < result.width; ++x)
        if (result.pixels[y * result.width + x] != color(x, y)) ++mismatch;
    std::cout << "480x400 synthetic seam, mismatched pixels = " << mismatch << '\n';
    if (mismatch) throw std::runtime_error("unexpected card pixels");
}

void sharedSurface() {
    constexpr int pitch = 6912;
    auto shared = std::make_shared<Surface>(pitch, 2160);
    Desktop desktop;
    for (const Rect bounds : {Rect{0, 0, 3840, 2160}, Rect{3840, 145, 6912, 2065}}) {
        auto screen = std::make_unique<Screen>(bounds, bounds);
        screen->pitch = pitch;
        screen->offset = bounds.origin();
        screen->frozen = shared;
        desktop.push_back(std::move(screen));
    }
    const Rect crop{3600, 300, 4080, 700};
    for (int y = 0; y < crop.h(); ++y) for (int x = 0; x < crop.w(); ++x)
        shared->data[(crop.t + y) * pitch + crop.l + x] = color(x, y) & 0x00ffffffu;
    verify(desktop, crop);

    // A bounding surface covers pixels outside both displays. They must not
    // escape the physical monitor intersection, even when nonzero.
    std::fill_n(shared->data + 144 * pitch + 3836, 8, 0x123456u);
    std::fill_n(shared->data + 145 * pitch + 3836, 8, 0x456789u);
    const auto edge = extract(desktop, {3836, 144, 3844, 146});
    for (int x = 0; x < 8; ++x) {
        if (edge.pixels[x] != (x < 4 ? 0xff123456u : 0xff000000u) ||
            edge.pixels[x + 8] != 0xff456789u)
            throw std::runtime_error("monitor gap leaked into the output");
    }
}
} // namespace

int main(int argc, char** argv) try {
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) &&
        !AreDpiAwarenessContextsEqual(GetThreadDpiAwarenessContext(), DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
        throw std::runtime_error("PerMonitorV2");
    std::cout << "In-memory shared surface\n";
    sharedSurface();
    if (argc == 1) return 0;
    if (argc != 2 || std::string_view(argv[1]) != "--desktop") return 2;
    std::vector<snap::Rect> monitors;
    if (!EnumDisplayMonitors(nullptr, nullptr, monitor, reinterpret_cast<LPARAM>(&monitors)))
        throw std::runtime_error("monitor enumeration");
    auto crop = seam(monitors);
    if (!crop.valid()) {
        std::cerr << "Requires two adjacent displays\n";
        return 77;
    }
    std::cout << "Physical desktop\n";
    snap::Desktop desktop;
    {
        Card card(crop);
        card.present(crop);
        desktop = snap::freeze();
    }
    verify(desktop, crop);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
