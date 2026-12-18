// Synthetic pixels, an isolated desktop, and in-memory PNG output only.
#include "app/Session.h"
#include "platform/Output.h"
#include <iostream>
#include <string_view>
#include <wincodec.h>
#include <wrl/client.h>

namespace {
using namespace snap;
using Microsoft::WRL::ComPtr;

void require(bool ok, const char* step) {
    if (!ok) throw std::runtime_error(step);
}

void drag(HWND owner, Point from, Point to) {
    SendMessageW(owner, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(from.x, from.y));
    if (from != to) SendMessageW(owner, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(to.x, to.y));
    SendMessageW(owner, WM_LBUTTONUP, 0, MAKELPARAM(to.x, to.y));
}

void finish(Session& app, WPARAM key) {
    HWND field = app.typing.field;
    require(IsWindow(field), "no text field to close");
    SendMessageW(field, WM_KEYDOWN, key, 1);
    // The editor defers destroying the native control until its key handler returns.
    MSG msg{};
    while (PeekMessageW(&msg, app.owner, WM_APP, 0xbfff, PM_REMOVE)) DispatchMessageW(&msg);
    require(!app.typing.field && !IsWindow(field), "editor did not close");
}

void checkPng(const Image& image) {
    auto bytes = encodePng(image);
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapSource> bgra;
    require(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(factory->CreateStream(&stream)) &&
            SUCCEEDED(stream->InitializeFromMemory(bytes.data(), DWORD(bytes.size()))) &&
            SUCCEEDED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) &&
            SUCCEEDED(decoder->GetFrame(0, &frame)) &&
            SUCCEEDED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, frame.Get(), &bgra)), "decode PNG");
    UINT w{}, h{};
    require(SUCCEEDED(bgra->GetSize(&w, &h)) && w == UINT(image.width) && h == UINT(image.height),
            "PNG changed crop dimensions");
    Image decoded(w, h);
    require(SUCCEEDED(bgra->CopyPixels(nullptr, w * 4, w * h * 4,
                                       reinterpret_cast<BYTE*>(decoded.pixels.data()))) &&
            decoded.pixels == image.pixels, "PNG lost marked pixels");
}

