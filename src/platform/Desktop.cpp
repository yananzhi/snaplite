#include "Desktop.h"
#include <exception>

namespace snap {
Surface::Surface(int w,int h) {
    pixelCount(w,h);
    BITMAPINFO info{};
    auto& head=info.bmiHeader;
    head.biSize=sizeof(head);
    head.biWidth=w;
    head.biHeight=-h;
    head.biPlanes=1;
    head.biBitCount=32;
    dc=CreateCompatibleDC(nullptr);
    if(dc) bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,reinterpret_cast<void**>(&data),nullptr,0);
    if(bitmap) previous=SelectObject(dc,bitmap);
    if(!previous) {
        if(bitmap) DeleteObject(bitmap);
        if(dc) DeleteDC(dc);
        throw std::runtime_error("DIB allocation");
    }
}
Surface::~Surface() {
    SelectObject(dc,previous);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

HDC Screen::background() {
    if(shaded) return shaded->dc;
    int w=area.w(), h=area.h();
    shaded=std::make_unique<Surface>(w,h);
    const auto a=unsigned(256*std::clamp(shade,0,90)/100);
    const auto light=256-a;
    for(int y=0;y<h;++y) {
        auto row=pixels()+size_t(y)*pitch;
        auto out=shaded->data+size_t(y)*w;
        for(int x=0;x<w;++x) {
            auto v=row[x];
            auto rb=(((v&0xff00ffu)*light+0x170033u*a)>>8);
            auto green=((v&0xff00u)*light+0x2000u*a)>>8;
            out[x]=(rb&0xff00ffu)|(green&0xff00u);
        }
    }
    return shaded->dc;
}

namespace {
std::shared_ptr<Surface> readRect(HDC desktop,Rect area) {
    auto surface=std::make_shared<Surface>(area.w(),area.h());
#ifdef SNAP_TEST_DESKTOP
    (void)desktop;
    if(!PatBlt(surface->dc,0,0,area.w(),area.h(),WHITENESS))
#else
    if(!BitBlt(surface->dc,0,0,area.w(),area.h(),desktop,area.l,area.t,SRCCOPY|CAPTUREBLT))
#endif
        return {};
    return surface;
}
struct Capture {
    Desktop screens;
    HDC desktop=GetDC(nullptr);
    ~Capture(){ if(desktop) ReleaseDC(nullptr,desktop); }
};
BOOL CALLBACK captureMonitor(HMONITOR monitor,HDC,LPRECT,LPARAM ctx) {
    MONITORINFO info{sizeof(MONITORINFO)};
    if(!GetMonitorInfoW(monitor,&info)) return FALSE;
    auto rect=[](RECT r){return Rect{r.left,r.top,r.right,r.bottom};};
    auto& capture=*reinterpret_cast<Capture*>(ctx);
    try {
        capture.screens.emplace_back(std::make_unique<Screen>(
            rect(info.rcMonitor), rect(info.rcWork)));
        return TRUE;
    } catch(...) { return FALSE; }
}
}
Desktop freeze() {
    Capture capture;
    if(!capture.desktop || !EnumDisplayMonitors(nullptr,nullptr,captureMonitor,
        reinterpret_cast<LPARAM>(&capture)) || capture.screens.empty())
        throw std::runtime_error("desktop capture");
    auto bounds=capture.screens.front()->area;
    int64_t pixels=0;
    for(auto& s:capture.screens) {
        auto a=s->area;
        pixels+=int64_t(a.w())*a.h();
        bounds={std::min(bounds.l,a.l),std::min(bounds.t,a.t),std::max(bounds.r,a.r),std::max(bounds.b,a.b)};
    }
    // One desktop read avoids a second GPU synchronization. Keep separate
    // reads for sparse layouts and drivers that reject a spanning blit.
    std::shared_ptr<Surface> shared;
    if(capture.screens.size()>1 && bounds.valid() &&
       int64_t(bounds.w())*bounds.h()<=std::min<int64_t>(24'000'000,pixels*5/4))
        shared=readRect(capture.desktop,bounds);
    for(auto& s:capture.screens) {
        s->frozen=shared?shared:readRect(capture.desktop,s->area);
        if(!s->frozen) throw std::runtime_error("desktop blit");
        s->pitch=shared?bounds.w():s->area.w();
        if(shared) s->offset=s->area.origin()-bounds.origin();
    }
    if(!GdiFlush()) throw std::runtime_error("desktop synchronization");
    return std::move(capture.screens);
}

Image extract(const Desktop& desktop,Rect crop) {
    Image result(crop.w(),crop.h());
    for(auto& s: desktop) result.paste(crop,s->area,s->pixels(),s->pitch);
    return result;
}
}
