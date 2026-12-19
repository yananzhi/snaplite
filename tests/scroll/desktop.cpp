// Only our own synthetic window receives wheel messages.
#include "live/Panel.h"
#include <dwmapi.h>
#include <cstdio>
#include <vector>

namespace {
constexpr int width = 480, height = 300, step = 83;
constexpr int top = 26, bottom = 17;
constexpr int total = height + 2 * step;
constexpr int left = 31, right = 29;
constexpr int croppedWidth = width - left - right, croppedHeight = total - top - bottom;
bool edges = false;
bool escapeMode = false, escapeSent = false;
std::vector<uint32_t> reference(width * total);
HWND fixture;
int scrollY = 0;
int phase = 0;
ULONGLONG deadline;
bool matched = false;
constexpr auto frameName = L"LightSnap.ScrollFrame.v1";

void checkLayout(HWND panel) {
    using namespace snap::live;
    const auto require = [](bool ok, const char* reason) {
        if (ok) return;
        std::fprintf(stderr, "Scroll layout: %s\n", reason);
        ExitProcess(4);
    };
    HWND frame = FindWindowW(frameName, nullptr);
    RECT area{}, border{}, bar{}, overlap{}, status{}, info{};
    require(frame && IsWindowVisible(frame) && GetWindowRect(frame, &border) &&
            GetWindowRect(fixture, &area), "missing selection frame");
    const auto styles = GetWindowLongPtrW(frame, GWL_EXSTYLE);
    constexpr auto pass = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE;
    require((styles & pass) == pass, "selection frame intercepts input");
    HRGN region = CreateRectRgn(0, 0, 0, 0);
    RECT inside = area;
    OffsetRect(&inside, -border.left, -border.top);
    require(GetWindowRgn(frame, region) == COMPLEXREGION && !RectInRegion(region, &inside) &&
            PtInRegion(region, inside.left - 1, inside.top) && PtInRegion(region, inside.right, inside.top) &&
            PtInRegion(region, inside.left, inside.top - 1) && PtInRegion(region, inside.left, inside.bottom),
            "frame must surround the selection without touching captured pixels");
    DeleteObject(region);
    HDC dc = GetDC(frame);
    const COLORREF color = GetPixel(dc, inside.left - 1, inside.top + height / 2);
    ReleaseDC(frame, dc);
    require(color == RGB(37, 99, 235), "missing blue outline");
    require(WindowFromPoint({area.left + width / 2, area.top + height / 2}) == fixture,
            "page not reachable through frame");
    MONITORINFO monitor{sizeof(monitor)};
    require(GetWindowRect(panel, &bar) && !IntersectRect(&overlap, &area, &bar) &&
            GetMonitorInfoW(MonitorFromWindow(panel, MONITOR_DEFAULTTONULL), &monitor) &&
            IntersectRect(&overlap, &bar, &monitor.rcWork) && EqualRect(&overlap, &bar),
            "control bar outside work area or inside selection");
    require(GetWindowRect(GetDlgItem(panel, StatusLine), &status) &&
            GetWindowRect(GetDlgItem(panel, InfoLine), &info), "missing preview labels");
    const auto px = [&](int dip) { return MulDiv(dip, GetDpiForWindow(panel), 96); };
    const int w = info.right - info.left, h = info.top - status.bottom - px(10);
    if (edges) {
        require(std::abs(h) <= 1 && !GetDlgItem(panel, TitleLine), "compact panel ignored preview settings");
        return;
    }
    // During background erase the entire previous preview must remain visible.
    RedrawWindow(panel, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
    HDC view = GetDC(panel);
    const auto center = [&] { return GetPixel(view, (bar.right - bar.left) / 2, px(42) + h / 2); };
    const COLORREF before = center();
    SendMessageW(panel, WM_ERASEBKGND, reinterpret_cast<WPARAM>(view), 0);
    require(before != CLR_INVALID && before != RGB(255,255,255) && before == center(), "preview erased mid-frame");
    RedrawWindow(panel, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
    require(before == center(), "preview lost after repaint");
    ReleaseDC(panel, view);
    const bool rightFits = area.right + px(8) + px(336) <= monitor.rcWork.right;
    const bool leftFits = area.left - px(8) - px(336) >= monitor.rcWork.left;
    if ((rightFits || leftFits) && px(462) <= monitor.rcWork.bottom - monitor.rcWork.top &&
        MonitorFromWindow(fixture, MONITOR_DEFAULTTONULL) == MonitorFromWindow(panel, MONITOR_DEFAULTTONULL)) {
        require((rightFits ? bar.left == area.right + px(8) : bar.right == area.left - px(8)) &&
                w == px(312) && std::abs(h - px(288)) <= 2, "double-size preview not beside selection");
    }
    std::printf("Preview %d x %d px at %u dpi, selection frame clear\n", w, h, GetDpiForWindow(panel));
}

void draw(HDC dc) {
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    std::vector<uint32_t> frame(width * height);
    for (int y = 0; y < height; ++y) {
        const int src = y < top ? y : y >= height - bottom ? y + 2 * step : y + scrollY;
        std::copy_n(reference.data() + src * width, width, frame.data() + y * width);
        if (edges && scrollY == 2 * step) {
            for (int x = 0; x < width; ++x)
                if (x < left || x >= width - right || y < top || y >= height - bottom)
                    frame[y * width + x] = 0xffeeeeee;
        }
    }
    SetDIBitsToDevice(dc, 0, 0, width, height, 0, 0, 0, height, frame.data(), &info, DIB_RGB_COLORS);
}

BOOL CALLBACK drive(HWND window, LPARAM) {
    using namespace snap::live;
    wchar_t name[64]{};
    GetClassNameW(window, name, 64);
    if (!wcscmp(name, L"#32770")) {
        std::fprintf(stderr, "Unexpected dialog before scroll\n");
        ExitProcess(4);
    } else if (!wcscmp(name, L"LightSnap.Live.v1") && phase < 5) {
        if (escapeMode) {
            if (!escapeSent) {
                escapeSent = true;
                PostMessageW(window, WM_KEYDOWN, VK_ESCAPE, 0);
            }
            return TRUE;
        }
        wchar_t line[100]{};
        GetDlgItemTextW(window, StatusLine, line, 100);
        const int heights[] = {height, height + step, total, height + step, total};
        const std::wstring expected = std::to_wstring(edges ? croppedWidth : width) + L" × " +
                                      std::to_wstring(heights[phase] - (edges ? top + bottom : 0)) + L" px";
        if (expected != line) return TRUE;
        if (phase == 0 || phase == 4) checkLayout(window);
        std::printf("stage %d, height %d\n", phase, heights[phase]);
        if (phase < 2) {
            PostMessageW(fixture, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), 0);
        } else {
            const int commands[] = {Undo, Retry, edges ? EditImage : Stop};
            PostMessageW(window, WM_COMMAND, MAKEWPARAM(commands[phase - 2], BN_CLICKED), 0);
        }
        ++phase;
    }
    return TRUE;
}

LRESULT CALLBACK procedure(HWND window, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        draw(BeginPaint(window, &ps));
        EndPaint(window, &ps);
        return 0;
    }
    if (msg == WM_MOUSEWHEEL) {
        scrollY = std::min(2 * step, scrollY + step);
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        return 0;
    }
    if (msg == WM_TIMER) {
        if (GetTickCount64() > deadline) {
            std::fprintf(stderr, "Timed out in stage %d\n", phase);
            ExitProcess(3);
        }
        EnumThreadWindows(GetCurrentThreadId(), drive, 0);
        return 0;
    }
    return DefWindowProcW(window, msg, w, l);
}

BOOL WINAPI receive(void*, const uint32_t* pixels, int w, int h) {
    if (edges) {
        matched = w == croppedWidth && h == croppedHeight;
        for (int y = 0; matched && y < h; ++y)
            matched = std::equal(pixels + y * w, pixels + (y + 1) * w,
                                  reference.data() + (y + top) * width + left);
    } else {
        matched = w == width && h == total && std::equal(reference.begin(), reference.end(), pixels);
    }
    return TRUE;
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    edges = argc == 2 && !wcscmp(argv[1], L"--edges");
    escapeMode = argc == 2 && !wcscmp(argv[1], L"--escape");
    if (argc != 1 && !edges && !escapeMode) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
#ifdef SNAP_TEST_DESKTOP
    const auto name = L"LightSnapScrollTest_" + std::to_wstring(GetCurrentProcessId());
    HDESK desk = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desk || !SetThreadDesktop(desk)) return 2;
#endif
    unsigned seed = 41;
    for (auto& p : reference) {
        seed = 1664525u * seed + 1013904223u;
        p = 0xff000000u | (seed >> 8);
    }
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"LightSnap.Test.Page";
    wc.lpfnWndProc = procedure;
    if (!RegisterClassW(&wc)) return 2;
    const int x = edges ? GetSystemMetrics(SM_CXSCREEN) - width - 60 : 60;
    fixture = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                              wc.lpszClassName, L"LightSnap test", WS_POPUP, x, 60, width, height,
                              nullptr, nullptr, wc.hInstance, nullptr);
    if (!fixture) return 2;
    ShowWindow(fixture, SW_SHOWNOACTIVATE);
    UpdateWindow(fixture);
    DwmFlush();
    deadline = GetTickCount64() + 7000;
    if (!SetTimer(fixture, 1, 40, nullptr)) return 2;
    SnapLiveOptions request{sizeof(SnapLiveOptions), SNAP_LIVE_API, SNAP_SCROLL, {}, nullptr, nullptr, receive};
    snap::Settings options;
    if (edges) {
        options.scrollLeft = left;
        options.scrollRight = right;
        options.fixedTop = top;
        options.fixedBottom = bottom;
        options.trimFixed = true;
        options.previewSize = 0;
        options.scrollPreview = false;
        options.theme = 2;
    }
    request.settings = &options;
    GetWindowRect(fixture, &request.selection);
    const int result = SnapLiveRun(&request);
    if (FindWindowW(frameName, nullptr)) return 4;
    DestroyWindow(fixture);
    std::printf("SnapLive result %d, exact pixels %s\n", result, matched ? "yes" : "no");
    if (escapeMode) return result == SNAP_EXIT && !matched ? 0 : 1;
    return result == (edges ? SNAP_LONG_EDIT : SNAP_LONG_IMAGE) && phase == 5 && matched ? 0 : 1;
}
