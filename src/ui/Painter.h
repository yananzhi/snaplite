#pragma once
#include "core/Document.h"
#include "platform/Desktop.h"

namespace snap {
// Samples stay in document coordinates across display seams, zoom and export tiles.
struct MosaicSource {
    Rect bounds;
    const Image* image{};
    const Desktop* screens{};
};
void measureText(Mark& mark);
// origin is where image coordinate (0,0) appears in the target DC.
void paintMarks(HDC dc, Rect clip, Point origin, float zoom, const Document& doc,
                const Mark* draft=nullptr, int replacing=-1, int selected=-1, MosaicSource source={});
void flatten(Image& image, Point imageOrigin, const Document& doc, MosaicSource source={});
}
