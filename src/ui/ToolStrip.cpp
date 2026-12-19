#include "ui/ToolStrip.h"
#include <commctrl.h>
#include <windowsx.h>

namespace snap {
namespace {
constexpr wchar_t className[] = L"LightSnap.ToolStrip";
struct Button {
    int id;
    const wchar_t* name;
    const wchar_t* tip;
    int width = 34;
    bool separator = false;
};
constexpr Button tools[] = {
    {CmdMove, L"移动选区", L"移动选区"},
    {CmdSelect, L"选择标注", L"选择标注  V"},
    {CmdBox, L"矩形", L"矩形  R · 按住 Shift 画正方形", 34, true},
    {CmdOval, L"椭圆", L"椭圆  O · 按住 Shift 画正圆"},
    {CmdArrow, L"箭头", L"箭头  A · 按住 Shift 限制角度"},
    {CmdPen, L"画笔", L"画笔  P"},
    {CmdText, L"文字", L"添加文字  T · 单击输入，双击修改"},
    {CmdMosaic, L"马赛克", L"马赛克  M · 拖动覆盖敏感区域"},
    {CmdColor, L"颜色", L"标注颜色"},
    {CmdWeight, L"线宽", L"线条粗细 / 文字字号"},
    {CmdUndo, L"撤销", L"撤销  Ctrl+Z", 34, true},
    {CmdRedo, L"重做", L"重做  Ctrl+Y"},
    {CmdOcr, L"提取文字", L"提取文字  Ctrl+T", 94, true},
    {CmdScroll, L"滚动截图", L"滚动截图  L", 94},
    {CmdRecord, L"录制", L"录制 WebP 动图  W", 68},
    {CmdSave, L"保存", L"直接保存  Ctrl+S · 另存为  Ctrl+Shift+S", 34, true},
    {CmdCancel, L"取消", L"取消截图  Esc"},
    {CmdDone, L"完成", L"完成  Enter · 仅复制图片  Ctrl+C", 76}
};

// The icons use a 24-unit grid. Draw at 4x resolution before filtering into
// the button, so the same shapes stay crisp at fractional desktop scales.
void glyph(HDC dest, int x, int y, int size, int id, COLORREF fg, COLORREF bg, Style style) {
    constexpr int side = 96;
    HDC dc = CreateCompatibleDC(dest);
    HBITMAP bmp = CreateCompatibleBitmap(dest, side, side);
    HPEN pen = CreatePen(PS_SOLID, 7, fg);
    const auto prevBmp = SelectObject(dc, bmp);
    const auto prevPen = SelectObject(dc, pen);
    const auto prevBrush = SelectObject(dc, GetStockObject(DC_BRUSH));
    SetDCBrushColor(dc, bg);
    PatBlt(dc, 0, 0, side, side, PATCOPY);
    auto line = [&](std::initializer_list<POINT> points) {
        const auto* p = points.begin();
        MoveToEx(dc, 4 * p->x, 4 * p->y, nullptr);
        while (++p != points.end()) LineTo(dc, 4 * p->x, 4 * p->y);
    };
    switch (id) {
    case CmdMove:
        line({{3,12},{21,12}}); line({{12,3},{12,21}});
        line({{6,9},{3,12},{6,15}}); line({{18,9},{21,12},{18,15}});
        line({{9,6},{12,3},{15,6}}); line({{9,18},{12,21},{15,18}}); break;
    case CmdSelect:
        line({{4,3},{20,11},{13,13},{18,20},{15,22},{10,15},{6,20},{4,3}}); break;
    case CmdBox: RoundRect(dc, 12, 20, 85, 77, 12, 12); break;
    case CmdOval: Ellipse(dc, 12, 18, 85, 79); break;
    case CmdArrow:
        line({{4,20},{20,4}}); line({{9,4},{20,4},{20,15}}); break;
    case CmdPen:
        line({{4,16},{3,21},{8,20},{21,7},{17,3},{4,16}}); line({{14,6},{18,10}}); break;
    case CmdText:
        line({{4,8},{4,4},{20,4},{20,8}});
        line({{12,4},{12,21}}); line({{8,21},{16,21}}); break;
    case CmdMosaic:
        SelectObject(dc, GetStockObject(NULL_PEN));
        SetDCBrushColor(dc, fg);
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 3; ++col)
                if ((row + col) % 2 == 0)
                    Rectangle(dc, 12 + col * 24, 12 + row * 24, 36 + col * 24, 36 + row * 24);
        break;
    case CmdColor:
        SetDCBrushColor(dc, RGB(style.rgb >> 16, (style.rgb >> 8) & 255, style.rgb & 255));
        SelectObject(dc, GetStockObject(NULL_PEN));
        Ellipse(dc, 10, 10, 87, 87);
        SelectObject(dc, GetStockObject(DC_PEN));
        SetDCPenColor(dc, RGB(156,166,181));
        SelectObject(dc, GetStockObject(NULL_BRUSH));
        Ellipse(dc, 10, 10, 87, 87);
        break;
    case CmdWeight: {
        const auto weight = CreatePen(PS_SOLID, std::clamp(style.width, 1, 12) * 4, fg);
        SelectObject(dc, weight);
        line({{5,12},{19,12}});
        SelectObject(dc, pen);
        DeleteObject(weight);
        break;
    }
    case CmdUndo: case CmdRedo: {
        const bool undo = id == CmdUndo;
        if (undo) line({{9,5},{3,11},{9,17}});
        else line({{15,5},{21,11},{15,17}});
        MoveToEx(dc, undo ? 12 : 84, 44, nullptr);
        LineTo(dc, undo ? 56 : 40, 44);
        const POINT curve[] = {{undo ? 76 : 20,44},{undo ? 84 : 12,54},{undo ? 84 : 12,76}};
        PolyBezierTo(dc, curve, 3); break;
    }
    case CmdOcr:
        line({{3,8},{3,4},{7,4}}); line({{17,4},{21,4},{21,8}});
        line({{3,16},{3,20},{7,20}}); line({{17,20},{21,20},{21,16}});
        line({{8,9},{8,8},{16,8},{16,9}}); line({{12,8},{12,16}}); line({{10,16},{14,16}}); break;
    case CmdScroll:
        line({{8,3},{4,3},{4,21},{8,21}}); line({{16,3},{20,3},{20,21},{16,21}});
        line({{12,6},{12,18}}); line({{9,9},{12,6},{15,9}}); line({{9,15},{12,18},{15,15}}); break;
    case CmdRecord:
        RoundRect(dc, 8, 24, 65, 73, 16, 16); line({{16,10},{22,7},{22,17},{16,14}}); break;
    case CmdSave:
        line({{12,3},{12,15}}); line({{7,10},{12,15},{17,10}}); line({{4,15},{4,20},{20,20},{20,15}}); break;
    case CmdCancel: line({{5,5},{19,19}}); line({{19,5},{5,19}}); break;
    case CmdDone: line({{4,12},{9,17},{20,6}}); break;
    }
    SetStretchBltMode(dest, HALFTONE);
    SetBrushOrgEx(dest, 0, 0, nullptr);
    StretchBlt(dest, x, y, size, size, dc, 0, 0, side, side, SRCCOPY);
    SelectObject(dc, prevBrush);
    SelectObject(dc, prevPen);
    SelectObject(dc, prevBmp);
    DeleteObject(pen);
    DeleteObject(bmp);
    DeleteDC(dc);
}
} // namespace

