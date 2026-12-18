#include "Tray.h"
#include "Preferences.h"
#include "Resource.h"
#include <commctrl.h>
#include <shellapi.h>
#include <windowsx.h>
#include <algorithm>

namespace snap {
namespace {
constexpr wchar_t trayClass[] = L"LightSnap.Tray";
constexpr UINT trayMessage = WM_APP + 1;
constexpr UINT_PTR retryIcon = 1;

// The hotkey editor and RegisterHotKey use different modifier bit assignments.
UINT modifiers(WORD key) {
    const auto flags = HIBYTE(key);
    return ((flags & HOTKEYF_SHIFT) ? MOD_SHIFT : 0) |
           ((flags & HOTKEYF_CONTROL) ? MOD_CONTROL : 0) |
           ((flags & HOTKEYF_ALT) ? MOD_ALT : 0);
}

bool valid(WORD key) {
    const auto vk = LOBYTE(key);
    if (!vk || vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU ||
        (HIBYTE(key) & ~(HOTKEYF_SHIFT | HOTKEYF_CONTROL | HOTKEYF_ALT | HOTKEYF_EXT))) return false;
    return modifiers(key) || (vk >= VK_F1 && vk <= VK_F24) || vk == VK_SNAPSHOT;
}

} // namespace

std::wstring displayKey(WORD key) {
    if (!key) return L"未设置";
    std::wstring label;
    if (HIBYTE(key) & HOTKEYF_CONTROL) label += L"Ctrl + ";
    if (HIBYTE(key) & HOTKEYF_SHIFT) label += L"Shift + ";
    if (HIBYTE(key) & HOTKEYF_ALT) label += L"Alt + ";
    wchar_t name[64]{};
    auto scan = MapVirtualKeyW(LOBYTE(key), MAPVK_VK_TO_VSC) << 16;
    if (HIBYTE(key) & HOTKEYF_EXT) scan |= 1 << 24;
    if (GetKeyNameTextW(scan, name, ARRAYSIZE(name))) return label + name;
    return label + L"VK " + std::to_wstring(LOBYTE(key));
}

namespace {
struct Tray {
    HINSTANCE instance;
    bool (*capture)(int);
    const wchar_t* registryPath;
    Settings options = loadSettings(registryPath);
    using Bindings = std::array<int, std::size(keyNames)>;
    Bindings active{};
    HWND window = nullptr, dialog = nullptr;
    UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    NOTIFYICONDATAW icon{};
    bool version4 = false;

    void updateIcon(bool add) {
        const auto tip = !options.keys[Capture] ? std::wstring(L"SnapLite  ·  单击截图") :
                         active[Capture] ? L"SnapLite  ·  " + displayKey(options.keys[Capture]) :
                                         L"SnapLite  ·  快捷键不可用";
        wcscpy_s(icon.szTip, tip.c_str());
        if (add && Shell_NotifyIconW(NIM_ADD, &icon)) {
            icon.uVersion = NOTIFYICON_VERSION_4;
            version4 = Shell_NotifyIconW(NIM_SETVERSION, &icon) != FALSE;
        } else if (!Shell_NotifyIconW(NIM_MODIFY, &icon)) {
            SetTimer(window, retryIcon, 3000, nullptr);
            return;
        }
        KillTimer(window, retryIcon);
    }

    void start(int mode = Capture) const {
        if (!capture(mode))
            MessageBoxW(window, mode == Folder ? L"无法打开截图文件夹。" : L"无法启动截图，请重试。", L"SnapLite", MB_ICONERROR | MB_SETFOREGROUND);
    }

    bool bind(int id, WORD key) const {
        return valid(key) && RegisterHotKey(window, id, modifiers(key) | MOD_NOREPEAT, LOBYTE(key));
    }

    // Reuse existing registrations even when two actions exchange shortcuts.
    // Only release obsolete bindings after every new one and storage succeed.
    void release(const Bindings& from, const Bindings& keep) const {
        for (int id : from)
            if (id && std::find(keep.begin(), keep.end(), id) == keep.end())
                UnregisterHotKey(window, id);
    }

    std::wstring conflict() const {
        std::wstring actions;
        for (size_t i = 0; i < active.size(); ++i) {
            if (!options.keys[i] || active[i]) continue;
            if (!actions.empty()) actions += L"、";
            actions += keyNames[i];
        }
        return actions.empty() ? actions : actions + L"的快捷键已被占用或不可用。";
    }

    std::wstring commit(const Settings& next) {
        Bindings pending{};
        int id = 1;
        for (size_t i = 0; i < pending.size(); ++i) {
            const WORD key = next.keys[i];
            if (!key) continue;
            std::wstring error;
            if (!valid(key)) error = std::wstring(keyNames[i]) + L"需要组合键、功能键或 Print Screen。";
            // HOTKEYF_EXT affects the key's name but not RegisterHotKey.
            const auto same = [key](WORD k) { return LOBYTE(key) == LOBYTE(k) && modifiers(key) == modifiers(k); };
            auto match = std::find_if(next.keys.begin(), next.keys.begin() + i, same);
            if (match != next.keys.begin() + i)
                error = std::wstring(keyNames[i]) + L"与“" + keyNames[match - next.keys.begin()] + L"”的快捷键重复。";
            if (!error.empty()) {
                release(pending, active);
                return error;
            }
            auto old = std::find_if(options.keys.begin(), options.keys.end(), same);
            if (old != options.keys.end()) pending[i] = active[old - options.keys.begin()];
            if (pending[i]) continue;
            while (std::find(active.begin(), active.end(), id) != active.end()) ++id;
            if (bind(id, key)) pending[i] = id++;
            else {
                release(pending, active);
                return std::wstring(keyNames[i]) + L"的快捷键已被占用，原设置仍然生效。";
            }
        }
        std::wstring error;
        if (!saveSettings(next, error, registryPath)) {
            release(pending, active);
            return error.empty() ? L"保存失败，请检查用户权限。" : error;
        }
        release(active, pending);
        active = pending;
        options = next;
        updateIcon(false);
        return {};
    }

