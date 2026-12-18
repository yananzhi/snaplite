// Exercise the real IFileSaveDialog on a non-input desktop. All input is
// addressed to controls of a white-frame SnapFixture process.
#include "Fixture.h"
#include "ui/ToolStrip.h"
#include <commctrl.h>
#include <fstream>
#include <iostream>
#include <vector>
#include <wincodec.h>
#include <wrl/client.h>

namespace {
using namespace fixture;
using Microsoft::WRL::ComPtr;

bool owned(HWND window, const Child& app) {
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    return pid == app.p.dwProcessId;
}

std::wstring readText(HWND window) {
    wchar_t text[1024]{};
    DWORD_PTR copied{};
    if (!SendMessageTimeoutW(window, WM_GETTEXT, 1024, reinterpret_cast<LPARAM>(text),
                             SMTO_ABORTIFHUNG | SMTO_BLOCK, 800, &copied)) return {};
    return text;
}

HWND fileNameEdit(const Child& app, HWND dialog) {
    struct Query { const Child& app; HWND result{}; } query{app};
    EnumChildWindows(dialog, [](HWND child, LPARAM l) -> BOOL {
        auto& search = *reinterpret_cast<Query*>(l);
        wchar_t cls[40]{};
        GetClassNameW(child, cls, 40);
        if (_wcsicmp(cls, L"Edit") || GetDlgCtrlID(child) != 1001 ||
            !IsWindowVisible(child) || !owned(child, search.app)) return TRUE;
        const auto name = readText(child);
        if (name.starts_with(L"截图_") && name.ends_with(L".png")) {
            search.result = child;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&query));
    return query.result;
}

HWND requestSave(const Child& app, HWND overlay) {
    check(owned(overlay, app), "lost fixture window");
    post(overlay, WM_COMMAND, snap::CmdSaveAs);
    HWND dialog{};
    await("save dialog or filename missing", [&] {
        dialog = app.find(L"#32770");
        return dialog && readText(dialog) == L"保存截图" && GetWindow(dialog, GW_OWNER) == overlay &&
               IsWindowEnabled(dialog) && fileNameEdit(app, dialog);
    }, 6000);
    return dialog;
}

void select(HWND window) {
    post(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(40, 60));
    post(window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(297, 191));
    post(window, WM_LBUTTONUP, 0, MAKELPARAM(297, 191));
}

struct Targets {
    const fs::path folder;
    const fs::path first, retry;
    const std::string initial = "LightSnap fixture contents";

    explicit Targets(const Sandbox& box)
        : folder(box.root / L"合成选区 测试"), first(folder / L"原文件 测试.png"),
          retry(folder / L"另存 路径.png") {
        check(folder.is_absolute() && fs::create_directory(folder), "new test directory required");
    }
    void prepare() const {
        for (auto path : {first, retry}) {
            std::ofstream out(path, std::ios::binary);
            out << initial;
            out.close();
            check(out.good(), "create test target");
        }
    }
    void verifyOriginal(const fs::path& path) const {
        check((path == first || path == retry) && fs::canonical(path).parent_path() == fs::canonical(folder) &&
              fs::is_regular_file(path) && fs::hard_link_count(path) == 1 &&
              (GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) == 0, "invalid test path");
        std::ifstream in(path, std::ios::binary);
        std::string actual(std::istreambuf_iterator<char>(in), {});
        check(actual == initial, "test target overwritten unexpectedly");
    }
    ~Targets() {
        DeleteFileW(first.c_str());
        DeleteFileW(retry.c_str());
        RemoveDirectoryW(folder.c_str());
    }
};

void submit(const Child& app, HWND overlay, const Targets& targets, const fs::path& file, bool overwrite) {
    targets.verifyOriginal(file);
    const HWND dialog = requestSave(app, overlay);
    const HWND edit = fileNameEdit(app, dialog);
    DWORD_PTR accepted{};
    check(edit && owned(edit, app) && IsChild(dialog, edit) &&
          SendMessageTimeoutW(edit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(file.c_str()),
                              SMTO_ABORTIFHUNG | SMTO_BLOCK, 1000, &accepted) && accepted,
          "could not set test filename");
    check(WaitForInputIdle(app.p.hProcess, 2000) == 0 && owned(dialog, app) && owned(edit, app) &&
          IsChild(dialog, edit) && readText(edit) == file.wstring(), "filename changed before submission");
    post(dialog, WM_COMMAND, IDOK);
    HWND prompt{};
    await("overwrite confirmation missing", [&] {
        prompt = app.find(L"#32770");
        return prompt && prompt != dialog && GetWindow(prompt, GW_OWNER) == dialog &&
               !IsWindowEnabled(dialog) && IsWindowEnabled(prompt);
    });
    targets.verifyOriginal(file);
    const auto caption = readText(prompt);
    check(caption == L"确认另存为" || caption == L"Confirm Save As", "unexpected prompt");
    check(owned(prompt, app) && owned(edit, app) && readText(edit) == file.wstring(),
          "unexpected overwrite destination");
    post(prompt, GetDlgItem(prompt, IDNO) ? WM_COMMAND : TDM_CLICK_BUTTON, overwrite ? IDYES : IDNO);
    await("dismiss overwrite prompt", [&] { return !IsWindow(prompt); });
    if (!overwrite) {
        await("return to save dialog", [&] { return IsWindowEnabled(dialog) != FALSE; });
        post(dialog, WM_COMMAND, IDCANCEL);
    }
    await("save dialog not closed", [&] { return !IsWindow(dialog); });
}

void verifyWhitePng(const fs::path& file, UINT expectedWidth, UINT expectedHeight) {
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapSource> bgra;
    GUID format{};
    UINT w{}, h{};
    check(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                     IID_PPV_ARGS(&factory))) &&
          SUCCEEDED(factory->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ,
                                                      WICDecodeMetadataCacheOnLoad, &decoder)) &&
          SUCCEEDED(decoder->GetContainerFormat(&format)) && format == GUID_ContainerFormatPng &&
          SUCCEEDED(decoder->GetFrame(0, &frame)) &&
          SUCCEEDED(frame->GetSize(&w, &h)) && w == expectedWidth && h == expectedHeight &&
          SUCCEEDED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, frame.Get(), &bgra)),
          "invalid PNG or selection size");
    std::vector<DWORD> pixels(w * h);
    check(SUCCEEDED(bgra->CopyPixels(nullptr, w * 4, w * h * 4, reinterpret_cast<BYTE*>(pixels.data()))),
          "read PNG pixels");
    for (DWORD pixel : pixels) check(pixel == 0xffffffffu, "unexpected overlay or non-white pixel");
}

