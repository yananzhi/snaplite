#include "Panel.h"
#include <stdexcept>
#include <dwmapi.h>

namespace snap::live {

namespace {
constexpr auto className = L"LightSnap.Live.v1";
struct Colors {
    COLORREF paper, ink, muted, line, shade, hover, pressed;
};
constexpr Colors colors(bool dark) {
    return dark ? Colors{RGB(23,28,38), RGB(240,244,250), RGB(178,191,212), RGB(64,76,94),
                         RGB(36,45,61), RGB(48,64,89), RGB(55,77,112)}
                : Colors{RGB(255,255,255), RGB(23,32,51), RGB(75,92,115), RGB(206,217,231),
                         RGB(245,247,251), RGB(229,237,253), RGB(208,223,252)};
}
constexpr COLORREF blue = RGB(37,99,235), white = RGB(255,255,255);
BOOL CALLBACK placeOther(HMONITOR monitor, HDC, LPRECT, LPARAM l) {
    return !reinterpret_cast<Place*>(l)->locate(monitor);
}

Place locate(Place p) {
    if (!p.chosen && !p.locate(MonitorFromRect(&p.capture, MONITOR_DEFAULTTONEAREST)))
        EnumDisplayMonitors(nullptr, nullptr, placeOther, reinterpret_cast<LPARAM>(&p));
    if (!p.chosen) throw std::length_error("No room for controls");
    return p;
}

void card(HDC dc, RECT r, int radius, COLORREF fill, COLORREF edge) {
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(DC_PEN));
    SetDCBrushColor(dc, fill);
    SetDCPenColor(dc, edge);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, radius * 2, radius * 2);
}
}

bool Place::locate(HMONITOR monitor) {
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) return false;
    const RECT& a = info.rcWork;
    UINT vertical = 96;
    if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi, &vertical))) dpi = 96;
    const int w = px(width), h = px(height);
    if (w > a.right - a.left || h > a.bottom - a.top) return false;
    const auto cx = std::clamp((capture.left + capture.right - w) / 2, a.left, a.right - w);
    const auto cy = std::clamp((capture.top + capture.bottom - h) / 2, a.top, a.bottom - h);
    RECT overlap;
    if (!floating || !IntersectRect(&overlap, &capture, &a)) {
        x = (a.left + a.right - w) / 2;
        y = (a.top + a.bottom - h) / 2;
    } else if (capture.right + px(8) + w <= a.right) {
        x = capture.right + px(8);
        y = cy;
    } else if (capture.bottom + px(8) + h <= a.bottom) {
        x = cx;
        y = capture.bottom + px(8);
    } else if (capture.top - px(8) - h >= a.top) {
        x = cx;
        y = capture.top - px(8) - h;
    } else if (capture.left - px(8) - w >= a.left) {
        x = capture.left - px(8) - w;
        y = cy;
    } else return false;
    chosen = monitor;
    return true;
}

Panel::Panel(Place placement, bool dark)
    : place_(locate(placement)), canvas_({px(place_.width), px(place_.height)}), dark_(dark) {
    const auto palette = colors(dark_);
    const RECT bounds{0, 0, canvas_.size.width, canvas_.size.height};
    card(canvas_.dc(), bounds, px(12), palette.paper, palette.line);
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = className;
    wc.lpfnWndProc = proc;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassW(&wc)) throw std::runtime_error("RegisterClass");
    window_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, className, L"SnapLite",
        WS_POPUP | WS_CLIPCHILDREN, place_.x, place_.y, px(place_.width), px(place_.height), nullptr,
        nullptr, wc.hInstance, this);
    if (!window_) {
        UnregisterClassW(className, wc.hInstance);
        throw std::runtime_error("CreateWindow");
    }
    HRGN region = CreateRoundRectRgn(0, 0, bounds.right + 1, bounds.bottom + 1, px(24), px(24));
    if (region && !SetWindowRgn(window_, region, FALSE)) DeleteObject(region);
    const auto font = [&](int size, LONG weight, const wchar_t* face) {
        return CreateFontW(-px(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
    };
    font_ = font(14, FW_NORMAL, L"Microsoft YaHei UI");
    title_ = font(15, FW_SEMIBOLD, L"Microsoft YaHei UI");
    symbols_ = font(14, FW_NORMAL, L"Segoe MDL2 Assets");
    if (place_.floating) {
        session_ = WTSRegisterSessionNotification(window_, NOTIFY_FOR_THIS_SESSION) != FALSE;
        // Position is the primary isolation mechanism, even where DWM rejects exclusion.
        if (!SetWindowDisplayAffinity(window_, 0x11))
            OutputDebugStringW(L"SnapLive: control exclusion unavailable; using separate region.");
    }
}

Panel::~Panel() {
    if (window_) DestroyWindow(window_);
    SelectObject(canvas_.dc(), GetStockObject(SYSTEM_FONT));
    if (font_) DeleteObject(font_);
    if (title_) DeleteObject(title_);
    if (symbols_) DeleteObject(symbols_);
    UnregisterClassW(className, GetModuleHandleW(nullptr));
}

void Panel::add(int id, const wchar_t* text, int x, int y, int w, int h) {
    const bool label = id >= TitleLine;
    auto child = CreateWindowExW(0, label ? L"STATIC" : L"BUTTON", text,
        WS_VISIBLE | WS_CHILD | (label ? SS_OWNERDRAW : WS_TABSTOP | BS_OWNERDRAW),
        px(x), px(y), px(x+w)-px(x), px(y+h)-px(y), window_,
        reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
    if (!child) throw std::runtime_error("Live control");
    SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font_), FALSE);
}

