// Launch this test on a private desktop with a linked synthetic frame source.
#include "app/Session.h"
#include "live/Panel.h"
#include "platform/Output.h"
#include <filesystem>
#include <iostream>
#include <wincodec.h>
#include <wrl/client.h>
#include <dwmapi.h>
#include <atomic>
#include <thread>

namespace {
using namespace snap;
namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

constexpr Rect selection{60, 60, 540, 540};
constexpr int width = 480, height = 480, step = 240, steps = 10;
Image page(width, height + steps * step);
enum class Action { Cancel, Finish, Keep, Discard };
Action action{};
int frame = 0;
bool responded = false;
ULONGLONG deadline{};

void require(bool ok, const char* text) {
    if (!ok) throw std::runtime_error(text);
}

BOOL CALLBACK drive(HWND hwnd, LPARAM source) {
    wchar_t cls[80]{};
    GetClassNameW(hwnd, cls, 80);
    if (!IsWindowVisible(hwnd)) return TRUE;
    if (!wcscmp(cls, L"#32770")) {
        if ((action != Action::Keep && action != Action::Discard) || !GetDlgItem(hwnd, IDYES)) {
            std::cerr << "Unexpected dialog during scroll capture\n";
            ExitProcess(4);
        }
        responded = true;
        PostMessageW(hwnd, WM_COMMAND, action == Action::Discard ? IDYES : IDNO, 0);
    } else if (!wcscmp(cls, L"LightSnap.Live.v1") && !responded) {
        wchar_t label[80]{};
        GetDlgItemTextW(hwnd, live::StatusLine, label, 80);
        const auto expected = L"480 × " + std::to_wstring(height + frame * step) + L" px";
        if (expected != label) return TRUE;
        if (frame == (action == Action::Cancel ? 1 : steps)) {
            HWND button = GetDlgItem(hwnd, action == Action::Cancel ? live::Cancel : live::Stop);
            if (!button || !IsWindowEnabled(button)) return TRUE;
            responded = PostMessageW(button, BM_CLICK, 0, 0) != FALSE;
        } else {
            ++frame;
            RedrawWindow(reinterpret_cast<HWND>(source), nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        }
    }
    return TRUE;
}

LRESULT CALLBACK pageProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        SetDIBitsToDevice(dc, 0, 0, width, height, 0, 0, 0, height,
                          page.pixels.data() + frame * step * width, &info, DIB_RGB_COLORS);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_TIMER) {
        if (GetTickCount64() > deadline) {
            std::cerr << "Timeout waiting for page " << frame << '\n';
            ExitProcess(3);
        }
        EnumThreadWindows(GetCurrentThreadId(), drive, reinterpret_cast<LPARAM>(hwnd));
        return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

void runAction(Session& app, HWND source, Action operation) {
    action = operation;
    responded = false;
    deadline = GetTickCount64() + 9000;
    require(SetTimer(source, 1, 40, nullptr) != 0, "start fixture timer");
    if (operation == Action::Cancel || operation == Action::Finish) {
        frame = 0;
        RedrawWindow(source, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        SendMessageW(app.owner, WM_COMMAND, CmdScroll, 0);
    } else {
        SendMessageW(app.owner, WM_RBUTTONUP, 0, 0);
    }
    KillTimer(source, 1);
    require(responded && !app.ending && IsWindowVisible(app.owner), "action did not restore editor");
}

void drag(HWND owner, Point from, Point to) {
    SendMessageW(owner, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(from.x, from.y));
    SendMessageW(owner, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(to.x, to.y));
    SendMessageW(owner, WM_LBUTTONUP, 0, MAKELPARAM(to.x, to.y));
}

void checkPng(const Image& expected, const fs::path& file) {
    output::savePng(file.wstring(), expected);
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> decoded;
    ComPtr<IWICBitmapSource> bgra;
    require(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(factory->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ,
                                                        WICDecodeMetadataCacheOnLoad, &decoder)) &&
            SUCCEEDED(decoder->GetFrame(0, &decoded)) &&
            SUCCEEDED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, decoded.Get(), &bgra)),
            "J12 PNG decode");
    UINT w{}, h{};
    require(SUCCEEDED(bgra->GetSize(&w, &h)) && w == UINT(page.width) && h == UINT(page.height),
            "E09 export changed dimensions");
    Image pixels(w, h);
    require(SUCCEEDED(bgra->CopyPixels(nullptr, w * 4, w * h * 4, reinterpret_cast<BYTE*>(pixels.pixels.data())))
            && pixels.pixels == expected.pixels, "J12 PNG content");
}

