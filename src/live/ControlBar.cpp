#include "Capture.h"
#include "Panel.h"
#include "scroll/AutoScroll.h"
#include <stdexcept>

namespace snap::live {

int recordSession(const SnapLiveOptions& options);

namespace {
constexpr int previewTop = 42, padding = 12, belowPreview = 132;
constexpr int extraWidth = padding * 2, extraHeight = previewTop + belowPreview;

UINT monitorDpi(HMONITOR monitor) {
    UINT x{}, y{};
    return SUCCEEDED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &x, &y)) ? x : 96;
}

struct ScrollPlacement {
    Place place;
    int width, height;
};

// Try the largest usable preview on the capture display first. On another
// display clamp to the edge nearest the selection, not the display centre.
BOOL CALLBACK fitScrollBar(HMONITOR monitor, HDC, LPRECT, LPARAM param) {
    auto& layout = *reinterpret_cast<ScrollPlacement*>(param);
    auto& best = layout.place;
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(monitor, &info)) return TRUE;
    const RECT r = info.rcWork, c = best.capture;
    Place candidate{c, 0, 0, true, monitor};
    candidate.dpi = monitorDpi(monitor);
    const int gap = candidate.px(8);
    const auto fit = [&](RECT space) {
        if (IsRectEmpty(&space)) return;
        const auto dips = [&](int pixels) {
            int n = MulDiv(pixels, 96, candidate.dpi);
            return candidate.px(n) <= pixels ? n : n - 1;
        };
        const int w = std::min(layout.width, dips(space.right - space.left) - extraWidth);
        const int h = std::min(layout.height, dips(space.bottom - space.top) - extraHeight);
        if (w < 156 || h < (layout.height ? 144 : 0)) return;
        if (best.chosen && w * (h + 1) <= (best.width - extraWidth) * (best.height - extraHeight + 1)) return;
        candidate.width = w + extraWidth;
        candidate.height = h + extraHeight;
        const int pw = candidate.px(candidate.width), ph = candidate.px(candidate.height);
        candidate.x = std::clamp((c.left + c.right - pw) / 2, space.left, space.right - pw);
        candidate.y = std::clamp((c.top + c.bottom - ph) / 2, space.top, space.bottom - ph);
        best = candidate;
    };
    fit({std::max(r.left, c.right + gap), r.top, r.right, r.bottom});
    fit({r.left, r.top, std::min(r.right, c.left - gap), r.bottom});
    fit({r.left, std::max(r.top, c.bottom + gap), r.right, r.bottom});
    fit({r.left, r.top, r.right, std::min(r.bottom, c.top - gap)});
    return !best.chosen;
}

Place scrollPlace(RECT area, const Settings& settings) {
    const int scale = std::clamp(settings.previewSize, 0, 2);
    ScrollPlacement layout{{area, 0, 0, true}, 156 + scale * 78,
                           settings.scrollPreview ? 144 + scale * 72 : 0};
    const auto param = reinterpret_cast<LPARAM>(&layout);
    for (;;) {
        if (fitScrollBar(MonitorFromRect(&area, MONITOR_DEFAULTTONEAREST), nullptr, nullptr, param))
            EnumDisplayMonitors(nullptr, nullptr, fitScrollBar, param);
        if (layout.place.chosen) return layout.place;
        if (!layout.height) throw std::length_error("No room for controls");
        layout.height = 0;
    }
}

// The region has a real hole over every captured pixel, independent of DWM
// capture exclusion. The thin outer ring also passes clicks to the page.
class ScrollFrame {
    static constexpr auto name = L"LightSnap.ScrollFrame.v1";
    HINSTANCE module = GetModuleHandleW(nullptr);
    HWND window{};
    ATOM atom{};
public:
    void show(RECT area, uint32_t rgb) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = module;
        wc.lpszClassName = name;
        wc.hbrBackground = CreateSolidBrush(RGB(rgb >> 16, rgb >> 8, rgb));
        if (!wc.hbrBackground || !(atom = RegisterClassW(&wc))) {
            DeleteObject(wc.hbrBackground);
            throw std::runtime_error("Scroll frame class");
        }
        const int line = MulDiv(2, monitorDpi(MonitorFromRect(&area, MONITOR_DEFAULTTONEAREST)), 96);
        InflateRect(&area, line, line);
        const int w = area.right - area.left, h = area.bottom - area.top;
        window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE |
            WS_EX_LAYERED | WS_EX_TRANSPARENT, name, L"", WS_POPUP, area.left, area.top,
            w, h, nullptr, nullptr, module, nullptr);
        if (!window || !SetLayeredWindowAttributes(window, 0, 255, LWA_ALPHA))
            throw std::runtime_error("Scroll frame");
        auto ring = CreateRectRgn(0, 0, w, h);
        auto inside = CreateRectRgn(line, line, w - line, h - line);
        const bool ready = ring && inside && CombineRgn(ring, ring, inside, RGN_DIFF) == COMPLEXREGION;
        DeleteObject(inside);
        if (!ready || !SetWindowRgn(window, ring, FALSE)) {
            DeleteObject(ring);
            throw std::runtime_error("Scroll frame region");
        }
        ShowWindow(window, SW_SHOWNOACTIVATE);
        UpdateWindow(window);
    }
    ~ScrollFrame() {
        if (window) DestroyWindow(window);
        if (atom) UnregisterClassW(name, module);
    }
};

