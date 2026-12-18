#include "Fixture.h"
#include "tray/Resource.h"
#include "app/Help.h"
#include "tray/Tray.h"
#include "core/Settings.h"
#include <commctrl.h>
#include <shellapi.h>
#include <atomic>
#include <iostream>
#include <thread>

namespace {
using fixture::await;
using fixture::check;

std::atomic<int> captures{}, lastMode{-1}, licenses{}, helpRequests{};

bool capture(int mode) {
    lastMode = mode;
    ++captures;
    return true;
}

struct Sandbox {
    std::wstring name = L"LightSnapTray_" + std::to_wstring(GetCurrentProcessId()) +
                        L"_" + std::to_wstring(GetTickCount64());
    std::wstring path = L"Software\\" + name;
    HDESK original = GetThreadDesktop(GetCurrentThreadId());
    HDESK desk = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    HANDLE activate = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HKEY key = nullptr;

    void prepare() {
        check(desk && activate && SetThreadDesktop(desk), "private desktop");
        HKEY temp{};
        DWORD disposition{};
        check(RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, REG_OPTION_VOLATILE,
                              KEY_READ, nullptr, &temp, &disposition) == ERROR_SUCCESS &&
              disposition == REG_CREATED_NEW_KEY, "unique temporary settings");
        key = temp;
    }
    DWORD saved() const {
        DWORD value{}, size = sizeof(value);
        RegGetValueW(key, nullptr, L"Hotkey", RRF_RT_REG_DWORD, nullptr, &value, &size);
        return value;
    }
    ~Sandbox() {
        if (key) {
            RegCloseKey(key);
            RegDeleteKeyW(HKEY_CURRENT_USER, path.c_str());
        }
        CloseHandle(activate);
        SetThreadDesktop(original);
        CloseDesktop(desk);
    }
};

struct Host {
    std::thread runner;
    HWND window{};
    int code = -1;
    explicit Host(const Sandbox& box, int initial = -1) {
        runner = std::thread([this, &box, initial] {
            if (SetThreadDesktop(box.desk))
                code = snap::runTray(GetModuleHandleW(nullptr), box.activate, initial, capture, box.path.c_str());
        });
    }
    void ready() {
        await("tray window", [&] { return (window = FindWindowW(L"LightSnap.Tray", nullptr)) != nullptr; });
        SendMessageW(window, WM_NULL, 0, 0);
    }
    HWND settings() const {
        SendMessageW(window, WM_COMMAND, IDM_SETTINGS, 0);
        HWND dlg = FindWindowW(L"#32770", L"SnapLite 设置");
        check(dlg && IsWindowVisible(dlg) && GetWindow(dlg, GW_OWNER) == window, "settings dialog");
        return dlg;
    }
    void stop() {
        SendMessageW(window, WM_COMMAND, IDM_EXIT, 0);
        runner.join();
        check(code == 0 && !IsWindow(window), "tray exit");
    }
    ~Host() {
        if (runner.joinable()) {
            PostThreadMessageW(GetThreadId(runner.native_handle()), WM_QUIT, 0, 0);
            runner.join();
        }
    }
};

bool available(UINT mods, UINT vk) {
    if (!RegisterHotKey(nullptr, 33, mods, vk)) return false;
    UnregisterHotKey(nullptr, 33);
    return true;
}

