#include "ui/Painter.h"
#include <iostream>
#include <stdexcept>

namespace {
using namespace snap;

const Style red{0xef4148, 2};
const Style blue{0x2463eb, 8};

void require(bool ok, const char* description) {
    if (!ok) throw std::runtime_error(description);
}

uint32_t at(const Image& image, int x, int y) {
    return image.pixels.at(size_t(y) * image.width + x);
}

void shapes() {
    for (Tool tool : {Tool::Box, Tool::Oval}) {
        Mark forward{tool, blue, {{10, 20}}};
        Mark reverse{tool, blue, {{90, 60}}};
        forward.extend({90, 60}, false);
        reverse.extend({10, 20}, false);
        require(forward.valid() && reverse.bounds() == forward.bounds() &&
                forward.bounds() == Rect{10, 20, 90, 60}, "E01/E02 drag direction");
        require(forward.hit({50, 20}, 1) && forward.hit({90, 40}, 1) &&
                !forward.hit({50, 40}, 1), "E01/E02 hollow shape");
        require(forward.hit({10, 20}, 1) == (tool == Tool::Box), "E02 ellipse corner");
        for (int dx : {-80, 80}) for (int dy : {-40, 40}) {
            forward.extend({10 + dx, 20 + dy}, true);
            const auto bounds = forward.bounds();
            require(forward.valid() && bounds.w() == bounds.h() && forward.style.width == 8,
                    "E01/E02 equal axes and unchanged width");
        }
    }
    Document doc;
    doc.put({Tool::Oval, blue, {{-20, 4}, {20, 44}}});
    Image clipped(32, 48);
    flatten(clipped, {}, doc);
    require(at(clipped, 19, 24) == (0xff000000u | blue.rgb) &&
            at(clipped, 0, 24) == 0xff000000u && at(clipped, 31, 24) == 0xff000000u,
            "E02 clip without changing radii");
}

void arrows() {
    const Point center{48, 48};
    Document doc;
    doc.put({Tool::Arrow, red, {center, center}});
    require(doc.items.empty() && !doc.undoable(), "E03 zero-length arrow");
    for (int dx : {-1, 0, 1}) for (int dy : {-1, 0, 1}) {
        if (!dx && !dy) continue;
        for (int length : {4, 36}) {
            const Point tip = center + Point{dx * length, dy * length};
            Mark arrow{Tool::Arrow, red, {center}};
            arrow.extend(tip, false);
            require(arrow.valid() && arrow.pts.back() == tip, "E03 endpoint");
            Document layer;
            layer.put(arrow);
            Image result(96, 96);
            flatten(result, {}, layer);
            bool inkNearTip = false;
            for (int y = 0; y < 96; ++y) for (int x = 0; x < 96; ++x) {
                if (at(result, x, y) == 0xff000000u) continue;
                const double projection = (x + .5 - center.x) * dx + (y + .5 - center.y) * dy;
                require(projection >= -1 && projection <= (dx * dx + dy * dy) * length + 1,
                        "E03 arrow extends behind anchor or past tip");
                if (std::hypot(x + .5 - tip.x, y + .5 - tip.y) <= 2.) inkNearTip = true;
            }
            require(inkNearTip, "E03 missing arrow tip");
        }
    }
    Mark snapped{Tool::Arrow, blue, {center}};
    snapped.extend({81, 74}, true);
    auto delta = snapped.pts.back() - center;
    require(delta.x == delta.y && delta.x > 0, "E03 Shift diagonal");
}

void history() {
    Document doc;
    Mark draft{Tool::Pen, red, {{0, 12}}};
    for (int x = 1; x < 1000; ++x) draft.extend({x, 12}, false);
    require(doc.items.empty(), "E05 draft leaked");
    doc.put(draft);
    draft.style = blue;
    draft.extend({1100, 30}, false);
    doc.undo();
    require(doc.items.empty() && !doc.undoable() && doc.redoable(), "E05 undo one stroke");
    doc.redo();
    require(doc.items.size() == 1 && doc.items[0]->pts.size() == 1000 &&
            doc.items[0]->style.rgb == red.rgb, "E05 immutable snapshot");
    doc.put({Tool::Pen, blue, {{8, 32}, {80, 32}}});
    Image rendered(96, 48);
    flatten(rendered, {}, doc);
    for (int y = 0; y < 48; ++y) {
        const auto expected = y >= 11 && y < 13 ? red.rgb : y >= 28 && y < 36 ? blue.rgb : 0u;
        require(at(rendered, 44, y) == (0xff000000u | expected), "E04 pen width and color");
    }
    require(at(rendered, 82, 32) == (0xff000000u | blue.rgb) &&
            at(rendered, 83, 35) == 0xff000000u, "E04 rounded cap");
    doc.undo();
    doc.put({Tool::Box, blue, {{20, 10}, {40, 20}}});
    doc.redo();
    require(!doc.redoable() && doc.items.size() == 2 && doc.items[0]->kind == Tool::Pen &&
            doc.items[1]->kind == Tool::Box, "E06 redo branch invalidated");
}

void edit() {
    Document doc;
    doc.put({Tool::Pen, red, {{10, 40}, {70, 40}}});
    doc.put({Tool::Pen, blue, {{40, 10}, {40, 70}}});
    require(doc.hit({40, 40}, 1) == 1, "E08 select topmost");
    Mark edited = *doc.items.at(1);
    edited.move({20, 0});
    doc.put(edited, 1);
    require(doc.hit({40, 40}, 1) == 0 && doc.hit({60, 40}, 1) == 1, "E08 move object");
    edited.style = red;
    doc.put(edited, 1);
    doc.remove(1);
    require(doc.hit({60, 40}, 1) == 0, "E08 delete object");
    doc.undo();
    require(doc.items.size() == 2 && doc.items[1]->style.rgb == red.rgb, "E08 undo delete");
    doc.undo();
    require(doc.items[1]->style.rgb == blue.rgb && doc.items[1]->style.width == 8 &&
            doc.items[1]->pts.front() == Point{60, 10}, "E08 undo style only");
    doc.undo();
    require(doc.hit({40, 40}, 1) == 1 && doc.items[1]->pts.front() == Point{40, 10},
            "E08 restore position and z order");
}

void tileEdges() {
    const Point origin{-300, 140};
    Image original(2080, 2080);
    for (size_t i = 0; i < original.pixels.size(); ++i)
        original.pixels[i] = 0xff000000u | ((i * 2654435761u) & 0x00ffffffu);
    Document doc;
    doc.put({Tool::Pen, red, {origin + Point{2020, 2040}, origin + Point{2072, 2040}}});
    doc.put({Tool::Pen, blue, {origin + Point{2056, 2020}, origin + Point{2056, 2072}}});
    auto exported = original;
    flatten(exported, origin, doc);
    for (int i = 2021; i < 2071; ++i) {
        require(at(exported, 2056, i) == (0xff000000u | blue.rgb), "vertical seam or z order");
        if (i < 2052 || i >= 2060)
            require(at(exported, i, 2040) == (0xff000000u | red.rgb), "horizontal seam");
    }
    for (size_t i = 0; i < original.pixels.size(); ++i) {
        const auto background = 0xff000000u | ((i * 2654435761u) & 0x00ffffffu);
        require(original.pixels[i] == background, "source pixels changed");
        if (i % 2080 < 2010 || i / 2080 < 2010)
            require(exported.pixels[i] == background, "unmarked pixels changed");
    }
    // Compare the complete four-tile junction with one unbroken preview render.
    Surface preview(80, 80);
    for (int y = 0; y < 80; ++y)
        std::copy_n(original.pixels.data() + (2000 + y) * 2080 + 2000, 80, preview.data + y * 80);
    paintMarks(preview.dc, {0, 0, 80, 80}, Point{-2000, -2000} - origin, 1.f, doc);
    GdiFlush();
    for (int y = 0; y < 80; ++y) for (int x = 0; x < 80; ++x)
        require(at(exported, x + 2000, y + 2000) == (preview.data[y * 80 + x] | 0xff000000u),
                "preview and tiled export differ");
}

void pixelation() {
    const Point origin{-2100, 110};
    Image base(2063, 2063);
    for (int y = 0; y < base.height; ++y) for (int x = 0; x < base.width; ++x)
        base.pixels[size_t(y) * base.width + x] = 0xff000020u |
            (x >= 2048 ? 0xc00000u : 0u) | (y >= 2048 ? 0x8000u : 0u);
    // This reversed drag creates one 16x16 cell across four tile corners,
    // followed by a partial right cell. Only the first cell straddles both edges.
    Document doc;
    doc.put({Tool::Mosaic, {0, 16}, {origin + Point{2060, 2056}, origin + Point{2040, 2040}}});
    auto result = base;
    flatten(result, origin, doc);
    for (int y = 2039; y < 2058; ++y) for (int x = 2039; x < 2063; ++x) {
        const auto want = x < 2040 || x >= 2060 || y < 2040 || y >= 2056
            ? at(base, x, y) : x < 2056 ? 0xff604020u : 0xffc04020u;
        require(at(result, x, y) == want, "mosaic seams or out-of-bounds pixels");
    }
    Surface view(20, 20);
    const auto offset = Point{-2040, -2040} - origin;
    paintMarks(view.dc, {8, 8, 19, 15}, offset, 1.f, doc, nullptr, -1, -1,
               {base.bounds().moved(origin), &base});
    GdiFlush();
    for (int y = 8; y < 15; ++y) for (int x = 8; x < 19; ++x)
        require((view.data[20*y+x] | 0xff000000u) == at(result, 2040+x, 2040+y),
                "partial mosaic repaint changed the grid");
    Desktop screens;
    for (int x : {-8, 0}) {
        Rect area{x, 0, x+8, 16};
        auto monitor = std::make_unique<Screen>(area, area);
        monitor->pitch = 8;
        monitor->frozen = std::make_shared<Surface>(8, 16);
        std::fill_n(monitor->frozen->data, 8*16, x ? 0xffe00000u : 0xff0000a0u);
        screens.push_back(std::move(monitor));
    }
    Mark draft{Tool::Mosaic, {0, 16}, {{-8, 0}, {8, 16}}};
    paintMarks(view.dc, {0, 0, 16, 20}, {}, 2.f, {}, &draft, -1, -1, {{-8, 0, 8, 16}, nullptr, &screens});
    GdiFlush();
    require((view.data[10*20+8] | 0xff000000u) == 0xff700050u, "zoomed cross-display mosaic draft");
}

void textStyles() {
    Mark mark{Tool::Text, red, {{4, 4}}, L"WWii   "};
    auto render = [&] {
        measureText(mark);
        Document doc;
        doc.put(mark);
        Image image(280, 96);
        flatten(image, {}, doc);
        return image;
    };
    mark.style.font = L"Consolas";
    auto regular = render();
    mark.style.bold = true;
    auto heavy = render();
    require(regular.pixels != heavy.pixels, "bold text ignored");
    mark.style.font = L"Segoe UI";
    auto proportional = render();
    require(proportional.pixels != heavy.pixels, "font family ignored");
    mark.style.background = true;
    auto opaque = render();
    auto box = mark.bounds();
    require(at(opaque, box.r-1, box.t) == 0xffffffffu && at(opaque, box.r, box.t) == 0xff000000u &&
            at(proportional, box.r-1, box.t) == 0xff000000u, "text background clips to measured bounds");
}
} // namespace

int main() try {
    shapes();
    arrows();
    history();
    edit();
    tileEdges();
    pixelation();
    textStyles();
    std::cout << "Document, hit testing, undo/redo and tiled Direct2D rendering passed.\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