void exercise(Sandbox& box) {
    Targets targets(box);
    targets.prepare();
    check(!fs::exists(box.root / L"SnapOcr.exe") && !fs::exists(box.root / L"SnapLive.dll"), "sidecar present");
    Child app(box);
    const HWND overlay = app.ready();
    select(overlay);
    submit(app, overlay, targets, targets.first, false);
    targets.verifyOriginal(targets.first);
    check(app.ready() == overlay, "overlay lost on cancel");
    std::cout << "Overwrite refused. Original intact." << std::endl;
    {
        // Allow read/write probes but deny deletion, so the final atomic
        // replacement fails while the original bytes stay readable.
        HANDLE lock = CreateFileW(targets.first.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                  nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        check(lock != INVALID_HANDLE_VALUE, "test target lock");
        std::unique_ptr<void, decltype(&CloseHandle)> hold(lock, &CloseHandle);
        submit(app, overlay, targets, targets.first, true);
        HWND warning{};
        await("missing write failure warning", [&] {
            warning = app.find(L"#32770");
            if (!warning || GetWindow(warning, GW_OWNER) != overlay) return false;
            HWND item{};
            while ((item = FindWindowExW(warning, item, L"Static", nullptr)))
                if (readText(item).find(L"保存失败") != std::wstring::npos) return true;
            return false;
        });
        post(warning, WM_CLOSE, 0);
        await("failed to dismiss warning", [&] { return !IsWindow(warning); });
    }
    targets.verifyOriginal(targets.first);
    check(app.ready() == overlay, "overlay lost after write failure");
    std::cout << "Locked overwrite failed. Same overlay and original retained." << std::endl;
    submit(app, overlay, targets, targets.retry, true);
    app.expectExit("save retry did not exit cleanly");
    targets.verifyOriginal(targets.first);
    check(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "STA initialization");
    verifyWhitePng(targets.retry, 257, 131);
    CoUninitialize();
    for (const auto& item : fs::directory_iterator(targets.folder))
        check(item.path() == targets.first || item.path() == targets.retry, "stray temporary file");
    std::cout << "S06/I03/I04: 257x131 PNG decoded, 33667 opaque white pixels. No extensions.\n";
}

void fullScreen(Sandbox& box) {
    Targets targets(box);
    targets.prepare();
    Child app(box);
    const HWND overlay = app.ready();
    RECT rect{};
    check(GetClientRect(overlay, &rect) && rect.right > 64 && rect.bottom > 64, "screen bounds");
    const auto last = MAKELPARAM(rect.right - 1, rect.bottom - 1);
    const auto inset = MAKELPARAM(rect.right - 40, rect.bottom - 40);
    auto drag = [overlay](LPARAM from, LPARAM to) {
        post(overlay, WM_LBUTTONDOWN, MK_LBUTTON, from);
        post(overlay, WM_MOUSEMOVE, MK_LBUTTON, to);
        post(overlay, WM_LBUTTONUP, 0, to);
    };
    drag(last, 0);           // reverse selection from the last accessible pixel
    drag(last, inset);       // pull the corner handle inside
    drag(inset, last);       // resize back to the outermost pixel
    drag(last, last);        // clicking the handle must not shrink the result
    submit(app, overlay, targets, targets.retry, true);
    app.expectExit("full-screen save did not exit");
    check(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "STA initialization");
    verifyWhitePng(targets.retry, rect.right, rect.bottom);
    CoUninitialize();
    std::cout << "Full-screen reverse drag and handle resize: " << rect.right << "x" << rect.bottom
              << " white PNG, including the final column and row.\n";
}
} // namespace

int wmain(int argc, wchar_t** argv) try {
    check(argc == 2, "usage: save_dialog SnapFixture.exe");
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    Sandbox box;
    box.prepare(argv[1]);
    exercise(box);
    box.checkExit();
    fullScreen(box);
    box.checkExit();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