void checkZoom(Session& app, const fs::path& file) {
    const Rect viewport = app.viewport();
    const Point anchor{viewport.l + viewport.w() / 2, viewport.t + viewport.h() / 2};
    auto& view = *app.scroll;
    require(RedrawWindow(app.owner, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW) &&
            view.backBuffer && view.bufferArea == app.primary().area, "missing editor back buffer");
    const auto* buffer = view.backBuffer.get();
    const auto bitmap = GetCurrentObject(buffer->dc, OBJ_BITMAP);
    auto present = [&] {
        require(GetUpdateRect(app.owner, nullptr, FALSE) && UpdateWindow(app.owner) &&
                !GetUpdateRect(app.owner, nullptr, FALSE) && GdiFlush(), "missing editor repaint");
        require(view.backBuffer.get() == buffer && bitmap && GetCurrentObject(buffer->dc, OBJ_BITMAP) == bitmap,
                "zoom recreated the screen buffer");
    };
    auto wheel = [&](int delta, int flags) {
        SendMessageW(app.owner, WM_MOUSEWHEEL, MAKEWPARAM(flags, delta), MAKELPARAM(anchor.x, anchor.y));
        present();
    };
    const int previous = view.offset.y;
    wheel(-120, 0);
    require(view.offset.y < previous, "J12 scroll viewport");
    for (int repeat = 0; repeat < 6; ++repeat) {
        wheel(120, MK_CONTROL);
        require(view.zoom == 1.25f, "J12 zoom in");
        wheel(-120, MK_CONTROL);
        require(view.zoom == 1.f, "J12 zoom out");
    }
    Image reference;
    app.command(CmdBox);
    app.style = {0xf7352c, 4};
    for (const float scale : {.5f, 1.f, 2.f}) {
        // The interactive wheel uses factors of 1.25. Seed each exact E09
        // test scale, then use the real viewport fitting and mouse handlers.
        view.zoom = scale;
        view.offset = anchor - Point{int(240 * scale), int(2048 * scale)};
        app.zoom(0, anchor);
        const auto point = [&](int x, int y) {
            return view.offset + Point{int(x * scale), int(y * scale)};
        };
        const auto start = point(180, 2008), end = point(300, 2088);
        require(viewport.has(start) && viewport.has(end), "E09 test points out of viewport");
        drag(app.owner, start, end);
        require(app.doc.items.size() == 1 && app.doc.items[0]->bounds() == Rect{180, 2008, 300, 2088},
                "E09 wrong image coordinates");
        present();
        const Point edge = point(180, 2048);
        const auto index = edge.y * view.bufferArea.w() + edge.x;
        require((buffer->data[index] & 0xffffffu) == app.style.rgb,
                "E09 preview offset");
        HDC dc = GetDC(app.owner);
        const COLORREF shown = GetPixel(dc, edge.x, edge.y);
        SendMessageW(app.owner, WM_ERASEBKGND, reinterpret_cast<WPARAM>(dc), 0);
        const COLORREF retained = GetPixel(dc, edge.x, edge.y);
        ReleaseDC(app.owner, dc);
        require(shown == RGB(0xf7,0x35,0x2c) && shown == retained, "preview cleared between zoom frames");
        const auto marked = app.image(true);
        require(marked.pixels[2048 * width + 180] == (0xff000000u | app.style.rgb) &&
                marked.pixels[2048 * width + 240] == page.pixels[2048 * width + 240],
                "E09 stroke or original pixel missing");
        if (reference.pixels.empty()) reference = marked;
        else require(marked.pixels == reference.pixels, "E09 zoom changed exported pixels");
        checkPng(marked, file);
        require(app.image(false).pixels == page.pixels, "J12 original long image changed");
        app.command(CmdUndo);
        present();
        require((buffer->data[index] & 0xffffffu) != app.style.rgb, "undo left a stale stroke in the preview");
        require(app.image(true).pixels == page.pixels, "J12 undo not isolated");
    }
    app.command(CmdRedo);
    app.command(CmdMove);
    require(app.tool == Tool::Move && app.image(true).pixels == reference.pixels,
            "J12 leaving tool lost edits");
}