const wchar_t* help(scroll::Status status) {
    using enum scroll::Status;
    switch (status) {
    case Waiting: return L"等待画面稳定";
    case Started:
    case Unchanged:
    case Appended: return L"在选区内缓慢向下滚动";
    case Backward: return L"请回到上一次位置";
    case Uncertain: return L"请向上滚动一点再试";
    case Limit: return L"达到上限，请完成";
    case Invalid: return L"画面尺寸已变化";
    }
    return L"";
}

int scrollSession(const SnapLiveOptions& options) {
    const auto& area = options.selection;
    const int width = area.right - area.left, height = area.bottom - area.top;
    if (width < 32 || height < 96) throw std::invalid_argument("Area");
    const Settings settings = options.settings ? *options.settings : Settings{};
    const int limit = std::clamp(settings.maxHeight, 1000, 30000);
    scroll::Session stitch({}, limit);
    const bool manual = settings.fixedTop || settings.fixedBottom;
    scroll::Alignment edges{settings.scrollLeft, settings.scrollRight, {}, manual && settings.trimFixed};
    if (!settings.scrollDetect || manual)
        edges.fixed = scroll::Bands{settings.fixedTop, settings.fixedBottom};
    if (!stitch.configure(edges, width, height)) {
        MessageBoxW(nullptr, L"滚动截图的边界超出选区。请扩大选区，或在设置中调整裁剪范围。",
                    L"SnapLite", MB_OK | MB_TOPMOST | MB_ICONINFORMATION);
        return SNAP_RETURN;
    }
    if (height - (edges.trimFixed ? settings.fixedTop + settings.fixedBottom : 0) > limit) {
        MessageBoxW(nullptr, L"选区已超过长图高度上限。请缩小选区，或在设置中提高上限。",
                    L"SnapLite", MB_OK | MB_TOPMOST | MB_ICONINFORMATION);
        return SNAP_RETURN;
    }

    Capture source(area, {width, height});
    scroll::AutoScroll automatic;
    const Place place = scrollPlace(area, settings);
    const int w = place.width - extraWidth, h = place.height - extraHeight;
    const int row = previewTop + h + 42, gap = w >= 220 ? 8 : 4, col = (w - gap * 2) / 3;
    const int second = padding + col + gap, third = second + col + gap;
    Panel bar(place, settings.theme == 2);
    const int label = w >= 220 ? 70 : 0;
    if (label) bar.add(TitleLine, L"滚动截图", padding, 5, label, 32);
    bar.add(StatusLine, L"正在捕获首屏", padding + label, 5, w - label, 32);
    bar.add(InfoLine, L"等待画面稳定", padding, previewTop + h + 5, w, 32);
    bar.add(Auto, L"自动", padding, row, col, 34);
    bar.add(Undo, L"撤销", second, row, col, 34);
    bar.add(Retry, L"重试", third, row, padding + w - third, 34);
    bar.add(Cancel, L"返回", padding, row + 42, col, 34);
    bar.add(EditImage, L"编辑", second, row + 42, col, 34);
    bar.add(Stop, L"完成", third, row + 42, padding + w - third, 34);
    for (int id : {Undo, Stop, Auto, EditImage}) EnableWindow(bar.item(id), FALSE);
    if (h) bar.preview(padding, previewTop, w, h, nullptr, 0, 0);
    ScrollFrame border;
    if (settings.scrollBorder) border.show(area, settings.borderColor);
    bar.show();
    bool suspended = false;
    auto refresh = [&] {
        if (h) {
            auto image = stitch.thumbnail(bar.px(w), bar.px(h));
            bar.preview(padding, previewTop, w, h, image.pixels.data(), image.width, image.height);
        }
        bar.text(StatusLine, std::to_wstring(stitch.width()) + L" × " + std::to_wstring(stitch.height()) + L" px");
        EnableWindow(bar.item(Undo), stitch.canUndo());
        EnableWindow(bar.item(Stop), TRUE);
        EnableWindow(bar.item(EditImage), TRUE);
        EnableWindow(bar.item(Auto), !suspended);
    };
    ULONGLONG next = 0;
    std::wstring stopped;
    for (;;) {
        const Command key = bar.poll(options.activate, suspended ? INFINITE : 20);
        const ULONGLONG now = GetTickCount64();
        if (key == Dismiss) return SNAP_EXIT;
        if (key == Cancel) return SNAP_RETURN;
        if ((key == Stop || key == EditImage) && stitch.height()) {
            automatic.stop();
            auto image = stitch.image();
            if (options.acceptImage(options.context, image.pixels.data(), image.width, image.height))
                return key == EditImage ? SNAP_LONG_EDIT : SNAP_LONG_IMAGE;
            bar.text(InfoLine, L"内存不足，请撤销一段");
        }
        if (key == Undo || key == Retry) {
            automatic.stop();
            if (key == Undo && stitch.undo()) refresh();
            if (key == Retry) stitch.realign();
            stopped.clear();
        }
        if (key == Auto && !suspended) {
            stopped.clear();
            if (automatic.active()) automatic.stop();
            else if (!automatic.start(area, now)) stopped = L"未找到目标窗口";
        }
        if (key != Interrupted && (suspended || now < next)) continue;
        next = now + 90;
        const Surface* frame = key == Interrupted ? nullptr : source.grab(false);
        if (key != Interrupted && source.pending()) continue;
        if (!frame) {
            automatic.stop();
            if (!stitch.height()) throw std::runtime_error("No live frame");
            suspended = true;
            EnableWindow(bar.item(Auto), FALSE);
            EnableWindow(bar.item(Retry), FALSE);
            bar.text(Auto, L"自动");
            bar.text(InfoLine, L"采集中断，可完成已有图");
            continue;
        }
        const auto status = stitch.sample(frame->bits, width, height, now);
        if (status == scroll::Status::Started || status == scroll::Status::Appended) {
            refresh();
            stopped.clear();
            if (status == scroll::Status::Started && settings.scrollAuto && !automatic.start(area, now))
                stopped = L"未找到目标窗口";
        }
        const auto state = automatic.tick(status, now);
        if (state == scroll::AutoState::End) stopped = L"可能到底，已停滚";
        if (state == scroll::AutoState::Stopped) stopped = L"自动已停，可手动滚动";
        bar.text(Auto, automatic.active() ? L"停滚" : L"自动");
        if (state == scroll::AutoState::Armed) bar.text(InfoLine, L"移入选区，聚焦原窗口");
        else if (state == scroll::AutoState::Moving) bar.text(InfoLine, L"自动滚动中");
        else if (!stopped.empty()) bar.text(InfoLine, stopped);
        else if (!stitch.height() || status != scroll::Status::Waiting) bar.text(InfoLine, help(status));
    }
}
}

