#include "Toast.h"
#include "core/RectPx.h"
#include "core/Settings.h"
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <windowsx.h>
#include <cstring>
#include <cwchar>
#include <memory>
#include <string_view>

namespace snap {
namespace {
// A private inherited mapping carries just the display data. Even a very tall
// capture has a fixed cost, and no filename or pixels go on the command line.
constexpr DWORD signature = 0x314e534c;
constexpr int previewW = 176, previewH = 128;
struct Notice {
    DWORD magic;
    RECT work;
    int dark, copied, width, height;
    wchar_t path[32768];
    uint32_t pixels[previewW * previewH];
};
struct Handle {
    HANDLE value{};
    ~Handle() { if (value) CloseHandle(value); }
};

void thumbnail(Notice& data, const Image& img) {
    if (img.width <= 0 || img.height <= 0 ||
        img.pixels.size() != size_t(img.width) * img.height) return;
    double scale = std::min(double(previewW) / img.width, double(previewH) / img.height);
    data.width = std::max(1, int(img.width * scale));
    data.height = std::max(1, int(img.height * scale));
    for (int y = 0; y < data.height; ++y) {
        auto row = img.pixels.data() + (size_t(y) * img.height / data.height) * img.width;
        for (int x = 0; x < data.width; ++x)
            data.pixels[y * data.width + x] = row[size_t(x) * img.width / data.width];
    }
}

void launch(HANDLE input) {
    std::wstring exe(32768, 0);
    auto n = GetModuleFileNameW(nullptr, exe.data(), DWORD(exe.size()));
    if (!n || n >= exe.size()) return;
    exe.resize(n);
    auto command = L"\"" + exe + L"\" --toast " + std::to_wstring(reinterpret_cast<ULONG_PTR>(input));
    wchar_t desktop[256]{};
    DWORD bytes{};
    if (!GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME,
                                   desktop, sizeof(desktop), &bytes)) return;
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.lpDesktop = desktop;
    si.StartupInfo.dwFlags = STARTF_FORCEOFFFEEDBACK;
    SIZE_T size{};
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<BYTE> storage(size);
    si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &size)) return;
    PROCESS_INFORMATION child{};
    if (UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                  &input, sizeof(input), nullptr, nullptr) &&
        CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE,
                       EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW,
                       nullptr, nullptr, &si.StartupInfo, &child)) {
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
    }
    DeleteProcThreadAttributeList(si.lpAttributeList);
}

enum Action { none, open, locate, dismiss };

struct Toast {
    const Notice& data;
    HWND hwnd{};
    UINT dpi = 96;
    Action hot = none, pressed = none;
    bool tracking = false;

    bool saved() const { return data.path[0] != 0; }
    int px(int dip) const { return MulDiv(dip, dpi, 96); }
    RECT box(int l, int t, int r, int b) const { return {px(l), px(t), px(r), px(b)}; }
    RECT bounds(Action a) const {
        if (a == open) return box(108, 59, 180, 88);
        if (a == locate) return box(184, 59, 286, 88);
        return box(318, 6, 350, 36);
    }
    Action hit(POINT p) const {
        auto inside = [p](RECT area) { return PtInRect(&area, p); };
        if (inside(bounds(dismiss))) return dismiss;
        if (!saved()) return none;
        if (inside(bounds(locate))) return locate;
        if (inside(bounds(open)) || inside(box(14, 17, 102, 81))) return open;
        return none;
    }