void exercise(const fs::path& folder) {
    unsigned seed = 5321;
    for (auto& pixel : page.pixels) {
        seed = seed * 1664525u + 1013904223u;
        pixel = 0xff000000u | (seed >> 8);
    }
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"LightSnap.Test.Page";
    wc.lpfnWndProc = pageProc;
    require(RegisterClassW(&wc) != 0, "register page");
    HWND source = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP,
                                  selection.l, selection.t, width, height, nullptr, nullptr, wc.hInstance, nullptr);
    require(source != nullptr, "synthetic window");
    ShowWindow(source, SW_SHOWNOACTIVATE);
    Session app;
    Settings settings;
    settings.theme = 1;
    settings.scrollEdit = true;
    settings.notify = settings.save = settings.copy = false;
    app.testSession = true;
    app.configure(settings);
    const Rect area{0, 0, 1280, 960};
    auto screen = std::make_unique<Screen>(area, area);
    screen->frozen = std::make_shared<Surface>(area.w(), area.h());
    screen->pitch = area.w();
    std::fill_n(screen->frozen->data, area.w() * area.h(), 0xffd4daeau);
    app.screens.push_back(std::move(screen));
    app.open();
    drag(app.owner, selection.origin(), {selection.r, selection.b});
    app.command(CmdArrow);
    drag(app.owner, {90, 95}, {320, 240});
    app.command(CmdMove);
    const auto original = app.image(false);
    const auto marked = app.image(true);
    require(app.crop == selection && marked.pixels != original.pixels, "J12 initial selection");
    runAction(app, source, Action::Cancel);
    require(!app.scroll && app.crop == selection && app.image(true).pixels == marked.pixels,
            "J12 cancelled scroll lost frozen document");
    runAction(app, source, Action::Finish);
    require(app.scroll && app.doc.items.empty() && app.image(false).pixels == page.pixels,
            "J12 long editor did not receive stitched image");
    checkZoom(app, folder / L"long.png");
    runAction(app, source, Action::Keep);
    require(app.scroll && app.doc.items.size() == 1, "J12 confirmation discarded edits");
    runAction(app, source, Action::Discard);
    require(!app.scroll && app.crop == selection && app.image(true).pixels == marked.pixels,
            "J12 frozen annotations not restored");
    app.command(CmdUndo);
    require(app.image(true).pixels == original.pixels, "J12 original undo history lost");
    app.command(CmdRedo);
    require(app.image(true).pixels == marked.pixels, "J12 original redo history lost");
    app.key(VK_ESCAPE);
    require(app.ending, "Esc with selection and annotations must end the capture session directly");
    DestroyWindow(source);
}