void Panel::show() {
    ShowWindow(window_, place_.floating ? SW_SHOWNOACTIVATE : SW_SHOW);
    UpdateWindow(window_);
    if (place_.floating) {
        RECT actual, overlap;
        if (!GetWindowRect(window_, &actual) || IntersectRect(&overlap, &actual, &place_.capture))
            throw std::length_error("Control overlap");
        DwmFlush();
    } else {
        SetForegroundWindow(window_);
        SetFocus(GetNextDlgTabItem(window_, nullptr, FALSE));
    }
}

void Panel::preview(int x, int y, int w, int h, const void* pixels, int width, int height) {
    // Compose synchronously. The source can be a temporary thumbnail or the
    // decoder's next-frame buffer. WM_PAINT only ever sees a complete frame.
    RECT box{px(x), px(y), px(x + w), px(y + h)};
    HDC dc = canvas_.dc();
    const auto palette = colors(dark_);
    SetDCBrushColor(dc, palette.paper);
    FillRect(dc, &box, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    card(dc, box, px(8), palette.shade, palette.line);
    if (pixels && width > 0 && height > 0) {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        const auto scale = std::min(double(box.right - box.left) / width, double(box.bottom - box.top) / height);
        const int dw = std::max(1, int(scale * width)), dh = std::max(1, int(scale * height));
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
        StretchDIBits(dc, (box.left + box.right - dw) / 2, (box.top + box.bottom - dh) / 2,
            dw, dh, 0, 0, width, height, pixels, &info, DIB_RGB_COLORS, SRCCOPY);
    }
    InvalidateRect(window_, &box, FALSE);
}

void Panel::draw(const DRAWITEMSTRUCT& item) {
    RECT r = item.rcItem;
    MapWindowPoints(item.hwndItem, window_, reinterpret_cast<POINT*>(&r), 2);
    const RECT bounds = r;
    HDC dc = canvas_.dc();
    const auto palette = colors(dark_);
    SetDCBrushColor(dc, palette.paper);
    FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    SetBkMode(dc, TRANSPARENT);
    const auto id = item.CtlID;
    wchar_t caption[256]{};
    GetWindowTextW(item.hwndItem, caption, 256);
    COLORREF text = id == InfoLine ? palette.muted : palette.ink;
    UINT align = DT_LEFT;
    if (id < TitleLine) {
        const bool disabled = item.itemState & ODS_DISABLED;
        const bool primary = id == Stop || id == Save;
        const bool hot = hot_ == item.hwndItem;
        const bool pressed = item.itemState & ODS_SELECTED;
        COLORREF fill = pressed ? palette.pressed : hot ? palette.hover : palette.shade;
        if (disabled) {
            text = dark_ ? RGB(125,137,156) : RGB(139,150,168);
            fill = palette.shade;
        } else if (primary) {
            text = white;
            fill = pressed ? RGB(29,64,175) : hot ? RGB(29,78,216) : blue;
        }
        card(dc, r, px(8), fill, (item.itemState & ODS_FOCUS) ? palette.ink : fill);
        align = DT_CENTER;
        const wchar_t* glyph = id == Auto ? (!wcscmp(caption, L"停滚") ? L"\uE769" : L"\uE74B") :
            id == Undo ? L"\uE7A7" : id == Retry ? L"\uE72C" :
            id == EditImage ? L"\uE70F" : id == Save ? L"\uE74E" : id == Again ? L"\uE72C" :
            id == Pause ? (!wcscmp(caption, L"继续") ? L"\uE768" : L"\uE769") :
            id == Stop ? (this->item(Pause) ? L"\uE71A" : L"\uE73E") : nullptr;
        if (glyph) {
            SelectObject(dc, font_);
            SIZE size{};
            GetTextExtentPoint32W(dc, caption, lstrlenW(caption), &size);
            const int gap = px(20);
            if (size.cx + gap + px(14) <= r.right - r.left) {
                SelectObject(dc, symbols_);
                SetTextColor(dc, text);
                r.left = (r.left + r.right - size.cx - gap) / 2;
                DrawTextW(dc, glyph, 1, &r, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
                r.left += gap;
                align = DT_LEFT;
            }
        }
    } else if (id == StatusLine && this->item(TitleLine)) {
        align = DT_RIGHT;
        text = palette.muted;
    } else if (id == StatusLine && caption[0] == L'●') {
        const int y = (r.top + r.bottom) / 2, radius = px(4);
        const auto red = dark_ ? RGB(255, 102, 119) : RGB(225, 29, 72);
        card(dc, {r.left, y - radius, r.left + radius * 2, y + radius}, radius, red, red);
        caption[0] = L' ';
        r.left += px(8);
    }
    SelectObject(dc, id == TitleLine ? title_ : font_);
    SetTextColor(dc, text);
    DrawTextW(dc, caption, -1, &r, align | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    BitBlt(item.hDC, 0, 0, bounds.right - bounds.left, bounds.bottom - bounds.top,
           dc, bounds.left, bounds.top, SRCCOPY);
}

LRESULT CALLBACK Panel::proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(l);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
    }
    auto* self = reinterpret_cast<Panel*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) {
        if (msg == WM_DESTROY && self->session_)
            WTSUnRegisterSessionNotification(hwnd);
        if (msg == WM_NCDESTROY) {
            self->window_ = nullptr;
            self->command_ = self->place_.floating ? Interrupted : Cancel;
        }
        if (msg == WM_DISPLAYCHANGE || (msg == WM_WTSSESSION_CHANGE &&
            (w == WTS_SESSION_LOCK || w == WTS_CONSOLE_DISCONNECT || w == WTS_REMOTE_DISCONNECT))) {
            // Preserve completed previews and bring controls back onto a connected display.
            if (msg == WM_DISPLAYCHANGE) {
                RECT bounds{};
                MONITORINFO monitor{sizeof(monitor)};
                if (GetWindowRect(hwnd, &bounds) &&
                    GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor)) {
                    RECT visible{};
                    if (!IntersectRect(&visible, &bounds, &monitor.rcWork) || !EqualRect(&visible,&bounds))
                        SetWindowPos(hwnd,nullptr,monitor.rcWork.left,monitor.rcWork.top,0,0,
                                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                }
            }
            if (self->place_.floating) self->command_ = Interrupted;
            return 0;
        }
        if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(w) == IDCANCEL)) {
            self->command_ = Cancel;
            return 0;
        }
        if (msg == WM_COMMAND && HIWORD(w) == BN_CLICKED && LOWORD(w) >= Pause && LOWORD(w) <= EditImage) {
            self->command_ = static_cast<Command>(LOWORD(w));
            return 0;
        }
        if (msg == WM_ERASEBKGND) return 1;
        if (msg == WM_CTLCOLORBTN || msg == WM_CTLCOLORSTATIC)
            return reinterpret_cast<LRESULT>(GetStockObject(NULL_BRUSH));
        if (msg == WM_DRAWITEM) {
            self->draw(*reinterpret_cast<const DRAWITEMSTRUCT*>(l));
            return TRUE;
        }
        if (msg == WM_PAINT) {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            const RECT r = ps.rcPaint;
            BitBlt(dc, r.left, r.top, r.right - r.left, r.bottom - r.top,
                   self->canvas_.dc(), r.left, r.top, SRCCOPY);
            EndPaint(hwnd, &ps);
            return 0;
        }
        if (msg == WM_MOUSEACTIVATE && self->place_.floating) return MA_NOACTIVATE;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