    void paint(HDC dc) const {
        const auto text = data.dark ? RGB(240,244,251) : RGB(23,32,51);
        const auto muted = data.dark ? RGB(175,189,210) : RGB(83,99,123);
        const auto blue = data.dark ? RGB(134,181,255) : RGB(37,99,235);
        auto fill = [&](RECT area, COLORREF color) {
            SetDCBrushColor(dc, color);
            FillRect(dc, &area, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        };
        RECT client{};
        GetClientRect(hwnd, &client);
        fill(client, data.dark ? RGB(23,28,38) : RGB(255,255,255));
        SetBkMode(dc, TRANSPARENT);
        auto label = [&](RECT r, const wchar_t* str, int size, COLORREF color, int weight, UINT align) {
            HFONT font = CreateFontW(-px(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
            auto old = SelectObject(dc, font);
            SetTextColor(dc, color);
            DrawTextW(dc, str, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | align);
            SelectObject(dc, old);
            DeleteObject(font);
        };
        auto preview = box(14, 17, 102, 81);
        fill(preview, data.dark ? RGB(36,49,69) : RGB(236,242,255));
        if (data.width > 0 && data.height > 0) {
            BITMAPINFO info{};
            info.bmiHeader = {sizeof(BITMAPINFOHEADER), data.width, -data.height, 1, 32, BI_RGB};
            int w = std::max(1, MulDiv(data.width, dpi, 192));
            int h = std::max(1, MulDiv(data.height, dpi, 192));
            SetStretchBltMode(dc, HALFTONE);
            SetBrushOrgEx(dc, 0, 0, nullptr);
            StretchDIBits(dc, (preview.left + preview.right - w) / 2, (preview.top + preview.bottom - h) / 2,
                w, h, 0, 0, data.width, data.height, data.pixels, &info, DIB_RGB_COLORS, SRCCOPY);
        } else label(preview, L"WebP", 16, blue, FW_SEMIBOLD, DT_CENTER);
        auto action = [&](Action a, const wchar_t* caption) {
            RECT r = bounds(a);
            if (hot == a) fill(r, data.dark ? RGB(39,54,80) : RGB(230,239,255));
            label(r, caption, a == dismiss ? 20 : 13, a == dismiss ? muted : blue, FW_NORMAL, DT_CENTER);
        };
        if (saved()) {
            auto caption = !data.width ? L"动图已保存" : data.copied ? L"截图已保存并复制" : L"截图已保存";
            label(box(116,10,316,36), caption, 15, text, FW_SEMIBOLD, DT_LEFT);
            label(box(116,35,330,57), PathFindFileNameW(data.path), 13, muted, FW_NORMAL, DT_END_ELLIPSIS);
            action(open, L"打开图片");
            action(locate, L"在文件夹中显示");
        } else {
            label(box(116,16,318,81), L"已复制到剪贴板", 15, text, FW_SEMIBOLD, DT_LEFT);
        }
        action(dismiss, L"×");
    }

    void invoke(Action a) {
        DestroyWindow(hwnd);
        if (a == open)
            ShellExecuteW(nullptr, L"open", data.path, nullptr, nullptr, SW_SHOWNORMAL);
        if (a == locate) {
            auto item = ILCreateFromPathW(data.path);
            if (item) {
                SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
                ILFree(item);
            }
        }
    }

    static LRESULT CALLBACK proc(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
        auto self = reinterpret_cast<Toast*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            self = static_cast<Toast*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(window, msg, wp, lp);
        POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        switch (msg) {
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(window, &ps);
            self->paint(dc);
            EndPaint(window, &ps);
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (!self->tracking) {
                TRACKMOUSEEVENT evt{sizeof(evt), TME_LEAVE, window};
                self->tracking = TrackMouseEvent(&evt) != FALSE;
                if (self->tracking) KillTimer(window, 1);
            }
            auto action = self->hit(p);
            if (action != self->hot) {
                self->hot = action;
                InvalidateRect(window, nullptr, FALSE);
            }
            SetCursor(LoadCursorW(nullptr, action == none ? IDC_ARROW : IDC_HAND));
            return 0;
        }
        case WM_MOUSELEAVE:
            self->tracking = false;
            self->hot = self->pressed = none;
            InvalidateRect(window, nullptr, FALSE);
            if (!SetTimer(window, 1, 2000, nullptr)) DestroyWindow(window);
            return 0;
        case WM_LBUTTONDOWN:
            self->pressed = self->hit(p);
            return 0;
        case WM_LBUTTONUP:
            if (self->pressed != none && self->pressed == self->hit(p)) self->invoke(self->pressed);
            self->pressed = none;
            return 0;
        case WM_TIMER:
            if (wp == 1 && !self->tracking) DestroyWindow(window);
            return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
        }
        return DefWindowProcW(window, msg, wp, lp);
    }

    int run() {
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = proc;
        wc.lpszClassName = L"LightSnap.Toast";
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        if (!RegisterClassW(&wc)) return 1;
        MONITORINFO monitor{sizeof(monitor)};
        if (!GetMonitorInfoW(MonitorFromRect(&data.work, MONITOR_DEFAULTTONEAREST), &monitor)) return 1;
        const auto work = monitor.rcWork;
        hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName,
            L"SnapLite", WS_POPUP, work.left, work.top, 1, 1, nullptr, nullptr, wc.hInstance, this);
        if (!hwnd) return 1;
        dpi = GetDpiForWindow(hwnd);
        int w = px(356), h = px(98), gap = px(16);
        DWM_WINDOW_CORNER_PREFERENCE rounded = DWMWCP_ROUND;
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &rounded, sizeof(rounded));
        COLORREF border = data.dark ? RGB(65,78,97) : RGB(209,219,234);
        DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &border, sizeof(border));
        SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE);
        SetWindowPos(hwnd, HWND_TOPMOST, work.right - w - gap, work.bottom - h - gap,
                     w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        if (!SetTimer(hwnd, 1, 2000, nullptr)) return 1;
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
        return 0;
    }
};
}

