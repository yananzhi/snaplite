#include "Session.h"
#include "core/SelectionRect.h"
#include <utility>

namespace snap {
Screen& Session::primary() {
    if(scroll) return *scroll->screen;
    auto best=screens.front().get();
    int64_t area=0;
    for(auto& s:screens) {
        auto part=crop.clip(s->area);
        auto a=int64_t(part.w())*part.h();
        if(a>area){ area=a; best=s.get(); }
    }
    return *best;
}

Rect Session::viewport() const {
    auto& s=*scroll->screen;
    auto m=s.dip(32);
    return {s.work.l+m,s.work.t+m,s.work.r-m,s.work.b-s.dip(100)};
}

Rect Session::region() const {
    if(!scroll) return crop;
    auto& view=*scroll;
    auto a=view.offset;
    return {a.x,a.y,a.x+int(std::round(view.image.width*view.zoom)),
            a.y+int(std::round(view.image.height*view.zoom))};
}

Point Session::logical(Point p) const {
    if(!scroll) return p;
    auto d=p-scroll->offset;
    return {int(std::round(d.x/scroll->zoom)),int(std::round(d.y/scroll->zoom))};
}

void Session::zoom(int delta,Point p) {
    auto& v=*scroll;
    auto anchor=logical(p);
    if(delta) {
        v.zoom=std::clamp(v.zoom*(delta>0?1.25f:.8f),.025f,4.f);
        v.offset=p-Point{int(anchor.x*v.zoom),int(anchor.y*v.zoom)};
    }
    auto available=viewport();
    auto fit=[](int value,int size,int lo,int hi) {
        return size<=hi-lo ? (hi+lo-size)/2 : std::clamp(value,hi-size,lo);
    };
    auto r=region();
    v.offset={fit(r.l,r.w(),available.l,available.r),fit(r.t,r.h(),available.t,available.b)};
}

int Session::handle(Point p,int size) const {
    if(scroll || !crop.valid()) return 0;
    int x=(crop.l+crop.r)/2,y=(crop.t+crop.b)/2;
    auto closeTo=[=](int a,int b){return std::abs(a-b)<=size;};
    int h=closeTo(p.x,crop.l)?1:closeTo(p.x,crop.r)?2:0;
    int v=closeTo(p.y,crop.t)?4:closeTo(p.y,crop.b)?8:0;
    return (h && v) || (h && closeTo(p.y,y)) || (v && closeTo(p.x,x)) ? h|v : 0;
}

void Session::begin(Screen& s,Point p) {
    if(drag!=Drag::None) return;
    start=p;
    before=crop;
    preferEditor=false;
    edges=handle(p,s.dip(6));
    bool inside=scroll?region().clip(viewport()).has(p):crop.has(p);
    selected=-1;
    if(edges && tool==Tool::Move) drag=Drag::Resize;
    else if(!inside && !scroll) {
        if(!confirm()) return;
        drag=Drag::Choose;
        crop={};
    } else if(!inside) return;
    else if(tool==Tool::Text) {
        auto slot=doc.hit(logical(p),s.dip(4)/(scroll?scroll->zoom:1.f));
        if(slot>=0 && doc.items[slot]->kind!=Tool::Text) slot=-1;
        return startText(s,p,slot);
    } else if(tool==Tool::Select) {
        auto at=logical(p);
        selected=doc.hit(at,s.dip(4)/(scroll?scroll->zoom:1.f));
        if(selected<0) { refresh(); return; }
        draft=*doc.items[selected];
        drag=Drag::Edit;
    } else if(tool!=Tool::Move) {
        draft=Mark{tool,style,{logical(p)}};
        drag=Drag::Draw;
    } else if(scroll) {
        scroll->saved=scroll->offset;
        drag=Drag::Pan;
    } else drag=Drag::Move;
    SetCapture(s.hwnd);
    if(!scroll) bar.hide();
    refresh();
    move(p,false);
}

void Session::move(Point p,bool shift) {
    cursor=p;
    Point d=p-start;
    auto screenAt=[this](Point point) {
        for(const auto& screen:screens) if(screen->area.has(point)) return screen->area;
        return Rect{};
    };
    switch(drag) {
    case Drag::None: return;
    case Drag::Choose: crop=chooseRect(start,p,screenAt(start),screenAt(p)); break;
    case Drag::Resize:
        crop=resizeRect(before,edges,start,p,screenAt(p));
        break;
    case Drag::Move:
        d.x=std::clamp(d.x,world.l-before.l,world.r-before.r);
        d.y=std::clamp(d.y,world.t-before.t,world.b-before.b);
        crop=before.moved(d);
        break;
    case Drag::Draw: draft->extend(logical(p),shift); break;
    case Drag::Edit:
        draft=*doc.items[selected];
        draft->move(logical(p)-logical(start));
        break;
    case Drag::Pan:
        scroll->offset=scroll->saved+d;
        zoom(0,p);
        break;
    }
    if(drag==Drag::Draw || drag==Drag::Edit) {
        for(const auto& s:screens) {
            auto dirty=region().clip(s->area);
            if(scroll) dirty=dirty.clip(viewport());
            if(!dirty.valid()) continue;
            RECT local=native(dirty.moved(Point{}-s->area.origin()));
            InvalidateRect(s->hwnd,&local,FALSE);
        }
    } else refresh();
}

void Session::finish(Point p,bool shift) {
    if(drag==Drag::None) return;
    move(p,shift);
    auto action=std::exchange(drag,Drag::None);
    ReleaseCapture();
    bool chosen=action==Drag::Choose && crop.valid();
    if(!crop.valid()) crop=before;
    else if(action==Drag::Choose) {
        doc={};
        pending={};
        tool=Tool::Move;
    }
    if(draft && (action==Drag::Draw || p!=start)) doc.put(std::move(*draft),selected);
    draft.reset();
    if(chosen) {
        int mode=std::exchange(quick,0);
        if(!mode && !forceEdit && !preferEditor &&
           (triggerCtrl || GetKeyState(VK_CONTROL)>=0)) mode=CmdDone;
        forceEdit=true;
        if(mode) {
            PostMessageW(owner,WM_COMMAND,mode,0);
            return;
        }
    }
    refresh();
}

void Session::cancel() {
    if(drag==Drag::None) return;
    if(drag==Drag::Pan) scroll->offset=scroll->saved;
    drag=Drag::None;
    crop=before;
    draft.reset();
    ReleaseCapture();
    refresh();
}

bool Session::confirm() {
    return (doc.items.empty() && !scroll) || MessageBoxW(owner,L"放弃当前编辑内容？",
        L"SnapLite",MB_YESNO|MB_DEFBUTTON2|MB_TOPMOST|MB_ICONQUESTION)==IDYES;
}

void Session::escape() {
    if(typing.field) return endText(false);
    if(drag!=Drag::None) return cancel();
    if(tool!=Tool::Move) {
        tool=Tool::Move;
        selected=-1;
    } else if(!crop.valid()) PostQuitMessage(0);
    else if(!confirm()) return;
    else if(scroll) {
        doc=std::move(scroll->original);
        scroll.reset();
    } else {
        crop={};
        doc={};
    }
    refresh();
}
}