ToolStrip::~ToolStrip() {
    if (window_) DestroyWindow(window_);
    if (font_) DeleteObject(font_);
}

void ToolStrip::create(HWND owner) {
    static_assert(std::size(tools) == std::tuple_size_v<decltype(buttons_)>);
    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.hInstance = instance;
    wc.style = CS_DROPSHADOW;
    wc.lpfnWndProc = proc;
    wc.lpszClassName = className;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;
    window_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST, className,
        L"截图工具", WS_POPUP | WS_CLIPCHILDREN, 0, 0, 0, 0, owner, nullptr, instance, this);
    if (!window_) return;
    owner_ = owner;
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_WIN95_CLASSES};
    InitCommonControlsEx(&controls);
    tips_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, TOOLTIPS_CLASSW, nullptr,
        WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0, 0, window_, nullptr, instance, nullptr);
    for (size_t i = 0; i < buttons_.size(); ++i) {
        const auto& t = tools[i];
        HWND button = CreateWindowExW(0, L"BUTTON", t.name,
            WS_CHILD | WS_VISIBLE | BS_OWNERDRAW | WS_TABSTOP, 0, 0, 0, 0, window_,
            reinterpret_cast<HMENU>(INT_PTR(t.id)), instance, nullptr);
        buttons_[i] = button;
        SetWindowSubclass(button, buttonProc, 1, reinterpret_cast<DWORD_PTR>(this));
        TOOLINFOW info{};
        info.cbSize = sizeof(info);
        info.hwnd = window_;
        info.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        info.uId = reinterpret_cast<UINT_PTR>(button);
        info.lpszText = const_cast<wchar_t*>(t.tip);
        SendMessageW(tips_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&info));
    }
}

