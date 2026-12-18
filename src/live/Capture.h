#pragma once

#include "record/Recorder.h"
#include <windows.h>

namespace snap::live {
int64_t timeMs();

// All coordinates and DIB dimensions are physical pixels, including negative origins.
class Surface {
    HDC dc_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ old_ = nullptr;
public:
    const record::Dimensions size;
    uint32_t* bits = nullptr;
    explicit Surface(record::Dimensions dimensions);
    ~Surface();
    Surface(const Surface&) = delete;
    Surface& operator=(const Surface&) = delete;
    HDC dc() const { return dc_; }
    size_t count() const { return size_t(size.width) * size.height; }
};

class FrameSource {
public:
    virtual ~FrameSource() = default;
    virtual bool read(Surface& output, int64_t& capturedMs) = 0;
    static std::unique_ptr<FrameSource> open(const RECT& area, bool mouse);
};

class Capture {
    RECT region_;
    Surface raw_;
    std::unique_ptr<Surface> scaled_;
    std::unique_ptr<FrameSource> source_;
    int64_t deadline_ = 0;
    int64_t captured_ = -1;
    bool pending_ = false;
public:
    Capture(RECT region, record::Dimensions target);
    const Surface* grab(bool drawCursor);
    bool pending() const { return pending_; }
    int64_t timestamp() const { return captured_; }
};

} // namespace snap::live
