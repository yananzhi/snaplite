#pragma once
#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace snap {
struct Point {
    int x{}, y{};
    Point operator+(Point b) const { return {x + b.x, y + b.y}; }
    Point operator-(Point b) const { return {x - b.x, y - b.y}; }
    bool operator==(const Point&) const = default;
};

struct Rect {
    int l{}, t{}, r{}, b{};
    static Rect between(Point a, Point z) {
        return {std::min(a.x,z.x), std::min(a.y,z.y), std::max(a.x,z.x), std::max(a.y,z.y)};
    }
    bool valid() const {
        return l < r && t < b && int64_t(r)-l <= INT32_MAX && int64_t(b)-t <= INT32_MAX;
    }
    int w() const { return valid() ? r-l : 0; }
    int h() const { return valid() ? b-t : 0; }
    bool has(Point p) const { return l<=p.x && p.x<r && t<=p.y && p.y<b; }
    Rect clip(Rect o) const {
        return {std::max(l,o.l), std::max(t,o.t), std::min(r,o.r), std::min(b,o.b)};
    }
    Point origin() const { return {l,t}; }
    Rect moved(Point p) const { return {l+p.x,t+p.y,r+p.x,b+p.y}; }
    bool operator==(const Rect&) const = default;
};
inline size_t pixelCount(int w,int h) {
    if (w<=0 || h<=0 || int64_t(w)*h>64'000'000) throw std::length_error("unsupported image size");
    return size_t(w)*h;
}
struct Image {
    int width{},height{};
    std::vector<uint32_t> pixels;
    Image() = default;
    Image(int w,int h): width(w), height(h), pixels(pixelCount(w,h),0xff000000u) {}
    Rect bounds() const { return {0,0,width,height}; }
    void paste(Rect crop, Rect monitor, const uint32_t* src, int pitch=0) {
        auto part=crop.clip(monitor);
        if(!part.valid()) return;
        if(crop.w()!=width || crop.h()!=height) throw std::invalid_argument("crop mismatch");
        if(!pitch) pitch=monitor.w();
        if(pitch<monitor.w()) throw std::invalid_argument("short row");
        for(int y=part.t;y<part.b;++y) {
            auto in=src+size_t(y-monitor.t)*pitch+(part.l-monitor.l);
            auto dst=pixels.data()+size_t(y-crop.t)*width+(part.l-crop.l);
            std::transform(in,in+part.w(),dst,[](uint32_t p){ return p|0xff000000u; });
        }
    }
};
}