void exercise() {
    Session app;
    constexpr Rect area{0, 0, 1280, 900}, crop{80, 70, 880, 610};
    auto screen = std::make_unique<Screen>(area, area);
    screen->frozen = std::make_shared<Surface>(area.w(), area.h());
    screen->pitch = area.w();
    std::fill_n(screen->frozen->data, area.w() * area.h(), 0xffd4daeau);
    app.screens.push_back(std::move(screen));
    app.open();
    drag(app.owner, crop.origin(), {crop.r, crop.b});
    require(app.crop == crop, "select synthetic region");
    const auto original = app.image(false);

    BYTE keys[256]{};
    require(SetKeyboardState(keys) != FALSE, "initialize thread keyboard state");
    SendMessageW(app.owner, WM_KEYDOWN, 'T', 1);
    require(app.tool == Tool::Text, "T did not select the text tool");
    constexpr Point at{160, 130};
    drag(app.owner, at, at);
    HWND field = app.typing.field;
    require(field && IsWindowVisible(field) && GetParent(field) == app.owner, "click did not open inline editor");
    for (auto ch : std::wstring_view(L"中文标注")) SendMessageW(field, WM_CHAR, ch, 1);
    keys[VK_SHIFT] = 0x80;
    require(SetKeyboardState(keys) != FALSE, "hold Shift");
    SendMessageW(field, WM_KEYDOWN, VK_RETURN, 1);
    SendMessageW(field, WM_CHAR, VK_RETURN, 1);
    keys[VK_SHIFT] = 0;
    require(SetKeyboardState(keys) != FALSE, "release Shift");
    for (auto ch : std::wstring_view(L"第二行 42")) SendMessageW(field, WM_CHAR, ch, 1);
    require(SendMessageW(field, EM_GETLINECOUNT, 0, 0) == 2 && !app.doc.undoable(), "Shift+Enter broke draft");
    finish(app, VK_RETURN);
    constexpr auto text = L"中文标注\r\n第二行 42";
    require(app.doc.items.size() == 1 && app.doc.items[0]->kind == Tool::Text &&
            app.doc.items[0]->text == text, "Enter did not commit Chinese multiline text");
    const auto bounds = app.doc.items[0]->bounds();
    require(bounds.origin() == at && bounds.valid(), "text position changed");
    const auto first = app.image(true);
    const auto hasInk = [&](const Image& img, Rect box) {
        for (int y = box.t; y < box.b; ++y) for (int x = box.l; x < box.r; ++x) {
            auto i = (y - crop.t) * crop.w() + (x - crop.l);
            if (img.pixels.at(i) != original.pixels.at(i)) return true;
        }
        return false;
    };
    const int mid = (bounds.t + bounds.b) / 2;
    require(hasInk(first, {bounds.l, bounds.t, bounds.r, mid}) &&
            hasInk(first, {bounds.l, mid, bounds.r, bounds.b}), "both lines must be rendered");
    app.command(CmdUndo);
    require(app.doc.items.empty() && app.image(true).pixels == original.pixels, "undo text");
    app.command(CmdRedo);
    require(app.image(true).pixels == first.pixels, "redo text");

    constexpr Point blank{660, 450};
    drag(app.owner, blank, blank);
    require(SetWindowTextW(app.typing.field, L"放弃新增") != FALSE, "second field");
    finish(app, VK_ESCAPE);
    require(app.doc.items.size() == 1 && app.image(true).pixels == first.pixels, "Esc kept draft");
    app.command(CmdSelect);
    const auto hit = at + Point{8, 8};
    constexpr Point shift{260, 140};
    drag(app.owner, hit, hit + shift);
    const auto moved = app.image(true);
    require(app.doc.items.size() == 1 && app.doc.items[0]->bounds() == bounds.moved(shift) &&
            !hasInk(moved, bounds) && hasInk(moved, bounds.moved(shift)), "move text without leaving a ghost");
    const auto edit = [&](const wchar_t* replacement, WPARAM key) {
        const auto point = hit + shift;
        SendMessageW(app.owner, WM_LBUTTONDBLCLK, MK_LBUTTON, MAKELPARAM(point.x, point.y));
        SendMessageW(app.owner, WM_LBUTTONUP, 0, MAKELPARAM(point.x, point.y));
        wchar_t value[64]{};
        require(app.typing.field && GetWindowTextW(app.typing.field, value, 64) &&
                std::wstring_view(value) == text, "double-click did not recover original text");
        require(SetWindowTextW(app.typing.field, replacement) != FALSE, "replace text");
        finish(app, key);
    };
    edit(L"放弃修改", VK_ESCAPE);
    require(app.image(true).pixels == moved.pixels, "Esc lost previous text");
    edit(L"重新编辑", VK_RETURN);
    const auto edited = app.image(true);
    require(app.doc.items.size() == 1 && app.doc.items[0]->text == L"重新编辑" &&
            app.doc.items[0]->bounds().origin() == at + shift && edited.pixels != moved.pixels,
            "in-place edit created a duplicate or moved the text");
    checkPng(edited);
    app.command(CmdUndo);
    require(app.image(true).pixels == moved.pixels, "undo replacement");
    app.command(CmdUndo);
    require(app.image(true).pixels == first.pixels, "undo move after cancelled edit");
    app.command(CmdRedo);
    app.command(CmdRedo);
    require(app.image(true).pixels == edited.pixels && app.image(false).pixels == original.pixels,
            "redo or immutable source image");
}
}

int wmain() try {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto name = L"LightSnapText_" + std::to_wstring(GetCurrentProcessId());
    HDESK previous = GetThreadDesktop(GetCurrentThreadId());
    HDESK desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    require(desktop && SetThreadDesktop(desktop), "private desktop");
    require(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "initialize COM");
    exercise();
    CoUninitialize();
    SetThreadDesktop(previous);
    CloseDesktop(desktop);
    std::cout << "Chinese text, Shift+Enter, editing, history and PNG export passed.\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