// Opt in on an unlocked desktop. Sample one point in the synthetic page at
// compositor refresh times. Both zoom levels must cover it with a green stripe.
// The gray editor background must never appear between two positions.
void checkPresentation() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    require(GetSystemMetrics(SM_CXSCREEN)>=1080 && GetSystemMetrics(SM_CYSCREEN)>=860,
            "desktop needs at least 1080x860 pixels");
    Session app;
    Settings options;
    options.theme=1;
    options.save=options.copy=options.notify=false;
    app.testSession=true;
    app.configure(options);
    const Rect area{40,40,1040,840};
    app.screens.push_back(std::make_unique<Screen>(area,area));
    app.open(false);
    app.crop=selection;
    auto& view=app.scroll.emplace();
    view.screen=app.screens.front().get();
    view.image=Image(640,12000);
    for(int y=0;y<view.image.height;++y) {
        auto row=view.image.pixels.data()+y*640;
        std::fill_n(row,640,y/60%2?0xff0a9862u:0xff0acc72u);
    }
    auto vp=app.viewport();
    Point center{(vp.l+vp.r)/2,(vp.t+vp.b)/2};
    view.offset={vp.l,vp.t-4600};
    app.zoom(0,center);
    app.show(true);
    app.refresh();
    require(UpdateWindow(app.owner) && SUCCEEDED(DwmFlush()),"compositor not ready");
    std::atomic_bool ready=false;
    int count=0,blank=0;
    bool first=false,second=false;
    std::jthread sample([&](std::stop_token stop) {
        auto screen=GetDC(nullptr);
        ready=true;
        while(screen && !stop.stop_requested() && SUCCEEDED(DwmFlush())) {
            COLORREF rgb=GetPixel(screen,center.x,center.y);
            ++count;
            if(GetRValue(rgb)>50 || GetGValue(rgb)<115) ++blank;
            else if(GetGValue(rgb)<175) first=true;
            else second=true;
        }
        if(screen) ReleaseDC(nullptr,screen);
    });
    while(!ready) Sleep(1);
    for(int i=0;i<48;++i) {
        const int phase=i%8;
        const bool zoom=phase==0 || phase==4;
        const int delta=zoom?(phase==0?120:-120):(i<24?-120:120);
        SendMessageW(app.owner,WM_MOUSEWHEEL,MAKEWPARAM(zoom?MK_CONTROL:0,delta),
                     MAKELPARAM(center.x,center.y));
        require(UpdateWindow(app.owner) && SUCCEEDED(DwmFlush()),"present scroll frame");
        Sleep(10);
    }
    sample.request_stop();
    sample.join();
    app.show(false);
    std::cout << "Long preview: " << count << " display samples, " << blank
              << " missing or obscured, both stripes visible: " << (first && second) << '\n';
    require(count>=10 && !blank && first && second,"blank or occluded preview");
}

struct Sandbox {
    std::wstring name = L"LightSnapEditor_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
                        std::to_wstring(GetTickCount64());
    fs::path folder = fs::temp_directory_path() / name;
    HDESK desktop{};
    bool created = false;
    ~Sandbox() {
        if (desktop) CloseDesktop(desktop);
        if (!created) return;
        DeleteFileW((folder / L"long.png").c_str());
        RemoveDirectoryW(folder.c_str());
    }
    void run(const fs::path& exe) {
        created = fs::create_directory(folder);
        require(created, "temporary directory");
        desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
        require(desktop != nullptr, "private desktop");
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.lpDesktop = name.data();
        PROCESS_INFORMATION child{};
        auto command = L"\"" + exe.wstring() + L"\" --private";
        require(CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                               folder.c_str(), &si, &child) != FALSE, "launch private test");
        CloseHandle(child.hThread);
        const DWORD wait = WaitForSingleObject(child.hProcess, 25000);
        if (wait == WAIT_TIMEOUT) {
            TerminateProcess(child.hProcess, 3);
            WaitForSingleObject(child.hProcess, 2000);
        }
        DWORD code = 1;
        GetExitCodeProcess(child.hProcess, &code);
        CloseHandle(child.hProcess);
        require(wait == WAIT_OBJECT_0 && code == 0, "private long editor failed");
    }
};
} // namespace

int wmain(int argc, wchar_t** argv) try {
    if(argc==2 && std::wstring_view(argv[1])==L"--desktop-preview") {
        checkPresentation();
        return 0;
    }
    if (argc == 2 && std::wstring_view(argv[1]) == L"--private") {
        wchar_t desktop[128]{};
        DWORD size{};
        require(GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME,
                    desktop, sizeof(desktop), &size) && std::wstring_view(desktop).starts_with(L"LightSnapEditor_") &&
                fs::current_path().filename() == desktop, "private session required");
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        require(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "COM initialization");
        exercise(fs::current_path());
        CoUninitialize();
    } else {
        require(argc == 1, "usage: long_editor");
        Sandbox{}.run(fs::absolute(argv[0]));
        std::cout << "J12/E09: scroll cancel, 480x2880 edit, 50/100/200% PNG and history passed.\n";
    }
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