void notifySaved(const std::wstring& path, const Image* image, bool copied, int theme, RECT monitorWork) noexcept try {
    if ((path.empty() && !copied) || path.size() >= 32768) return;
    Handle map{CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Notice), nullptr)};
    if (!map.value) return;
    auto data = static_cast<Notice*>(MapViewOfFile(map.value, FILE_MAP_WRITE, 0, 0, sizeof(Notice)));
    if (!data) return;
    data->magic = signature;
    data->work = monitorWork;
    data->dark = darkTheme(theme);
    data->copied = copied;
    wcscpy_s(data->path, path.c_str());
    if (image) thumbnail(*data, *image);
    UnmapViewOfFile(data);
    Handle read;
    if (DuplicateHandle(GetCurrentProcess(), map.value, GetCurrentProcess(), &read.value, FILE_MAP_READ, TRUE, 0))
        launch(read.value);
} catch (...) {
    // Notification failure does not invalidate a successful save or copy.
}

std::optional<int> runToastCommand(int argc, wchar_t* const* argv) {
    if (!argv || argc < 2 || std::wstring_view(argv[1]) != L"--toast") return std::nullopt;
    if (argc != 3 || !*argv[2]) return 2;
    wchar_t* end{};
    auto raw = std::wcstoull(argv[2], &end, 10);
    if (!raw || *end) return 2;
    DWORD flags = 0;
    if (!GetHandleInformation(reinterpret_cast<HANDLE>(raw), &flags)) return 2;
    Handle read{reinterpret_cast<HANDLE>(raw)};
    auto data = std::make_unique<Notice>();
    auto view = MapViewOfFile(read.value, FILE_MAP_READ, 0, 0, sizeof(Notice));
    if (!view) return 2;
    std::memcpy(data.get(), view, sizeof(Notice));
    UnmapViewOfFile(view);
    if (data->magic != signature || data->path[32767] || data->width < 0 || data->width > previewW ||
        data->height < 0 || data->height > previewH) return 2;
    if (data->path[0] && (PathIsRelativeW(data->path) ||
        !PathMatchSpecW(data->path, L"*.webp;*.png;*.bmp;*.jpg;*.jpeg"))) return 2;
    return Toast{*data}.run();
}
}
