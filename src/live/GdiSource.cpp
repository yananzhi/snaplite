#include "Capture.h"
#include <stdexcept>

namespace snap::live {
namespace {
class GdiSource final : public FrameSource {
    RECT region_;
    HMONITOR monitor_;
    RECT bounds_{};
    bool cursor_;
    void cursor(HDC target) {
        CURSORINFO info{};
        info.cbSize = sizeof(info);
        ICONINFO icon{};
        if (!GetCursorInfo(&info) || !(info.flags & CURSOR_SHOWING) ||
            !PtInRect(&region_, info.ptScreenPos) || !GetIconInfo(info.hCursor, &icon)) return;
        DrawIconEx(target, info.ptScreenPos.x - region_.left - int(icon.xHotspot),
                   info.ptScreenPos.y - region_.top - int(icon.yHotspot), info.hCursor,
                   0, 0, 0, nullptr, DI_NORMAL);
        if (icon.hbmColor) DeleteObject(icon.hbmColor);
        if (icon.hbmMask) DeleteObject(icon.hbmMask);
    }
public:
    GdiSource(RECT region, bool mouse) : region_(region),
        monitor_(MonitorFromRect(&region, MONITOR_DEFAULTTONULL)), cursor_(mouse) {
        MONITORINFO info{sizeof(info)};
        RECT visible{};
        if (!GetMonitorInfoW(monitor_, &info) || !IntersectRect(&visible, &region, &info.rcMonitor) ||
            !EqualRect(&visible, &region)) throw std::runtime_error("Monitor unavailable");
        bounds_ = info.rcMonitor;
    }
    bool read(Surface& output, int64_t& capturedMs) override {
        MONITORINFO info{sizeof(info)};
        if (!GetMonitorInfoW(monitor_, &info) || !EqualRect(&bounds_, &info.rcMonitor))
            throw std::runtime_error("Monitor changed");
        HDC display = GetDC(nullptr);
        if (!display) throw std::runtime_error("Screen DC");
        const BOOL copied = BitBlt(output.dc(), 0, 0, output.size.width, output.size.height,
                                  display, region_.left, region_.top, SRCCOPY | CAPTUREBLT);
        ReleaseDC(nullptr, display);
        if (!copied) throw std::runtime_error("Screen blit");
        if (cursor_) cursor(output.dc());
        capturedMs = timeMs();
        return true;
    }
};
}

std::unique_ptr<FrameSource> FrameSource::open(const RECT& area, bool mouse) {
    return std::make_unique<GdiSource>(area, mouse);
}
} // namespace snap::live
