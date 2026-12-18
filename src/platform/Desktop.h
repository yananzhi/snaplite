#pragma once
#include "core/RectPx.h"
#include <windows.h>
#include <memory>

namespace snap {
inline RECT native(Rect r) { return {r.l,r.t,r.r,r.b}; }

class Surface {
    HBITMAP bitmap{};
    HGDIOBJ previous{};
public:
    HDC dc{};
    uint32_t* data{};
    Surface(int w, int h);
    ~Surface();
    Surface(const Surface&) = delete;
};
struct Screen {
    Rect area,work;
    std::shared_ptr<Surface> frozen;
    std::unique_ptr<Surface> shaded;
    Point offset{};
    int pitch{};
    const uint32_t* pixels() const { return frozen->data+size_t(offset.y)*pitch+offset.x; }
    HWND hwnd{};
    UINT dpi=96;
    int shade=45;
    int dip(int n) const { return MulDiv(n,dpi,96); }
    Screen(Rect bounds,Rect workspace):area(bounds),work(workspace){}
    HDC background();
};
using Desktop=std::vector<std::unique_ptr<Screen>>;
Desktop freeze();
Image extract(const Desktop& desktop,Rect crop);
}
