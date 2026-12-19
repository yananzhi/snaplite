// Private desktop only. Compile the real toolbar here with two simulated
// read-only theme queries so this test never changes system settings.
#include "ui/ToolStrip.h"
#include <commctrl.h>
#include <windowsx.h>
#include <oleacc.h>
#include <wrl/client.h>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {
bool highContrast = false;
constexpr COLORREF highlight = RGB(99, 157, 255);
constexpr COLORREF highlightText = RGB(0, 0, 0);

BOOL WINAPI simulatedSettings(UINT action, UINT bytes, void* data, UINT) {
    if (action != SPI_GETHIGHCONTRAST || bytes != sizeof(HIGHCONTRASTW)) return FALSE;
    static_cast<HIGHCONTRASTW*>(data)->dwFlags = highContrast ? HCF_HIGHCONTRASTON : 0;
    return TRUE;
}

COLORREF WINAPI simulatedColor(int index) {
    switch (index) {
    case COLOR_BTNFACE: return RGB(0, 0, 0);
    case COLOR_BTNTEXT: return RGB(255, 255, 255);
    case COLOR_GRAYTEXT: return RGB(192, 192, 192);
    case COLOR_HIGHLIGHT: return highlight;
    case COLOR_HIGHLIGHTTEXT: return highlightText;
    default: return GetSysColor(index);
    }
}
}

#define SystemParametersInfoW simulatedSettings
#define GetSysColor simulatedColor
#include "ui/ToolStrip.cpp"
#undef GetSysColor
#undef SystemParametersInfoW