int run(const SnapLiveOptions& options) {
    RECT area = options.selection;
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    RECT clipped{};
    if (!GetMonitorInfoW(MonitorFromRect(&area, MONITOR_DEFAULTTONULL), &info) ||
        !IntersectRect(&clipped, &info.rcMonitor, &area) || !EqualRect(&clipped, &area)) {
        MessageBoxW(nullptr, L"滚动截图和录制需要在一块屏幕内框选。请调整选区后重试。",
                    L"SnapLite", MB_OK | MB_ICONINFORMATION | MB_TOPMOST);
        return SNAP_RETURN;
    }
    if (int64_t(area.right - area.left) * (area.bottom - area.top) > 16000000)
        throw std::invalid_argument("Area");
    if (options.mode == SNAP_SCROLL) return scrollSession(options);
    return recordSession(options);
}
} // namespace snap::live

extern "C" int WINAPI SnapLiveRun(const SnapLiveOptions* options) {
    if (!options || options->size != sizeof(SnapLiveOptions) || options->version != SNAP_LIVE_API ||
        (options->mode != SNAP_SCROLL && options->mode != SNAP_RECORD) ||
        (options->mode == SNAP_SCROLL && !options->acceptImage)) return SNAP_LIVE_ERROR;
    const wchar_t* message;
    try {
        return snap::live::run(*options);
    } catch (const std::length_error&) {
        message = L"选区外没有放置控制条的空间，请缩小选区。";
    } catch (const std::invalid_argument&) {
        message = L"选区最多 1600 万像素，滚动截图至少需要 32 × 96 像素。";
    } catch (...) {
        message = L"无法完成采集或编码。请检查显示器连接、缩小选区后重试。";
    }
    MessageBoxW(nullptr, message, L"SnapLite · 实时捕获", MB_OK | MB_ICONWARNING | MB_TOPMOST);
    return SNAP_LIVE_ERROR;
}
