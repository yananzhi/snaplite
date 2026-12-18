#pragma once
#include "RectPx.h"

namespace snap {
// Rectangles are half-open, but the last mouse pixel on a screen is still
// inside it. Only the high end of an actual drag may reach the outer edge.
inline Point dragBoundary(Point p, Point opposite, Rect screen) {
    if(screen.has(p)) {
        if(p.x>opposite.x && p.x==screen.r-1) p.x=screen.r;
        if(p.y>opposite.y && p.y==screen.b-1) p.y=screen.b;
    }
    return p;
}

inline Rect chooseRect(Point start, Point p, Rect firstScreen, Rect currentScreen) {
    return Rect::between(dragBoundary(start,p,firstScreen),dragBoundary(p,start,currentScreen));
}

inline Rect resizeRect(Rect original, int edges, Point start, Point p, Rect screen) {
    // Handles may be grabbed slightly inside the border. Keep the original
    // coordinate on each untouched axis, including on a click without a drag.
    if(start.x==p.x) edges&=~3;
    if(start.y==p.y) edges&=~12;
    Point fixed{edges&1?original.r:original.l,edges&4?original.b:original.t};
    auto moving=dragBoundary(p,fixed,screen);
    return Rect::between(fixed,{edges&3?moving.x:original.r,edges&12?moving.y:original.b});
}
}
