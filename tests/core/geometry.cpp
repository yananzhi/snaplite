#include "core/RectPx.h"
#include "core/SelectionRect.h"
#include <iostream>
using namespace snap;
#define CHECK(...) if (!(__VA_ARGS__)) { std::cerr<<__LINE__<<": "<<#__VA_ARGS__<<'\n'; return 1; }
int main(){
    constexpr Rect primary{0,0,3840,2160}, left{-1920,-360,0,720};
    for(int x:{120,1080}) for(int y:{200,740}) {
        CHECK(Rect::between({x,y},{1200-x,940-y}) == Rect{120,200,1080,740});
        CHECK(chooseRect({x,y},{1200-x,940-y},primary,primary) == Rect{120,200,1080,740});
    }
    for(Rect screen:{primary,left}) {
        const Point last{screen.r-1,screen.b-1};
        for(int x:{screen.l,last.x}) for(int y:{screen.t,last.y}) {
            Point from{x,y}, to{screen.l+last.x-x,screen.t+last.y-y};
            CHECK(chooseRect(from,to,screen,screen)==screen);
            CHECK(!chooseRect(from,from,screen,screen).valid());
            CHECK(!chooseRect(from,{x,to.y},screen,screen).valid());
            CHECK(!chooseRect(from,{to.x,y},screen,screen).valid());
        }
        CHECK(resizeRect(screen,10,last,last,screen)==screen);
        const auto inward=resizeRect(screen,10,last,{last.x-20,last.y},screen);
        CHECK(inward==Rect{screen.l,screen.t,last.x-20,screen.b});
        CHECK(resizeRect(inward,2,{inward.r,last.y},last,screen)==screen);
        CHECK(resizeRect(screen,5,screen.origin(),{screen.l+30,screen.t+40},screen)==
              Rect{screen.l+30,screen.t+40,screen.r,screen.b});
    }
    CHECK(chooseRect({15,20},{16,21},primary,primary)==Rect{15,20,16,21});
    CHECK(!Rect{INT_MIN,0,INT_MAX,30}.valid());
    for(auto c:{Point{0,9},Point{2,0},Point{-1,1},Point{INT_MAX,INT_MAX}}) {
        try { pixelCount(c.x,c.y); return 1; } catch(const std::length_error&) {}
    }
    CHECK(pixelCount(1,1)==1);
    Rect crop{3600,300,4080,700}, right{3840,145,6912,2065};
    CHECK(chooseRect({3600,300},{4080,700},primary,right)==crop);
    CHECK(chooseRect({4080,700},{3600,300},right,primary)==crop);
    CHECK(chooseRect({3600,300},{3840,700},primary,right)==Rect{3600,300,3840,700});
    CHECK(chooseRect({right.r-1,right.b-1},right.origin(),right,right)==right);
    auto part=crop.clip(right);
    CHECK(part.w()==240 && part.t-right.t==155 && part.h()==400 && crop.w()==480);
    Image i(4,2);
    uint32_t a[]{1,2,3,4}, b[]{5,6};
    i.paste({-2,-1,2,1},{-2,-1,0,1},a);
    i.paste({-2,-1,2,1},{0,0,2,1},b);
    CHECK(i.pixels==std::vector<uint32_t>{0xff000001,0xff000002,0xff000000,0xff000000,
        0xff000003,0xff000004,0xff000005,0xff000006});
    uint32_t desktop[]{1,2,7,8,3,4,9,10};
    i.paste({-2,-1,2,1},{0,-1,2,1},desktop+2,4);
    CHECK(i.pixels[3]==0xff000008 && i.pixels[6]==0xff000009 && i.pixels[7]==0xff00000a);
}