    void settings() {
        if (!dialog) {
            // Capture runs in another process and can remember annotation styles.
            // Keep the shortcut slots paired with this tray's actual registrations.
            auto current = loadSettings(registryPath);
            current.keys = options.keys;
            options = std::move(current);
        }
        openPreferences(dialog, window, icon.hIcon, options, conflict(),
                        [this](const Settings& next) { return commit(next); });
    }

    void menu(POINT pt) {
        HMENU popup = LoadMenuW(instance, MAKEINTRESOURCEW(IDR_TRAY_MENU));
        if (!popup) return;
        SetForegroundWindow(window);
        const auto command = TrackPopupMenu(GetSubMenu(popup, 0), TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                                            pt.x, pt.y, 0, window, nullptr);
        DestroyMenu(popup);
        PostMessageW(window, WM_NULL, 0, 0);
        if (command) PostMessageW(window, WM_COMMAND, command, 0);
        else Shell_NotifyIconW(NIM_SETFOCUS, &icon);
    }

    static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE) {
            auto data = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(data->lpCreateParams));
        }
        auto self = reinterpret_cast<Tray*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
        if ((self->taskbarCreated && msg == self->taskbarCreated) || (msg == WM_TIMER && wp == retryIcon)) {
            self->updateIcon(true);
            return 0;
        }
        switch (msg) {
        case trayMessage: {
            const auto event = LOWORD(lp);
            if (event == NIN_SELECT || event == NIN_KEYSELECT || (!self->version4 && event == WM_LBUTTONUP))
                self->start();
            else if (event == WM_CONTEXTMENU || (!self->version4 && event == WM_RBUTTONUP)) {
                POINT pt{GET_X_LPARAM(wp), GET_Y_LPARAM(wp)};
                if (!self->version4 || (pt.x == -1 && pt.y == -1)) GetCursorPos(&pt);
                self->menu(pt);
            }
            return 0;
        }
        case WM_HOTKEY:
            for (int i = 0; i < int(self->active.size()); ++i) {
                if (!wp || int(wp) != self->active[i]) continue;
                const auto focus = GetFocus();
                const int input = focus ? GetDlgCtrlID(focus) - IDC_HOTKEY : -1;
                if (self->dialog && input >= 0 && input < int(self->active.size()) &&
                    GetParent(focus) == self->dialog)
                    SendMessageW(focus, HKM_SETHOTKEY, self->options.keys[i], 0);
                else self->start(i);
                break;
            }
            return 0;
        case WM_COMMAND:
            if (LOWORD(wp) == IDM_FOLDER) self->start(Folder);
            if (LOWORD(wp) == IDM_SETTINGS) self->settings();
            if (LOWORD(wp) == IDM_EXIT) DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            self->release(self->active, {});
            Shell_NotifyIconW(NIM_DELETE, &self->icon);
            self->window = nullptr;
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    int loop(HANDLE activate, int initial) {
        // A message-only window would miss Explorer's TaskbarCreated broadcast.
        window = CreateWindowExW(WS_EX_TOOLWINDOW, trayClass, L"SnapLite", WS_POPUP,
                                 0, 0, 0, 0, nullptr, nullptr, instance, this);
        if (!window) return 1;
        icon.cbSize = sizeof(icon);
        icon.hWnd = window;
        icon.uID = 1;
        icon.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
        icon.uCallbackMessage = trayMessage;
        icon.hIcon = reinterpret_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_SNAP),
            IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
        for (int i = 0; i < int(active.size()); ++i)
            if (options.keys[i] && bind(i + 1, options.keys[i])) active[i] = i + 1;
        updateIcon(true);
        if (initial == -2 || !conflict().empty()) settings();
        if (initial >= 0) start(initial);

        for (;;) {
            auto wait = MsgWaitForMultipleObjectsEx(activate ? 1 : 0, &activate, INFINITE,
                                                     QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            if (wait == WAIT_FAILED) return 1;
            if (activate && wait == WAIT_OBJECT_0) start();
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) return int(msg.wParam);
                if (dialog && IsDialogMessageW(dialog, &msg)) continue;
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
    }
};
}

int runTray(HINSTANCE instance, HANDLE activate, int initial, bool (*capture)(int), const wchar_t* registryPath) {
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_HOTKEY_CLASS};
    WNDCLASSW wc{};
    wc.hInstance = instance;
    wc.lpfnWndProc = Tray::proc;
    wc.lpszClassName = trayClass;
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_SNAP));
    if (!InitCommonControlsEx(&controls) || !RegisterClassW(&wc)) return 1;
    Tray tray{instance, capture, registryPath};
    int result = tray.loop(activate, initial);
    if (tray.window) DestroyWindow(tray.window);
    UnregisterClassW(trayClass, instance);
    return result;
}
}
