#include "app/Session.h"
#include "Painter.h"
#include <windowsx.h>
#include <array>
#include <string>

namespace snap {
namespace {
void fill(HDC dc,Rect r,COLORREF color) {
    RECT box=native(r);
    SetDCBrushColor(dc,color);
    FillRect(dc,&box,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}
void outline(HDC dc,Rect r,COLORREF color) {
    RECT box=native(r);
    SetDCBrushColor(dc,color);
    FrameRect(dc,&box,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}
void label(HDC dc,Rect r,const std::wstring& text,int size) {
    auto font=CreateFontW(-size,0,0,0,FW_MEDIUM,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,
                          CLEARTYPE_QUALITY,0,L"Microsoft YaHei UI");
    auto prev=SelectObject(dc,font);
    fill(dc,r,RGB(24,40,68));
    SetBkMode(dc,TRANSPARENT);
    SetTextColor(dc,RGB(255,255,255));
    auto box=native(r);
    DrawTextW(dc,text.c_str(),-1,&box,DT_CENTER|DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX);
    SelectObject(dc,prev);
    DeleteObject(font);
}
}

void Session::paint(Screen& s,HDC dc,Rect dirty) {
    if(!dirty.valid()) return;
    if(!scroll || scroll->screen!=&s) {
        compose(s,dc,dirty);
        return;
    }
    // Compose the backdrop, scaled image, annotations and size label together.
    // Never present the cleared viewport between two zoom or scroll positions.
    auto& view=*scroll;
    if(!view.backBuffer || view.bufferArea!=s.area) {
        view.backBuffer=std::make_unique<Surface>(s.area.w(),s.area.h());
        view.bufferArea=s.area;
    }
    auto buffer=view.backBuffer->dc;
    const auto state=SaveDC(buffer);
    IntersectClipRect(buffer,dirty.l,dirty.t,dirty.r,dirty.b);
    compose(s,buffer,dirty);
    RestoreDC(buffer,state);
    BitBlt(dc,dirty.l,dirty.t,dirty.w(),dirty.h(),buffer,dirty.l,dirty.t,SRCCOPY);
}

void Session::compose(Screen& s,HDC dc,Rect dirty) {
    if(!dirty.valid()) return;
    const auto size=[&](int n){return s.dip(n);};
    const auto accent=RGB(settings.borderColor>>16,(settings.borderColor>>8)&255,settings.borderColor&255);
    Point zero{-s.area.l,-s.area.t};
    auto all=s.area.moved(zero);
    auto box=region().moved(zero);
    auto active=scroll?box.clip(viewport().moved(zero)):box;
    auto inside=active.clip(all);
    if(scroll && &s!=scroll->screen) inside={};
    if(scroll) fill(dc,dirty,settings.theme==2?RGB(23,28,38):RGB(233,238,246));
    else {
        // Do not darken the selection. The original DIB stays immutable.
        int state=SaveDC(dc);
        if(inside.valid()) ExcludeClipRect(dc,inside.l,inside.t,inside.r,inside.b);
        BitBlt(dc,dirty.l,dirty.t,dirty.w(),dirty.h(),s.background(),dirty.l,dirty.t,SRCCOPY);
        RestoreDC(dc,state);
    }
    if(!crop.valid()) {
        if(!tracking || !s.area.has(cursor) || (!settings.magnifier && !settings.coordinates)) return;
        auto p=cursor+zero;
        int w=size(118),h=size(80),gap=size(18);
        int x=p.x+gap+w<all.r?p.x+gap:p.x-gap-w;
        int y=p.y+gap+h<all.b?p.y+gap:p.y-gap-h;
        int side=settings.magnifier?h-size(24):0;
        h=side+(settings.coordinates?size(24):0);
        fill(dc,{x,y,x+w,y+h},RGB(24,40,68));
        if(settings.magnifier) {
            SetStretchBltMode(dc,COLORONCOLOR);
            StretchBlt(dc,x,y,w,side,s.frozen->dc,s.offset.x+p.x-10,s.offset.y+p.y-5,21,11,SRCCOPY);
            outline(dc,{x+w/2-size(3),y+side/2-size(3),x+w/2+size(3),y+side/2+size(3)},accent);
        }
        if(settings.coordinates) label(dc,{x,y+side,x+w,y+h},std::to_wstring(cursor.x)+L", "+std::to_wstring(cursor.y),size(12));
        outline(dc,{x,y,x+w,y+h},RGB(104,123,155));
        return;
    }
    if(!inside.valid()) return;
    if(scroll) {
        int state=SaveDC(dc);
        IntersectClipRect(dc,inside.l,inside.t,inside.r,inside.b);
        auto& img=scroll->image;
        BITMAPINFO info{};
        auto& head=info.bmiHeader;
        head.biSize=sizeof(head);
        head.biWidth=img.width;
        head.biHeight=-img.height;
        head.biPlanes=1;
        head.biBitCount=32;
        SetStretchBltMode(dc,HALFTONE);
        SetBrushOrgEx(dc,0,0,nullptr);
        StretchDIBits(dc,box.l,box.t,box.w(),box.h(),0,0,img.width,img.height,img.pixels.data(),
                      &info,DIB_RGB_COLORS,SRCCOPY);
        RestoreDC(dc,state);
    } else {
        BitBlt(dc,inside.l,inside.t,inside.w(),inside.h(),s.frozen->dc,
               s.offset.x+inside.l,s.offset.y+inside.t,SRCCOPY);
    }
    auto clip=inside.clip(dirty);
    paintMarks(dc,clip,scroll?box.origin():zero,scroll?scroll->zoom:1.f,doc,
               draft?&*draft:nullptr,drag==Drag::Edit?selected:typing.slot,selected,
               {scroll?scroll->image.bounds():crop,scroll?&scroll->image:nullptr,scroll?nullptr:&screens});
    outline(dc,scroll?inside:box,accent);
    if(!scroll && drag==Drag::None && tool==Tool::Move) {
        int m=size(4),cx=(box.l+box.r)/2,cy=(box.t+box.b)/2;
        for(int x:{box.l,cx,box.r}) for(int y:{box.t,cy,box.b}) {
            if(x==cx && y==cy) continue;
            Rect grip{x-m,y-m,x+m+1,y+m+1};
            fill(dc,grip,RGB(255,255,255));
            outline(dc,grip,accent);
        }
    }
    if(settings.dimensions && &s==&primary()) {
        auto dim=scroll?scroll->image.bounds():crop;
        auto text=std::to_wstring(dim.w())+L" × "+std::to_wstring(dim.h());
        if(scroll) text+=L"   "+std::to_wstring(int(scroll->zoom*100))+L"%   滚轮浏览 · Ctrl + 滚轮缩放";
        int width=size(scroll?375:120),height=size(23);
        int x=std::clamp(inside.l,0,std::max(0,all.r-width));
        int y=inside.t-height-size(8);
        if(y<0) y=std::min(inside.b+size(7),all.b-height);
        label(dc,{x,y,x+width,y+height},text,size(12));
    }
}
Session::~Session() {
    ending=true;
    endText(false);
    bar.hide();
    for(auto& s:screens) if(s->hwnd) DestroyWindow(s->hwnd);
}

void Session::open(bool visible) {
    WNDCLASSW wc{};
    wc.style=CS_DBLCLKS;
    wc.hInstance=GetModuleHandleW(nullptr);
    wc.hCursor=LoadCursorW(nullptr,IDC_CROSS);
    wc.lpszClassName=L"LightSnap.Overlay";
    wc.lpfnWndProc=dispatch;
    if(!RegisterClassW(&wc)) throw std::runtime_error("overlay class");
    world=screens.front()->area;
    POINT mouse{};
    GetCursorPos(&mouse);
    cursor={mouse.x,mouse.y};
    for(auto& s:screens) {
        auto a=s->area;
        s->shade=settings.shade;
        world={std::min(world.l,a.l),std::min(world.t,a.t),std::max(world.r,a.r),std::max(world.b,a.b)};
        s->hwnd=CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW,wc.lpszClassName,L"SnapLite",WS_POPUP|WS_CLIPCHILDREN,
            a.l,a.t,a.w(),a.h(),nullptr,nullptr,wc.hInstance,this);
        if(!s->hwnd) throw std::runtime_error("overlay window");
        s->dpi=GetDpiForWindow(s->hwnd);
        if(!owner || a.has(cursor)) owner=s->hwnd;
    }
    if(visible) show(true);
}

void Session::activateWindow() {
    if(modal) return;
    SetForegroundWindow(owner);
    SetFocus(typing.field?typing.field:owner);
}

void Session::show(bool visible) {
    if(visible && (layoutChanged || ending)) return;
    if(!visible) bar.hide();
    for(auto& s:screens) {
        ShowWindow(s->hwnd,visible?SW_SHOWNOACTIVATE:SW_HIDE);
        if(visible) UpdateWindow(s->hwnd);
    }
    if(visible) {
        SetForegroundWindow(owner);
        SetFocus(owner);
    }
}

LRESULT CALLBACK Session::dispatch(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    if(msg==WM_NCCREATE)
        SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(
            reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
    auto app=reinterpret_cast<Session*>(GetWindowLongPtrW(w,GWLP_USERDATA));
    if(app) {
        try { return app->message(w,msg,wp,lp); }
        catch(...) { PostQuitMessage(1); return 0; }
    }
    return DefWindowProcW(w,msg,wp,lp);
}

LRESULT Session::message(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    auto it=std::find_if(screens.begin(),screens.end(),[w](auto& s){return s->hwnd==w;});
    if(it==screens.end()) return DefWindowProcW(w,msg,wp,lp);
    auto& s=**it;
    Point p={GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
    if(msg!=WM_MOUSEWHEEL) p=p+s.area.origin();
    switch(msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        auto dc=BeginPaint(w,&ps);
        auto r=ps.rcPaint;
        try { paint(s,dc,{r.left,r.top,r.right,r.bottom}); }
        catch(...) {
            EndPaint(w,&ps);
            throw;
        }
        EndPaint(w,&ps);
        return 0;
    }
    case WM_ERASEBKGND: return TRUE;
    case WM_MOUSEACTIVATE: return MA_ACTIVATE;
    case WM_DISPLAYCHANGE:
        // Let live capture handle interruption before closing any overlays.
        // WM_QUIT here would also cancel the DLL's nested preview loop.
        if(!layoutChanged) {
            layoutChanged=true;
            if(!modal) PostMessageW(owner,WM_APP+43,0,0);
        }
        return 0;
    case WM_APP+43:
        if(layoutChanged) recoverImage();
        return 0;
    case WM_APP+44:
        if(typing.field && reinterpret_cast<HWND>(lp)==typing.field) endText(wp!=0);
        return 0;
    case WM_CTLCOLOREDIT:
        if(typing.field && reinterpret_cast<HWND>(lp)==typing.field) {
            auto dc=reinterpret_cast<HDC>(wp);
            auto rgb=typing.style.rgb;
            SetTextColor(dc,RGB(rgb>>16,(rgb>>8)&255,rgb&255));
            auto bg=(((rgb>>16)*3+((rgb>>8)&255)*6+(rgb&255))>1540)?RGB(27,38,60):RGB(255,255,255);
            SetBkColor(dc,bg);
            SetDCBrushColor(dc,bg);
            return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
        }
        break;
    case WM_CLOSE:
        if(!modal && typing.field) endText(true);
        if(!modal && confirm()) PostQuitMessage(0);
        return 0;
    }
    if(modal || layoutChanged) return DefWindowProcW(w,msg,wp,lp);
    switch(msg) {
    case WM_LBUTTONDBLCLK: {
        if(typing.field) return 0;
        if((tool==Tool::Move || tool==Tool::Select) && region().has(p)) {
            int index=doc.hit(logical(p),s.dip(4)/(scroll?scroll->zoom:1.f));
            if(index>=0 && doc.items[index]->kind==Tool::Text) {
                startText(s,p,index);
                return 0;
            }
        }
        if(tool==Tool::Move && region().has(p)) return command(CmdDone),0;
        [[fallthrough]];
    }
    case WM_LBUTTONDOWN:
        if(!(wp&MK_CONTROL)) triggerCtrl=false;
        if(typing.field) { endText(true); return 0; }
        owner=w;
        SetFocus(w);
        begin(s,p);
        return 0;
    case WM_MOUSEMOVE:
        if(drag==Drag::None && !crop.valid()) {
            auto invalidateLoupe=[&](Point at) {
                auto size=s.dip(160);
                auto center=at-s.area.origin();
                RECT r{center.x-size,center.y-size,center.x+size,center.y+size};
                InvalidateRect(w,&r,FALSE);
            };
            invalidateLoupe(cursor);
            invalidateLoupe(p);
            if(!tracking) {
                TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,w};
                TrackMouseEvent(&track);
                tracking=true;
            }
        }
        move(p,(wp&MK_SHIFT)!=0);
        return 0;
    case WM_MOUSELEAVE:
        tracking=false;
        InvalidateRect(w,nullptr,FALSE);
        return 0;
    case WM_LBUTTONUP:
        if(drag==Drag::Choose && !triggerCtrl && (wp&MK_CONTROL)) preferEditor=true;
        finish(p,(wp&MK_SHIFT)!=0);
        return 0;
    case WM_RBUTTONUP: escape(); return 0;
    case WM_CAPTURECHANGED: cancel(); return 0;
    case WM_COMMAND:
        if(typing.field && reinterpret_cast<HWND>(lp)==typing.field) {
            if(HIWORD(wp)==EN_CHANGE && typing.font) sizeTextBox(false);
        } else if(LOWORD(wp)>=CmdMove && LOWORD(wp)<=CmdSaveAs) command(LOWORD(wp));
        return 0;
    case WM_KEYDOWN: key(int(wp)); return 0;
    case WM_KEYUP: case WM_SYSKEYUP:
        if(wp==VK_CONTROL) triggerCtrl=false;
        break;
    case WM_MOUSEWHEEL:
        if(typing.field) endText(true);
        if(scroll && drag==Drag::None) {
            auto d=GET_WHEEL_DELTA_WPARAM(wp);
            if(GET_KEYSTATE_WPARAM(wp)&MK_CONTROL) zoom(d,p);
            else { scroll->offset.y+=s.dip(d); zoom(0,p); }
            refresh();
        }
        return 0;
    case WM_SETCURSOR: {
        POINT at{};
        GetCursorPos(&at);
        Point here{at.x,at.y};
        auto which=IDC_CROSS;
        if(tool==Tool::Move) {
            if(region().has(here)) which=IDC_SIZEALL;
            switch(handle(here,s.dip(6))) {
            case 1: case 2: which=IDC_SIZEWE; break;
            case 4: case 8: which=IDC_SIZENS; break;
            case 5: case 10: which=IDC_SIZENWSE; break;
            case 6: case 9: which=IDC_SIZENESW; break;
            }
        } else if(tool==Tool::Select) which=IDC_ARROW;
        else if(tool==Tool::Text && region().has(here)) which=IDC_IBEAM;
        SetCursor(LoadCursorW(nullptr,which));
        return TRUE;
    }
    }
    return DefWindowProcW(w,msg,wp,lp);
}
}
