#include "Capture.h"
#include <stdexcept>

namespace snap::live {
int64_t timeMs() {
    LARGE_INTEGER frequency, ticks;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&ticks);
    return ticks.QuadPart / frequency.QuadPart * 1000 +
        ticks.QuadPart % frequency.QuadPart * 1000 / frequency.QuadPart;
}

Surface::Surface(record::Dimensions dimensions) : size(dimensions) {
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = size.width;
    info.bmiHeader.biHeight = -size.height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    dc_ = CreateCompatibleDC(nullptr);
    if (dc_) {
        void* pixels = nullptr;
        bitmap_ = CreateDIBSection(dc_, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        bits = static_cast<uint32_t*>(pixels);
        if (bitmap_) old_ = SelectObject(dc_, bitmap_);
    }
    if (!old_ || old_ == HGDI_ERROR) {
        if (bitmap_) DeleteObject(bitmap_);
        if (dc_) DeleteDC(dc_);
        throw std::runtime_error("DIB allocation failed");
    }
}

Surface::~Surface() {
    SelectObject(dc_, old_);
    DeleteObject(bitmap_);
    DeleteDC(dc_);
}

Capture::Capture(RECT region, record::Dimensions target)
    : region_(region), raw_({int(region.right - region.left), int(region.bottom - region.top)}) {
    if (raw_.size.width != target.width || raw_.size.height != target.height) {
        scaled_ = std::make_unique<Surface>(target);
        SetStretchBltMode(scaled_->dc(), HALFTONE);
        SetBrushOrgEx(scaled_->dc(), 0, 0, nullptr);
    }
}

const Surface* Capture::grab(bool drawCursor) {
    pending_ = false;
    HDESK input = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!input) return nullptr;
    CloseDesktop(input);
    Surface& output = scaled_ ? *scaled_ : raw_;
    if (!source_) {
        source_ = FrameSource::open(region_, drawCursor);
        deadline_ = timeMs() + 2000;
    }
    try {
        if (!source_->read(raw_, captured_)) {
            if (captured_ >= 0) return &output;
            pending_ = timeMs() < deadline_;
            return nullptr;
        }
    } catch (...) {
        return nullptr;
    }
    if (scaled_ && !StretchBlt(output.dc(), 0, 0, output.size.width, output.size.height,
                               raw_.dc(), 0, 0, raw_.size.width, raw_.size.height, SRCCOPY)) return nullptr;
    if (!GdiFlush()) return nullptr;
    for (size_t i = 0; i < output.count(); ++i) output.bits[i] |= 0xff000000u;
    return &output;
}

} // namespace snap::live
