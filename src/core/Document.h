#pragma once
#include "RectPx.h"
#include <cmath>
#include <deque>
#include <memory>
#include <numbers>
#include <string>

namespace snap {
enum class Tool { Move, Box, Oval, Arrow, Pen, Select, Text, Mosaic };
struct Style {
    uint32_t rgb=0xef4148;
    int width=4;
    int fontSize=32;
    std::wstring font=L"Microsoft YaHei UI";
    bool bold=false,background=false;
};
struct Mark {
    Tool kind;
    Style style;
    std::vector<Point> pts;
    std::wstring text;
    void extend(Point p,bool shift) {
        if(kind==Tool::Pen) {
            if(p!=pts.back()) pts.push_back(p);
            return;
        }
        if(shift) {
            auto d=p-pts.front();
            if(kind==Tool::Arrow) {
                constexpr double step=std::numbers::pi/4;
                double a=std::round(std::atan2(d.y,d.x)/step)*step;
                double len=std::hypot(d.x,d.y);
                p=pts.front()+Point{int(std::round(len*std::cos(a))),int(std::round(len*std::sin(a)))};
            } else {
                int m=std::min(std::abs(d.x),std::abs(d.y));
                p=pts.front()+Point{d.x<0?-m:m,d.y<0?-m:m};
            }
        }
        pts.resize(2);
        pts.back()=p;
    }
    bool valid() const {
        if(pts.empty()) return false;
        if(kind==Tool::Text) return text.find_first_not_of(L" \t\r\n")!=std::wstring::npos && bounds().valid();
        if(kind==Tool::Pen) return true;
        if(kind==Tool::Arrow) return pts.front()!=pts.back();
        return Rect::between(pts.front(),pts.back()).valid();
    }
    Rect bounds() const {
        auto a=pts.front(),b=a;
        for(auto p:pts) {
            a.x=std::min(a.x,p.x); a.y=std::min(a.y,p.y);
            b.x=std::max(b.x,p.x); b.y=std::max(b.y,p.y);
        }
        return {a.x,a.y,b.x,b.y};
    }
    void move(Point d) { for(auto& p:pts) p=p+d; }
    bool hit(Point p,double gap) const {
        gap=std::max(gap,style.width/2.);
        auto r=bounds();
        if(p.x<r.l-gap || p.x>r.r+gap || p.y<r.t-gap || p.y>r.b+gap) return false;
        if(kind==Tool::Text || kind==Tool::Mosaic) return true;
        if(kind==Tool::Box)
            return std::min({p.x-r.l,r.r-p.x,p.y-r.t,r.b-p.y})<=gap;
        if(kind==Tool::Oval) {
            double rx=(r.r-r.l)*.5,ry=(r.b-r.t)*.5;
            double distance=std::hypot((p.x-r.l-rx)/rx,(p.y-r.t-ry)/ry);
            return std::abs(distance-1)*std::min(rx,ry)<=gap;
        }
        for(size_t i=0;i<pts.size();++i) {
            auto a=pts[i],v=pts[i?i-1:0]-a,d=p-a;
            double len=double(v.x)*v.x+double(v.y)*v.y;
            double t=len?std::clamp((double(d.x)*v.x+double(d.y)*v.y)/len,0.,1.):0.;
            if(std::hypot(d.x-t*v.x,d.y-t*v.y)<=gap) return true;
        }
        return false;
    }
};

// Only the edited mark changes. History retains at most two versions per change.
class Document {
    using Item=std::shared_ptr<const Mark>;
    struct Edit {
        int slot;
        Item before,after;
        size_t bytes() const {
            auto size=[](const Item& item) {
                return item?sizeof(Mark)+item->pts.size()*sizeof(Point)+item->text.size()*sizeof(wchar_t):0;
            };
            return sizeof(Edit)+size(before)+size(after);
        }
    };
    std::deque<Edit> past,future;
    size_t cost=0;
    void apply(const Edit& e,bool forward) {
        auto& item=forward?e.after:e.before;
        auto& old=forward?e.before:e.after;
        if(!item) items.erase(items.begin()+e.slot);
        else if(!old) items.insert(items.begin()+e.slot,item);
        else items[e.slot]=item;
    }
    void commit(Edit e) {
        apply(e,true);
        future.clear();
        past.push_back(e);
        cost+=e.bytes();
        while(past.size()>200 || cost>16u*1024*1024) {
            cost-=past.front().bytes();
            past.pop_front();
        }
    }
public:
    std::vector<Item> items;
    bool undoable() const { return !past.empty(); }
    bool redoable() const { return !future.empty(); }
    void undo() {
        if(!undoable()) return;
        future.push_back(past.back()); apply(past.back(),false);
        cost-=past.back().bytes(); past.pop_back();
    }
    void redo() {
        if(!redoable()) return;
        past.push_back(future.back()); apply(future.back(),true);
        cost+=future.back().bytes(); future.pop_back();
    }
    void put(Mark m,int slot=-1) {
        if(!m.valid()) return;
        commit({slot<0?int(items.size()):slot,slot<0?nullptr:items.at(slot),std::make_shared<Mark>(std::move(m))});
    }
    void remove(int slot) { commit({slot,items.at(slot),nullptr}); }
    int hit(Point p,double gap) const {
        for(int i=int(items.size())-1;i>=0;--i) if(items[i]->hit(p,gap)) return i;
        return -1;
    }
};
}
