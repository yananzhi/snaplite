// Run each capture on its own non-input desktop. The linked output adapter
// also rejects clipboard opens, including if the save-only preference regresses.
#include "app/Session.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <objbase.h>
#include <string_view>
#include <webp/decode.h>

#ifndef SNAP_TEST_DESKTOP
#error This fixture requires the isolated clipboard adapter.
#endif

namespace {
namespace fs = std::filesystem;
using namespace snap;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

struct Sandbox {
    fs::path folder;
    Sandbox() {
        GUID id{};
        wchar_t unique[40]{};
        require(SUCCEEDED(CoCreateGuid(&id)) && StringFromGUID2(id, unique, 40), "test identifier");
        folder = fs::temp_directory_path() / (std::wstring(L"LightSnap-Quick-") + unique);
        require(fs::create_directory(folder), "temporary output root");
    }
    ~Sandbox() {
        std::error_code error;
        fs::remove_all(folder, error);
    }
};

uint32_t pixel(int x, int y) {
    return 0xff000000u | ((x * 173u + y * 99041u) & 0x00ffffffu);
}

void checkFile(const fs::path& file, const Image& expected) {
    std::ifstream input(file, std::ios::binary);
    require(input.good(), "missing WebP in configured directory");
    std::vector<BYTE> bytes{std::istreambuf_iterator<char>(input), {}};
    WebPBitstreamFeatures features{};
    require(WebPGetFeatures(bytes.data(), bytes.size(), &features) == VP8_STATUS_OK &&
            features.format == 2 && features.width == expected.width && features.height == expected.height,
            "unexpected WebP compression or dimensions");
    Image decoded(features.width, features.height);
    require(WebPDecodeBGRAInto(bytes.data(), bytes.size(), reinterpret_cast<BYTE*>(decoded.pixels.data()),
                               decoded.pixels.size() * 4, decoded.width * 4) &&
            decoded.pixels == expected.pixels, "saved pixels do not match the selected image");
}

void drag(HWND window, Rect rect, std::wstring_view modifier = {}) {
    const LPARAM end = MAKELPARAM(rect.r, rect.b);
    SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(rect.l, rect.t));
    SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, end);
    if (modifier == L"E") SendMessageW(window, WM_KEYDOWN, 'E', 1);
    SendMessageW(window, WM_LBUTTONUP, modifier == L"Ctrl" ? MK_CONTROL : 0, end);
}

void exercise(const fs::path& root, std::wstring_view mode) {
    const auto dir = root / L"自选 截图目录";
    Settings prefs;
    prefs.directory = dir.wstring();
    prefs.pattern = L"快捷截图";
    prefs.theme = 1;
    prefs.copy = prefs.notify = false;
    prefs.save = prefs.webpLossless = true;
    prefs.format = Format::WebP;
    Session app;
    app.testSession = true;
    app.configure(prefs);
    app.forceEdit = false;
    constexpr Rect area{0, 0, 1200, 860};
    auto screen = std::make_unique<Screen>(area, area);
    screen->frozen = std::make_shared<Surface>(area.w(), area.h());
    screen->pitch = area.w();
    for (int y = 0; y < area.h(); ++y)
        for (int x = 0; x < area.w(); ++x)
            screen->frozen->data[y * area.w() + x] = pixel(x, y);
    app.screens.push_back(std::move(screen));
    app.open();

    BYTE state[256]{};
    require(SetKeyboardState(state) != FALSE, "clear modifiers on fixture thread");
    Rect crop{60, 80, 437, 313};
    drag(app.owner, crop, mode);
    require(app.crop == crop && !app.ending && fs::is_empty(root), "early output or wrong selection");
    MSG msg{};
    const bool automatic = mode == L"quick";
    if (automatic) {
        require(PeekMessageW(&msg, app.owner, WM_COMMAND, WM_COMMAND, PM_REMOVE) &&
                LOWORD(msg.wParam) == CmdDone, "release did not queue quick capture");
    } else {
        const auto editing = [&] {
            HWND tools = FindWindowW(L"LightSnap.ToolStrip", nullptr);
            require(!PeekMessageW(&msg, app.owner, WM_COMMAND, WM_COMMAND, PM_NOREMOVE) &&
                    !app.ending && IsWindowVisible(tools) && fs::is_empty(root),
                    "selection should stay editable without writing a file");
        };
        editing();
        crop = {480, 100, 935, 465};
        drag(app.owner, crop);
        require(app.crop == crop, "could not reselect");
        editing();
        SendMessageW(app.owner, WM_KEYDOWN, 'R', 1);
        drag(app.owner, {510, 150, 830, 327});
        require(app.doc.items.size() == 1, "rectangle missing");
        editing();
    }

    const auto expected = app.image(true);
    require(expected.width == crop.w() && expected.height == crop.h(), "selection dimensions");
    bool marked = false;
    for (int y = 0; y < crop.h(); ++y) {
        for (int x = 0; x < crop.w(); ++x) {
            const auto actual = expected.pixels[y * crop.w() + x];
            if (actual == pixel(x + crop.l, y + crop.t)) continue;
            require(!automatic && x + crop.l >= 505 && x + crop.l <= 835 &&
                    y + crop.t >= 145 && y + crop.t <= 332, "wrong frozen source pixels");
            marked = true;
        }
    }
    require(automatic || marked, "missing edited pixels");
    if (automatic) DispatchMessageW(&msg);
    else SendMessageW(app.owner, WM_KEYDOWN, VK_RETURN, 1);
    require(app.ending && !IsWindowVisible(app.owner) && app.pending.path.empty(),
            "save-only capture did not finish");
    checkFile(dir / L"快捷截图.webp", expected);
    require(std::distance(fs::directory_iterator(dir), fs::directory_iterator{}) == 1, "duplicate output");
}

void runPrivate(std::wstring_view mode) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto name = L"LightSnapQuick_" + std::to_wstring(GetCurrentProcessId()) +
                      L"_" + std::to_wstring(GetTickCount64());
    const auto previous = GetThreadDesktop(GetCurrentThreadId());
    HDESK desk = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    require(desk && SetThreadDesktop(desk), "private desktop");
    require(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "COM");
    Sandbox sandbox;
    exercise(sandbox.folder, mode);
    CoUninitialize();
    SetThreadDesktop(previous);
    CloseDesktop(desk);
}
} // namespace

int wmain(int argc, wchar_t** argv) try {
    if (argc == 2) {
        runPrivate(argv[1]);
        return 0;
    }
    require(argc == 1, "unexpected arguments");
    wchar_t exe[32768]{};
    require(GetModuleFileNameW(nullptr, exe, 32768) != 0, "test executable");
    // Match the application's one-session-per-process lifecycle.
    for (auto mode : {L"quick", L"Ctrl", L"E"}) {
        std::wstring command = L"\"" + std::wstring(exe) + L"\" " + mode;
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION child{};
        require(CreateProcessW(exe, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                               &startup, &child), "start capture fixture");
        CloseHandle(child.hThread);
        const auto result = WaitForSingleObject(child.hProcess, 7000);
        if (result == WAIT_TIMEOUT) TerminateProcess(child.hProcess, 3);
        DWORD exitCode = 1;
        GetExitCodeProcess(child.hProcess, &exitCode);
        CloseHandle(child.hProcess);
        if (result != WAIT_OBJECT_0 || exitCode != 0) {
            std::wcerr << L"Capture failed in " << mode << L" mode\n";
            return 1;
        }
    }
    std::cout << "Quick capture, Ctrl and E editing, reselection and WebP output passed.\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