Command Panel::poll(HANDLE activate, DWORD wait, HANDLE stop) {
    // Never continue capturing without a reachable stop control. After the
    // interruption, finish the last good scroll segment or drain the encoder.
    if (!window_) {
        if (command_ == Interrupted) {
            command_ = None;
            return Interrupted;
        }
        if (wait != INFINITE) Sleep(std::min<DWORD>(wait, 20));
        return place_.floating ? Stop : Cancel;
    }
    if (place_.floating && (!IsWindowVisible(window_) || IsIconic(window_)))
        ShowWindow(window_, SW_SHOWNOACTIVATE);
    const HANDLE events[]{stop ? stop : activate, activate};
    const DWORD count = (stop ? 1u : 0u) + (activate ? 1u : 0u);
    const auto result = MsgWaitForMultipleObjectsEx(count, events, command_ ? 0 : wait,
                                                    QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    if (result == WAIT_FAILED) return Interrupted;
    if (stop && result == WAIT_OBJECT_0) return Stop;
    if (activate && result == WAIT_OBJECT_0 + count - 1) {
        SetForegroundWindow(window_);
        SetFocus(GetNextDlgTabItem(window_, nullptr, FALSE));
        FlashWindow(window_, TRUE);
    }
    MSG msg;
    while (!command_ && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            PostQuitMessage(static_cast<int>(msg.wParam));
            return Cancel;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) return Dismiss;
        if (msg.message == WM_MOUSEMOVE || msg.message == WM_MOUSELEAVE) {
            HWND next = msg.message == WM_MOUSEMOVE && GetParent(msg.hwnd) == window_ &&
                        GetDlgCtrlID(msg.hwnd) < TitleLine ? msg.hwnd : nullptr;
            if (next != hot_) {
                if (hot_) InvalidateRect(hot_, nullptr, FALSE);
                hot_ = next;
                if (hot_) {
                    TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hot_, 0};
                    TrackMouseEvent(&track);
                    InvalidateRect(hot_, nullptr, FALSE);
                }
            }
        }
        if (!IsDialogMessageW(window_, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    Command command = command_;
    command_ = None;
    return command;
}

} // namespace snap::live