void test(const Sandbox& box) {
    constexpr WORD original = MAKEWORD('Z', HOTKEYF_SHIFT | HOTKEYF_ALT);
    constexpr WORD different = MAKEWORD('J', HOTKEYF_SHIFT | HOTKEYF_CONTROL);
    constexpr UINT mods = MOD_SHIFT | MOD_ALT;
    constexpr UINT alternate = MOD_SHIFT | MOD_CONTROL;
    // Hotkey registrations may be shared across desktops in the same session.
    const bool blockedByTest = RegisterHotKey(nullptr, 45, mods, 'Z') != FALSE;
    check(available(alternate, 'J'), "test hotkey available");
    Host app(box);
    app.ready();
    check(captures == 0 && !IsWindowVisible(app.window), "resident launch");
    HWND dlg = FindWindowW(L"#32770", L"SnapLite 设置");
    wchar_t message[160]{};
    GetDlgItemTextW(dlg, IDC_STATUS, message, ARRAYSIZE(message));
    check(dlg && wcsstr(message, L"占用"), "startup conflict prompt");
    SetEvent(box.activate);
    await("second launch", [] { return captures == 1 && lastMode == 0; });
    SendMessageW(app.window, WM_APP + 1, 0, MAKELPARAM(NIN_SELECT, 1));
    check(captures == 2, "tray click");
    HMENU popup = LoadMenuW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDR_TRAY_MENU));
    HMENU menu = GetSubMenu(popup, 0);
    wchar_t first[20]{}, second[20]{}, last[20]{};
    GetMenuStringW(menu, 0, first, ARRAYSIZE(first), MF_BYPOSITION);
    GetMenuStringW(menu, 1, second, ARRAYSIZE(second), MF_BYPOSITION);
    GetMenuStringW(menu, 3, last, ARRAYSIZE(last), MF_BYPOSITION);
    check(GetMenuItemCount(menu) == 4 && GetMenuItemID(menu, 0) == IDM_FOLDER &&
          GetMenuItemID(menu, 1) == IDM_SETTINGS && GetMenuItemID(menu, 3) == IDM_EXIT &&
          !wcscmp(first, L"打开截图文件夹") && !wcscmp(second, L"设置") && !wcscmp(last, L"退出"),
          "tray popup commands");
    DestroyMenu(popup);
    check(app.settings() == dlg, "single settings instance");
    auto get = [&] { return SendDlgItemMessageW(dlg, IDC_HOTKEY, HKM_GETHOTKEY, 0, 0); };
    auto set = [&](WORD k) { SendDlgItemMessageW(dlg, IDC_HOTKEY, HKM_SETHOTKEY, k, 0); };
    auto command = [&](int id) { SendMessageW(dlg, WM_COMMAND, id, 0); };
    const auto editor = IDC_HOTKEY + snap::Edit;
    check(get() == original && SendMessageW(dlg, WM_GETICON, ICON_SMALL, 0) &&
          SendDlgItemMessageW(dlg, editor, HKM_GETHOTKEY, 0, 0) == MAKEWORD('X', HOTKEYF_SHIFT | HOTKEYF_ALT),
          "icon and default shortcuts");
    for (int i = 0; i < 8; ++i) {
        command(IDC_PAGE + i);
        check(IsWindowVisible(GetDlgItem(dlg, IDC_HOTKEY)) == (i == 1), "switch pages");
        HWND guide = GetDlgItem(dlg, IDC_HELP_GUIDE);
        check(guide && IsWindowVisible(guide) && IsWindowEnabled(guide), "help available on every page");
        SendMessageW(guide, BM_CLICK, 0, 0);
        check(helpRequests == i + 1, "help click");
    }
    SendMessageW(dlg, WM_KEYDOWN, VK_F1, 0);
    SendMessageW(dlg, WM_KEYDOWN, VK_F1, 1L << 30);
    check(helpRequests == 9 && IsWindowVisible(dlg), "F1 opens help once and keeps settings");
    command(IDC_LICENSES);
    check(licenses == 1, "licenses command");
    command(IDC_PAGE + 1);
    command(IDC_CLEAR + snap::Edit);
    set('Z');
    command(IDOK);
    check(!box.saved(), "reject bare letter");
    set(different);
    SendDlgItemMessageW(dlg, editor, HKM_SETHOTKEY, different, 0);
    command(IDOK);
    check(!box.saved() && available(alternate, 'J'), "rollback internal duplicate");
    command(IDC_CLEAR + snap::Edit);
    command(IDOK);
    check(box.saved() == different && !available(alternate, 'J'), "commit shortcut");
    command(IDC_DEFAULT);
    check(get() == original && box.saved() == different, "restore requires apply");
    command(IDOK);
    GetDlgItemTextW(dlg, IDC_STATUS, message, ARRAYSIZE(message));
    check(wcsstr(message, L"占用") && box.saved() == different && !available(alternate, 'J'),
          "preserve old key on conflict");
    command(IDCANCEL);
    check(!IsWindow(dlg) && box.saved() == different, "discard pending changes");
    SendMessageW(app.window, RegisterWindowMessageW(L"TaskbarCreated"), 0, 0);
    SendMessageW(app.window, WM_HOTKEY, 1, MAKELPARAM(alternate, 'J'));
    check(captures == 3, "hotkey after conflict");
    app.stop();
    if (blockedByTest) UnregisterHotKey(nullptr, 45);
    check(available(alternate, 'J'), "release on exit");

    Host restarted(box, 17);
    restarted.ready();
    dlg = restarted.settings();
    check(lastMode == 17 && captures == 4 && get() == different && !available(alternate, 'J'),
          "start with mode and restore binding");
    check(!SendDlgItemMessageW(dlg, editor, HKM_GETHOTKEY, 0, 0), "persist cleared shortcut");
    SendMessageW(restarted.window, WM_COMMAND, IDM_FOLDER, 0);
    check(lastMode == snap::Folder, "open screenshot folder");
    command(IDC_CLEAR);
    SendDlgItemMessageW(dlg, editor, HKM_SETHOTKEY, different, 0);
    command(IDOK);
    SendMessageW(restarted.window, WM_HOTKEY, 1, MAKELPARAM(alternate, 'J'));
    check(lastMode == snap::Edit && !available(alternate, 'J'), "move registered shortcut to edit");
    command(IDC_CLEAR + snap::Edit);
    const WORD restored = blockedByTest ? original : MAKEWORD('Q', HOTKEYF_SHIFT | HOTKEYF_ALT | HOTKEYF_CONTROL);
    if (blockedByTest) command(IDC_DEFAULT);
    else set(restored);
    command(IDOK);
    check(box.saved() == restored && available(alternate, 'J'), "replace existing shortcut");
    command(IDC_PAGE + 2);
    SetDlgItemTextW(dlg, IDC_PATTERN, L"bad/name");
    command(IDOK);
    check(snap::loadSettings(box.path.c_str()).pattern == snap::Settings{}.pattern, "reject invalid file name");
    SetDlgItemTextW(dlg, IDC_PATTERN, L"截图_{yyyy}");
    auto click = [&](int id) { SendDlgItemMessageW(dlg, id, BM_CLICK, 0, 0); };
    click(IDC_SAVE);
    click(IDC_COPY);
    command(IDOK);
    check(snap::loadSettings(box.path.c_str()).pattern == snap::Settings{}.pattern, "reject empty output");
    click(IDC_SAVE);
    check(!IsWindowVisible(GetDlgItem(dlg, IDC_OUTPUT_QUALITY)), "hide lossless quality");
    SendDlgItemMessageW(dlg, IDC_FORMAT, CB_SETCURSEL, int(snap::Format::JPEG), 0);
    SendMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDC_FORMAT, CBN_SELCHANGE), 0);
    check(IsWindowVisible(GetDlgItem(dlg, IDC_OUTPUT_QUALITY)), "show JPEG quality");
    command(IDC_PAGE + 5);
    SetDlgItemTextW(dlg, IDC_RECORD_FPS, L"31");
    command(IDOK);
    check(snap::loadSettings(box.path.c_str()).pattern == snap::Settings{}.pattern, "reject invalid FPS");
    SetDlgItemTextW(dlg, IDC_RECORD_FPS, L"12");
    command(IDOK);
    auto stored = snap::loadSettings(box.path.c_str());
    check(stored.pattern == L"截图_{yyyy}" && stored.format == snap::Format::JPEG &&
          stored.fps == 12 && stored.save && !stored.copy, "persist edits across pages");
    command(IDC_PAGE + 7);
    click(IDC_RESET);
    check(get() == original && snap::loadSettings(box.path.c_str()).fps == 12, "reset is staged");
    restarted.stop();
    auto brush = stored;
    brush.mosaicSize = 24;
    brush.fontSize = 40;
    brush.fps = 24;
    snap::rememberBrush(stored, brush, box.path.c_str());
    auto savedBrush = snap::loadSettings(box.path.c_str());
    check(savedBrush.mosaicSize == 24 && savedBrush.fontSize == 40 && savedBrush.fps == 12,
          "remember brush without resetting other preferences");
    brush.rememberStyle = false;
    snap::rememberBrush(brush, stored, box.path.c_str());
    check(snap::loadSettings(box.path.c_str()).mosaicSize == 24, "disabled brush history");
    check(!IsWindow(dlg) && (blockedByTest ? available(mods, 'Z') : available(mods | MOD_CONTROL, 'Q')),
          "exit with settings open");
}
}

void snap::showLicenses(HWND) { ++licenses; }
void snap::showHelp(HWND) { ++helpRequests; }

int main() try {
    Sandbox box;
    box.prepare();
    test(box);
    std::cout << "Tray, activation, shortcut conflicts, explicit apply, restart and exit passed.\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