void ToolStrip::show(HWND owner, Rect selection, Rect work, int dpi, Tool tool, Style style,
                     bool undo, bool redo, bool longImage, bool textStyle, bool dark) {
    if (!window_) create(owner);
    if (!window_ || !work.valid()) return;
    const bool showWindow = !IsWindowVisible(window_) || owner_ != owner;
    if (owner_ != owner) {
        owner_ = owner;
        SetWindowLongPtrW(window_, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(owner));
    }
    const bool scaled = dpi_ != std::max(96, dpi) || !font_;
    if (scaled) {
        dpi_ = std::max(96, dpi);
        if (font_) DeleteObject(font_);
        font_ = CreateFontW(-px(13), 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                            DEFAULT_PITCH, L"Microsoft YaHei UI");
        HIGHCONTRASTW hc{};
        hc.cbSize = sizeof(hc);
        contrast_ = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) &&
                    (hc.dwFlags & HCF_HIGHCONTRASTON);
    }
    const int selected = CmdMove + static_cast<int>(tool);
    const bool layoutChanged = scaled || layoutWidth_ != work.w();
    layoutWidth_ = work.w();
    const bool refresh = showWindow || layoutChanged || dark_ != dark;
    dark_ = dark;
    auto dirty = [&](int id) {
        if (!refresh) InvalidateRect(GetDlgItem(window_, id), nullptr, FALSE);
    };
    if (active_ != selected) {
        dirty(active_);
        dirty(selected);
    }
    if (style_.rgb != style.rgb) dirty(CmdColor);
    if (style_.width != style.width || style_.fontSize != style.fontSize) dirty(CmdWeight);
    if (textStyle_ != textStyle || (selected == CmdMosaic) != (active_ == CmdMosaic)) {
        textStyle_=textStyle;
        SetWindowTextW(GetDlgItem(window_,CmdWeight), textStyle ? L"字号" : selected == CmdMosaic ? L"马赛克大小" : L"线宽");
        dirty(CmdWeight);
    }
    active_ = selected;
    style_ = style;
    const int padding = px(6), gap = px(4), side = px(34);
    auto layout = [&](bool apply) {
        int x = padding, y = padding, widest = 0;
        for (size_t i = 0; i < buttons_.size(); ++i) {
            auto& t = tools[i];
            const int size = compact_ ? side : px(t.width);
            if (t.separator && !compact_) x += px(8);
            if (x + size + padding > work.w() && x > padding) {
                x = padding;
                y += side + gap;
            }
            if (apply) {
                const bool enabled = t.id == CmdUndo ? undo : t.id == CmdRedo ? redo :
                    t.id == CmdColor ? tool != Tool::Mosaic :
                    !(longImage && (t.id == CmdRecord || t.id == CmdScroll));
                if (!enabled && focused_ == t.id) focused_ = 0;
                if (bool(IsWindowEnabled(buttons_[i])) != enabled) EnableWindow(buttons_[i], enabled);
                if (layoutChanged)
                    SetWindowPos(buttons_[i], nullptr, x, y, size, side, SWP_NOZORDER | SWP_NOACTIVATE);
            }
            x += size;
            widest = std::max(widest, x + padding);
            x += gap;
        }
        return Point{widest, y + side + padding};
    };
    compact_ = false;
    compact_ = layout(false).y > side + 2 * padding;
    const auto size = layout(true);
    int x = std::clamp(selection.l + (selection.w() - size.x) / 2,
                       work.l, std::max(work.l, work.r - size.x));
    int y = selection.b + px(10);
    if (y + size.y > work.b) y = selection.t - px(10) - size.y;
    if (y < work.t) y = std::min(selection.b, work.b) - px(12) - size.y;
    y = std::clamp(y, work.t, std::max(work.t, work.b - size.y));
    const Rect target{x, y, x + size.x, y + size.y};
    if (scaled || bounds_.w() != size.x || bounds_.h() != size.y) {
        const int diameter = px(24);
        HRGN shape = CreateRoundRectRgn(0, 0, size.x + 1, size.y + 1, diameter, diameter);
        if (!SetWindowRgn(window_, shape, FALSE)) DeleteObject(shape);
    }
    if (showWindow || bounds_ != target) {
        SetWindowPos(window_, HWND_TOPMOST, x, y, size.x, size.y, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        bounds_ = target;
    }
    if (refresh) RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void ToolStrip::hide() {
    focused_ = hover_ = 0;
    if (window_ && IsWindowVisible(window_)) {
        SendMessageW(tips_, TTM_POP, 0, 0);
        ShowWindow(window_, SW_HIDE);
    }
}

void ToolStrip::invoke(int id) {
    if (!IsWindowEnabled(GetDlgItem(window_, id))) return;
    if (focused_) InvalidateRect(GetDlgItem(window_, focused_), nullptr, FALSE);
    focused_ = 0;
    SendMessageW(tips_, TTM_POP, 0, 0);
    PostMessageW(owner_, WM_COMMAND, id, 0);
}

bool ToolStrip::key(UINT vk, bool shift) {
    if (!window_ || !IsWindowVisible(window_)) return false;
    const auto oldFocus = focused_;
    if (focused_ && (vk == VK_RETURN || vk == VK_SPACE)) {
        invoke(focused_);
        return true;
    }
    if (vk == VK_TAB) {
        const int n = static_cast<int>(buttons_.size());
        int i = 0;
        while (i < n && tools[i].id != focused_) ++i;
        if (i == n) i = shift ? 0 : n - 1;
        for (int visited = 0; visited < n; ++visited) {
            i = (i + (shift ? -1 : 1) + n) % n;
            if (IsWindowEnabled(buttons_[i])) break;
        }
        focused_ = tools[i].id;
    } else if (focused_ && vk == VK_ESCAPE) {
        focused_ = 0;
        if (oldFocus) InvalidateRect(GetDlgItem(window_, oldFocus), nullptr, FALSE);
        return false;
    } else return false;
    if (oldFocus) InvalidateRect(GetDlgItem(window_, oldFocus), nullptr, FALSE);
    if (focused_) InvalidateRect(GetDlgItem(window_, focused_), nullptr, FALSE);
    return true;
}

void ToolStrip::draw(const DRAWITEMSTRUCT& item) const {
    const int id = int(item.CtlID);
    const int w = item.rcItem.right, h = item.rcItem.bottom;
    const bool disabled = (item.itemState & ODS_DISABLED) != 0;
    const bool selected = id == active_ || id == CmdDone;
    const bool hot = id == hover_ || id == focused_;
    const bool pressed = (item.itemState & ODS_SELECTED) != 0;
    const COLORREF surface = contrast_ ? GetSysColor(COLOR_BTNFACE) : dark_ ? RGB(23,28,38) : RGB(255,255,255);
    const COLORREF blue = contrast_ ? GetSysColor(COLOR_HIGHLIGHT) : RGB(37,99,235);
    COLORREF bg = surface;
    COLORREF fg = contrast_ ? GetSysColor(COLOR_BTNTEXT) : dark_ ? RGB(235,240,250) : RGB(23,32,51);
    if (disabled) fg = contrast_ ? GetSysColor(COLOR_GRAYTEXT) : dark_ ? RGB(91,105,128) : RGB(172,182,198);
    else if (contrast_ && (selected || hot || pressed)) {
        fg = GetSysColor(COLOR_HIGHLIGHTTEXT);
        bg = blue;
    } else if (id == CmdDone) {
        fg = RGB(255,255,255);
        bg = pressed ? RGB(30,64,175) : hot ? RGB(29,78,216) : blue;
    } else if (id == CmdCancel && (hot || pressed)) {
        fg = dark_ ? RGB(255,168,164) : RGB(184,32,39);
        bg = dark_ ? RGB(79,42,54) : RGB(255,232,232);
    } else if (selected || hot || pressed) {
        bg = dark_ ? (pressed ? RGB(51,83,143) : selected ? RGB(35,60,105) : RGB(44,53,70)) :
                     (pressed ? RGB(210,224,255) : selected ? RGB(230,239,255) : RGB(238,243,251));
        if (selected) fg = dark_ ? RGB(141,184,255) : blue;
    }
    HDC dc = item.hDC;
    const int saved = SaveDC(dc);
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SetDCBrushColor(dc, surface);
    PatBlt(dc, 0, 0, w, h, PATCOPY);
    SelectObject(dc, GetStockObject(DC_PEN));
    // In high contrast the highlight itself can be the normal focus blue.
    // Pair its foreground with its background even on an already active tool.
    const COLORREF focusRing = contrast_ ? fg : RGB(99,157,255);
    SetDCPenColor(dc, id == focused_ ? focusRing : bg);
    SetDCBrushColor(dc, bg);
    RoundRect(dc, 0, 0, w, h, px(14), px(14));
    const int icon = px(20);
    wchar_t label[32]{};
    int textWidth = 0;
    if (!compact_ && w > h) {
        const int length = GetWindowTextW(item.hwndItem, label, 32);
        SelectObject(dc, font_);
        SIZE dimensions{};
        GetTextExtentPoint32W(dc, label, length, &dimensions);
        textWidth = dimensions.cx + px(5);
    }
    const int left = (w - icon - textWidth) / 2;
    if (id == CmdWeight && (textStyle_ || active_ == CmdMosaic)) {
        SelectObject(dc,font_);
        SetBkMode(dc,TRANSPARENT);
        SetTextColor(dc,fg);
        RECT number{0,0,w,h};
        const auto value = std::to_wstring(textStyle_ ? style_.fontSize : style_.width);
        DrawTextW(dc,value.c_str(),-1,&number,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
    } else {
        auto style = style_;
        if (disabled && id == CmdColor) style.rgb = RGB(GetBValue(fg), GetGValue(fg), GetRValue(fg));
        glyph(dc, left, (h - icon) / 2, icon, id, fg, bg, style);
    }
    if (textWidth) {
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, fg);
        RECT text{left + icon + px(5), 0, w, h};
        DrawTextW(dc, label, -1, &text, DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    RestoreDC(dc, saved);
}

LRESULT CALLBACK ToolStrip::proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(l);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
    }
    auto* self = reinterpret_cast<ToolStrip*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) switch (msg) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND: return TRUE;
    case WM_DRAWITEM:
        self->draw(*reinterpret_cast<const DRAWITEMSTRUCT*>(l));
        return TRUE;
    case WM_COMMAND:
        if (HIWORD(w) == BN_CLICKED && LOWORD(w) >= CmdMove && LOWORD(w) <= CmdWeight)
            self->invoke(LOWORD(w));
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        RECT bounds{};
        GetClientRect(hwnd, &bounds);
        SelectObject(dc, GetStockObject(DC_BRUSH));
        SelectObject(dc, GetStockObject(DC_PEN));
        SetDCBrushColor(dc, self->contrast_ ? GetSysColor(COLOR_BTNFACE) :
                             self->dark_ ? RGB(23,28,38) : RGB(255,255,255));
        SetDCPenColor(dc, self->contrast_ ? GetSysColor(COLOR_BTNTEXT) :
                           self->dark_ ? RGB(59,70,89) : RGB(220,227,236));
        RoundRect(dc, 0, 0, bounds.right, bounds.bottom, self->px(24), self->px(24));
        if (!self->compact_) {
            for (size_t i = 0; i < self->buttons_.size(); ++i) {
                if (!tools[i].separator) continue;
                RECT rc{};
                GetWindowRect(self->buttons_[i], &rc);
                MapWindowPoints(nullptr, hwnd, reinterpret_cast<POINT*>(&rc), 2);
                const int x = rc.left - self->px(6);
                MoveToEx(dc, x, rc.top + self->px(7), nullptr);
                LineTo(dc, x, rc.bottom - self->px(7));
            }
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_NCDESTROY:
        self->window_ = nullptr;
        self->layoutWidth_ = 0;
        self->bounds_ = {};
        break;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

LRESULT CALLBACK ToolStrip::buttonProc(HWND button, UINT msg, WPARAM w, LPARAM l,
                                       UINT_PTR subclassId, DWORD_PTR context) {
    auto& self = *reinterpret_cast<ToolStrip*>(context);
    const int id = GetDlgCtrlID(button);
    switch (msg) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_MOUSEMOVE:
        if (self.hover_ != id) {
            TRACKMOUSEEVENT event{sizeof(event), TME_LEAVE, button, 0};
            TrackMouseEvent(&event);
            self.hover_ = id;
            InvalidateRect(button, nullptr, FALSE);
        }
        break;
    case WM_MOUSELEAVE:
        if (self.hover_ == id) self.hover_ = 0;
        InvalidateRect(button, nullptr, FALSE);
        break;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK:
        SetCapture(button);
        SendMessageW(button, BM_SETSTATE, TRUE, 0);
        return 0;
    case WM_CAPTURECHANGED:
        SendMessageW(button, BM_SETSTATE, FALSE, 0);
        break;
    case WM_LBUTTONUP:
        if (GetCapture() == button) {
            ReleaseCapture();
            RECT rc{};
            GetClientRect(button, &rc);
            if (PtInRect(&rc, {GET_X_LPARAM(l), GET_Y_LPARAM(l)})) self.invoke(id);
        }
        return 0;
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
    case WM_NCDESTROY:
        RemoveWindowSubclass(button, buttonProc, subclassId);
        break;
    }
    return DefSubclassProc(button, msg, w, l);
}
} // namespace snap
