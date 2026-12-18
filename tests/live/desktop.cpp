#include "live/Panel.h"
#include <dwmapi.h>
#include <cstdio>

// Only drive this process's synthetic window and controls.
namespace {
constexpr int width = 320, height = 200;
HWND window;
ULONGLONG deadline, start;
int phase = 1, durationMs;
bool valid = false;
bool alternative = false;
bool still = false;
bool interrupt = false;
bool changedAgain = false;
constexpr COLORREF first = RGB(23, 60, 125), second = RGB(240, 122, 5);

BOOL CALLBACK drive(HWND hwnd, LPARAM) {
    using namespace snap::live;
    wchar_t name[64]{};
    GetClassNameW(hwnd, name, 64);
    if (!wcscmp(name, L"#32770")) {
        std::fprintf(stderr, "Unexpected dialog at phase %d\n", phase);
        PostMessageW(hwnd, WM_COMMAND, IDOK, 0);
        return TRUE;
    }
    if (wcscmp(name, L"LightSnap.Live.v1")) return TRUE;
    const auto action = [&](Command button) {
        PostMessageW(hwnd, WM_COMMAND, MAKEWPARAM(button, BN_CLICKED), 0);
        ++phase;
        start = GetTickCount64();
    };
    const ULONGLONG delta = GetTickCount64() - start;
    if (phase == 1 && IsWindowEnabled(GetDlgItem(hwnd, Pause))) {
        ++phase;
        start = GetTickCount64();
    } else if (phase == 2 && delta >= 1000) action(Pause);
    else if (phase == 3 && delta >= 750) action(Pause);
    else if (phase == 4 && delta >= 2000) {
        if (!interrupt) action(Stop);
        else {
            PostMessageW(hwnd, WM_DISPLAYCHANGE, 32, MAKELPARAM(1280,720));
            ++phase;
        }
    }
    else if (phase == 5 && GetDlgItem(hwnd, Save)) {
        if (interrupt && !changedAgain) {
            changedAgain = true;
            PostMessageW(hwnd, WM_DISPLAYCHANGE, 32, MAKELPARAM(1280,720));
            return TRUE;
        }
        wchar_t text[256]{};
        GetDlgItemTextW(hwnd, StatusLine, text, 256);
        int w{}, h{}, kb{};
        const auto parsed = swscanf_s(text, L"%d × %d %d KiB %d 毫秒", &w, &h, &kb, &durationMs);
        if ((still && (parsed != 3 || !wcsstr(text, L"静态 WebP"))) ||
            (!still && parsed != 4)) {
            std::fprintf(stderr, "No animated WebP in preview: %d %d %d %d\n",w,h,kb,durationMs);
            action(Cancel);
            return TRUE;
        }
        HDC dc = GetDC(hwnd);
        const auto scale = GetDpiForWindow(hwnd);
        const auto colour = GetPixel(dc, MulDiv(250, scale, 96), MulDiv(184, scale, 96));
        ReleaseDC(hwnd, dc);
        if (colour == first || colour == second) {
            valid = w == width && h == height && kb > 0 && (still || (durationMs >= 2900 && durationMs <= 3350));
            if (still) std::puts("Static WebP notice matched.");
            std::printf("Preview: %d x %d, %d KiB, %d ms; synthetic colour matched.\n", w, h, kb, durationMs);
            action(Cancel);
        }
    }
    return TRUE;
}

LRESULT CALLBACK fixture(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        SetDCBrushColor(dc, alternative ? first : second);
        FillRect(dc, &ps.rcPaint, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_TIMER) {
        if (GetTickCount64() > deadline) {
            std::fprintf(stderr, "Desktop recording timed out at phase %d\n", phase);
            ExitProcess(3);
        }
        alternative = !still && (GetTickCount64() / 200) % 2;
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        EnumThreadWindows(GetCurrentThreadId(), drive, 0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}
}

int wmain(int argc, wchar_t** argv) {
    still = argc == 2 && !wcscmp(argv[1], L"--still");
    interrupt = argc == 2 && !wcscmp(argv[1], L"--interrupt");
    if (argc != 1 && !still && !interrupt) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
#ifdef SNAP_TEST_DESKTOP
    const auto name = L"LightSnapRecordTest_" + std::to_wstring(GetCurrentProcessId());
    HDESK desk = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desk || !SetThreadDesktop(desk)) return 2;
#endif
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"LightSnap.Test.Motion";
    wc.lpfnWndProc = fixture;
    if (!RegisterClassW(&wc)) return 2;
    window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                             wc.lpszClassName, L"LightSnap recording test", WS_POPUP,
                             72, 72, width, height, nullptr, nullptr, wc.hInstance, nullptr);
    if (!window) return 2;
    ShowWindow(window, SW_SHOWNOACTIVATE);
    UpdateWindow(window);
    DwmFlush();
    deadline = GetTickCount64() + 11000;
    if (!SetTimer(window, 1, 40, nullptr)) return 2;
    SnapLiveOptions options{sizeof(options), SNAP_LIVE_API, SNAP_RECORD, {}, nullptr, nullptr, nullptr};
    snap::Settings settings;
    settings.cursor = false;
    settings.recordPreview = true;
    settings.recordSave = false;
    settings.theme = still ? 2 : 1;
    options.settings = &settings;
    GetWindowRect(window, &options.selection);
    const auto result = SnapLiveRun(&options);
    DestroyWindow(window);
    return result == SNAP_RETURN && valid && phase == 6 ? 0 : 1;
}
