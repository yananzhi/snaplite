#include "live/Capture.h"
#include <stdexcept>

// Read only the synthetic client surface in the test process.
namespace snap::live {
namespace {
class FixtureSource final : public FrameSource {
    HWND window_;
public:
    explicit FixtureSource(HWND window) : window_(window) {}
    bool read(Surface& output, int64_t& capturedMs) override {
        HDC dc = GetDC(window_);
        if (!dc) throw std::runtime_error("Fixture DC");
        BOOL copied = BitBlt(output.dc(), 0, 0, output.size.width, output.size.height, dc, 0, 0, SRCCOPY);
        ReleaseDC(window_, dc);
        if (!copied) throw std::runtime_error("Fixture blit");
        capturedMs = timeMs();
        return true;
    }
};
}

std::unique_ptr<FrameSource> FrameSource::open(const RECT&, bool) {
    HWND window{};
    EnumThreadWindows(GetCurrentThreadId(), [](HWND candidate, LPARAM param) -> BOOL {
        wchar_t name[64]{};
        GetClassNameW(candidate, name, 64);
        if (wcscmp(name, L"LightSnap.Test.Motion") && wcscmp(name, L"LightSnap.Test.Page")) return TRUE;
        *reinterpret_cast<HWND*>(param) = candidate;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&window));
    if (!window) throw std::runtime_error("Missing fixture");
    return std::make_unique<FixtureSource>(window);
}
} // namespace snap::live