namespace {
using namespace snap;
using Microsoft::WRL::ComPtr;
struct Entry { int id; const wchar_t* accessibleName; };
constexpr Entry order[] = {
    {CmdMove, L"移动选区"}, {CmdSelect, L"选择标注"}, {CmdBox, L"矩形"}, {CmdOval, L"椭圆"},
    {CmdArrow, L"箭头"}, {CmdPen, L"画笔"}, {CmdText, L"文字"}, {CmdMosaic, L"马赛克"},
    {CmdColor, L"颜色"}, {CmdWeight, L"线宽"},
    {CmdUndo, L"撤销"}, {CmdRedo, L"重做"}, {CmdOcr, L"提取文字"}, {CmdScroll, L"滚动截图"},
    {CmdRecord, L"录制"}, {CmdSave, L"保存"}, {CmdCancel, L"取消"}, {CmdDone, L"完成"}
};

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void checkAccessible(HWND button, const wchar_t* name, bool enabled) {
    ComPtr<IAccessible> accessible;
    require(SUCCEEDED(AccessibleObjectFromWindow(button, static_cast<DWORD>(OBJID_CLIENT),
                                                 IID_PPV_ARGS(&accessible))), "missing MSAA provider");
    VARIANT self{};
    self.vt = VT_I4;
    self.lVal = CHILDID_SELF;
    BSTR label{};
    require(SUCCEEDED(accessible->get_accName(self, &label)) && label, "missing accessible name");
    const bool correct = std::wstring_view(label, SysStringLen(label)) == name;
    SysFreeString(label);
    require(correct, "incorrect accessible name");
    VARIANT role{}, state{};
    require(SUCCEEDED(accessible->get_accRole(self, &role)) && role.vt == VT_I4 &&
            role.lVal == ROLE_SYSTEM_PUSHBUTTON, "incorrect accessible role");
    require(SUCCEEDED(accessible->get_accState(self, &state)) && state.vt == VT_I4 &&
            ((state.lVal & STATE_SYSTEM_UNAVAILABLE) == 0) == enabled, "incorrect accessible enabled state");
}

// WM_PRINT renders only the test control, with no screen read-back.
std::vector<uint32_t> pixels(HWND button) {
    RECT bounds{};
    GetClientRect(button, &bounds);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = bounds.right;
    info.bmiHeader.biHeight = -bounds.bottom;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biPlanes = 1;
    HDC dc = CreateCompatibleDC(nullptr);
    void* bits{};
    HBITMAP image = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    require(dc && image, "create button test surface");
    auto previous = SelectObject(dc, image);
    SendMessageW(button, WM_PRINT, WPARAM(dc), PRF_CLIENT | PRF_ERASEBKGND);
    GdiFlush();
    const auto* p = static_cast<const uint32_t*>(bits);
    std::vector<uint32_t> result(p, p + bounds.right * bounds.bottom);
    SelectObject(dc, previous);
    DeleteObject(image);
    DeleteDC(dc);
    for (auto& pixel : result) pixel &= 0xffffffu;
    return result;
}

void exercise(HWND owner, int dpi, bool compact) {
    ToolStrip bar;
    const Rect work = compact ? Rect{0, 0, 960, 800} : Rect{0, 0, 1920, 1080};
    bar.show(owner, {400, 300, 800, 600}, work, dpi, Tool::Move, {}, !compact, !compact, compact);
    HWND toolbar = FindWindowW(L"LightSnap.ToolStrip", nullptr);
    require(toolbar && GetWindow(toolbar, GW_OWNER) == owner, "missing test toolbar");
    std::vector<int> enabled;
    for (const auto& item : order) {
        const HWND button = GetDlgItem(toolbar, item.id);
        const bool available = !compact || (item.id != CmdUndo && item.id != CmdRedo &&
                                             item.id != CmdScroll && item.id != CmdRecord);
        require(button && IsWindowVisible(button), "button missing from layout");
        checkAccessible(button, item.accessibleName, available);
        if (available) enabled.push_back(item.id);
    }
    require(!bar.key(VK_RETURN, false), "Enter consumed without toolbar focus");
    const HWND ownerFocus = GetFocus();
    // Move is already selected and Done is the primary action. Focusing
    // either must produce an additional visible change, including in HC.
    for (bool reverse : {false, true}) {
        for (size_t index = 0; index <= enabled.size(); ++index) {
            const auto slot = index % enabled.size();
            const auto id = enabled[reverse ? enabled.size() - 1 - slot : slot];
            HWND button = GetDlgItem(toolbar, id);
            const auto before = pixels(button);
            require(bar.key(VK_TAB, reverse), "Tab not handled");
            const auto focused = pixels(button);
            if (before == focused) {
                std::cerr << "Focus invisible for id=" << id << " dpi=" << dpi << " HC=" << highContrast << '\n';
                throw std::runtime_error("E10 focus not visible");
            }
            if (highContrast) {
                constexpr uint32_t accent = ((highlight & 255u) << 16) | (highlight & 0xff00u) | (highlight >> 16);
                require(std::count(focused.begin(), focused.end(), accent) > 60, "missing high contrast fill");
            }
        }
        require(bar.key(reverse ? VK_SPACE : VK_RETURN, false), "activation not handled");
        MSG message{};
        require(PeekMessageW(&message, owner, WM_COMMAND, WM_COMMAND, PM_REMOVE) &&
                int(message.wParam) == (reverse ? CmdDone : CmdMove), "incorrect activation");
    }
    require(GetFocus() == ownerFocus, "keyboard input stolen from editor");
    require(bar.key(VK_TAB, false), "Tab did not focus the toolbar");
    require(!bar.key(VK_ESCAPE, false) && !bar.key(VK_ESCAPE, false),
            "Escape should leave the toolbar and end the capture");
    const auto save = GetDlgItem(toolbar, CmdSave);
    const auto lightPixels = pixels(save);
    auto showMosaic = [&] {
        bar.show(owner, {400, 300, 800, 600}, work, dpi, Tool::Mosaic, {}, true, false, true, false, true);
    };
    showMosaic();
    checkAccessible(GetDlgItem(toolbar, CmdWeight), L"马赛克大小", true);
    checkAccessible(GetDlgItem(toolbar, CmdColor), L"颜色", false);
    require((pixels(save) == lightPixels) == highContrast, "system contrast should take priority over dark mode");
    RedrawWindow(toolbar, nullptr, nullptr, RDW_VALIDATE | RDW_ALLCHILDREN);
    showMosaic();
    require(!GetUpdateRect(toolbar, nullptr, FALSE), "unchanged long-image toolbar repainted");
    for (const auto& item : order)
        require(!GetUpdateRect(GetDlgItem(toolbar, item.id), nullptr, FALSE), "unchanged tool invalidated");
    bar.hide();
    require(!bar.key(VK_TAB, false), "hidden toolbar retained keyboard focus");
}
}

int main() try {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto name = L"LightSnapToolbar_" + std::to_wstring(GetCurrentProcessId());
    HDESK desk = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    require(desk && SetThreadDesktop(desk), "private desktop required");
    require(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "COM initialization");
    HWND owner = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"ToolStrip test", WS_POPUP,
                                 0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    require(owner != nullptr, "test owner");
    ShowWindow(owner, SW_SHOW);
    SetFocus(owner);
    for (bool mode : {false, true}) {
        highContrast = mode;
        exercise(owner, 96, false);
        exercise(owner, 216, true);
    }
    DestroyWindow(owner);
    CoUninitialize();
    std::cout << "E10 passed: 18 MSAA names, roles and availability, Tab/Shift+Tab, "
                 "Enter/Space/Esc, standard and compact layouts, simulated high contrast.\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
