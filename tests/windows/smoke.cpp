// Launch the synthetic capture build on a private desktop. Never switch the input
// desktop or inject real keystrokes. SnapFixture simulates a busy clipboard.
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include "ui/ToolStrip.h"
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
#include "Fixture.h"

namespace {
using namespace fixture;

void checkClipboard(DWORD previous) {
    const DWORD now = GetClipboardSequenceNumber();
    if (!previous || !now) {
        std::cout << "Clipboard sequence unavailable, clipboard unchanged check inconclusive.\n";
        return;
    }
    check(previous == now, "S02 clipboard sequence changed during cancellation");
    std::cout << "S02 clipboard sequence unchanged.\n";
}

void checkLaunches(Sandbox& box) {
    // All contenders exist before any entry point runs. Their scheduling
    // order must not decide which process the test drives or cleans up.
    std::array<std::unique_ptr<Child>, 5> attempts;
    for (auto& item : attempts) item = std::make_unique<Child>(box, true);
    for (auto it = attempts.rbegin(); it != attempts.rend(); ++it) (*it)->resume();
    Child* winner = nullptr;
    await("S03 concurrent launches did not settle", [&] {
        int count = 0;
        for (auto& app : attempts) {
            if (!app->running()) continue;
            ++count;
            winner = app.get();
        }
        check(count > 0, "S03 no surviving instance");
        return count == 1;
    });
    for (auto& item : attempts)
        if (item.get() != winner) item->expectExit("S03 duplicate startup failed");
    const HWND overlay = winner->ready();
    post(overlay, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(60, 50));
    post(overlay, WM_LBUTTONUP, 0, MAKELPARAM(320, 220));
    post(overlay, WM_COMMAND, snap::CmdBox);
    post(overlay, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(90, 80));
    post(overlay, WM_LBUTTONUP, 0, MAKELPARAM(240, 180));
    HWND toolbar{};
    await("S03 commit annotation", [&] {
        toolbar = winner->find(L"LightSnap.ToolStrip");
        return toolbar && IsWindowEnabled(GetDlgItem(toolbar, snap::CmdUndo));
    });
    Child again(box);
    again.expectExit("S03 duplicate during editing");
    check(box.active() == 1 && winner->running() && IsWindowVisible(overlay) &&
          winner->find(L"LightSnap.ToolStrip") == toolbar &&
          IsWindowEnabled(GetDlgItem(toolbar, snap::CmdUndo)), "S03 annotation lost on reactivation");
    post(overlay, WM_COMMAND, snap::CmdUndo);
    await("S03 undo after reactivation", [&] {
        return !IsWindowEnabled(GetDlgItem(toolbar, snap::CmdUndo)) &&
                IsWindowEnabled(GetDlgItem(toolbar, snap::CmdRedo));
    });
    post(overlay, WM_COMMAND, snap::CmdMove);
    post(overlay, WM_KEYDOWN, VK_ESCAPE);
    post(overlay, WM_KEYDOWN, VK_ESCAPE);
    winner->expectExit("S03 exit after concurrent invocations");
    box.checkExit();
    std::cout << "S03 five startup contenders, one session, annotation preserved after reactivation.\n";
}

void expectMessage(const Child& app, const wchar_t* expected, const char* label, DWORD timeout=2000,
                   bool closing=false) {
    HWND dialog = nullptr;
    await(label, [&] {
        check(app.running(), "unexpected exit while waiting for error");
        dialog = app.find(L"#32770");
        if (!dialog) return false;
        HWND item = nullptr;
        while ((item = FindWindowExW(dialog, item, L"Static", nullptr))) {
            wchar_t message[512]{};
            DWORD_PTR copied;
            if (SendMessageTimeoutW(item, WM_GETTEXT, 512, reinterpret_cast<LPARAM>(message),
                                    SMTO_ABORTIFHUNG, 250, &copied) && wcsstr(message, expected)) return true;
        }
        return false;
    }, timeout);
    if(GetDlgItem(dialog,IDNO)) post(dialog, WM_COMMAND, IDNO);
    else post(dialog, WM_CLOSE, 0);
    await("dismiss dialog", [&] { return !IsWindow(dialog); });
    if(!closing) app.ready();
}

// A real, single-file OCR panel passes the unmarked white image to this
// local test adapter. Decoding it here verifies both the crop and the pipes.
int verifyOriginal() {
    using Microsoft::WRL::ComPtr;
    auto input=GetStdHandle(STD_INPUT_HANDLE);
    auto read=[&](void* target,DWORD count) {
        auto out=static_cast<BYTE*>(target);
        while(count) {
            DWORD n=0;
            check(ReadFile(input,out,count,&n,nullptr) && n,"short request");
            out+=n;
            count-=n;
        }
    };
    DWORD size{};
    read(&size,4);
    check(size>0 && size<=16384,"bad header length");
    std::string header(size,' ');
    read(header.data(),size);
    const std::string key="\"payloadBytes\":";
    auto at=header.find(key);
    check(at!=std::string::npos,"missing payload length");
    auto bytes=std::stoul(header.substr(at+key.size()));
    check(bytes>0 && bytes<32*1024*1024,"invalid PNG size");
    std::vector<BYTE> buffer(bytes);
    auto data=buffer.data();
    read(data,bytes);
    check(SUCCEEDED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)),"COM");
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapSource> bgra;
    check(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,
                                     IID_PPV_ARGS(&wic))) &&
          SUCCEEDED(wic->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromMemory(data,bytes)) &&
          SUCCEEDED(wic->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnLoad,&decoder)) &&
          SUCCEEDED(decoder->GetFrame(0,&frame)) &&
          SUCCEEDED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA,frame.Get(),&bgra)),"decode input");
    UINT w=0,h=0;
    check(SUCCEEDED(bgra->GetSize(&w,&h)) && w==260 && h==170,"unexpected crop");
    std::vector<DWORD> pixels(w*h);
    check(SUCCEEDED(bgra->CopyPixels(nullptr,w*4,w*h*4,reinterpret_cast<BYTE*>(pixels.data()))),"pixels");
    for(DWORD pixel:pixels) check(pixel==0xffffffff,"OCR input includes annotation");
    const std::string reply=R"({"v":1,"id":1,"kind":"text","format":"utf8","payloadBytes":11})";
    size=DWORD(reply.size());
    DWORD written{};
    auto output=GetStdHandle(STD_OUTPUT_HANDLE);
    check(WriteFile(output,&size,4,&written,nullptr) &&
          WriteFile(output,reply.data(),size,&written,nullptr) &&
          WriteFile(output,"original-ok",11,&written,nullptr),"reply");
    return 0;
}

HWND brokerPanel() {
    HWND found{};
    EnumDesktopWindows(GetThreadDesktop(GetCurrentThreadId()),[](HWND w, LPARAM param) -> BOOL {
        wchar_t title[64]{}, cls[128]{};
        if(IsWindowVisible(w) && GetWindowTextW(w,title,64) && GetClassNameW(w,cls,128) &&
           wcscmp(title,L"SnapLite · 提取文字")==0 && wcsstr(cls,L"WindowsForms")) {
            *reinterpret_cast<HWND*>(param)=w;
            return FALSE;
        }
        return TRUE;
    },reinterpret_cast<LPARAM>(&found));
    return found;
}

HWND control(HWND parent, const wchar_t* fragment) {
    struct Query { const wchar_t* text; HWND found; } query{fragment,nullptr};
    EnumChildWindows(parent,[](HWND hwnd, LPARAM data) -> BOOL {
        auto& q=*reinterpret_cast<Query*>(data);
        wchar_t title[512]{};
        DWORD_PTR copied{};
        if(IsWindowVisible(hwnd) && SendMessageTimeoutW(hwnd,WM_GETTEXT,512,
           reinterpret_cast<LPARAM>(title),SMTO_ABORTIFHUNG,250,&copied) && wcsstr(title,q.text)) {
            q.found=hwnd;
            return FALSE;
        }
        return TRUE;
    },reinterpret_cast<LPARAM>(&query));
    return query.found;
}

void configuredPanel(const Child& app,HWND overlay,Sandbox& box) {
    // Settings live only in this test's private directory. The online adapter
    // intentionally points to a non-existent executable and a reserved domain.
    const auto config=box.root/L"ocr.portable.json";
    const auto extra=box.root/L"ocr-providers.json";
    const auto path=(box.root/L"Missing.exe").generic_u8string();
    const std::string missing(path.begin(),path.end());
    std::ofstream(extra)
        <<R"([{"id":"missing","mode":"local","name":"Missing","executable":")"<<missing<<R"("},)"
        <<R"({"id":"sample","mode":"online","name":"Sample","endpoint":"https://sample.invalid/ocr","executable":")"
        <<missing<<R"("}])";
    auto open=[&](const char* id,const wchar_t* text) {
        std::ofstream(config)<<"{\"selected\":\""<<id<<"\",\"timeoutSeconds\":10}";
        post(overlay,WM_COMMAND,snap::CmdOcr);
        HWND panel{};
        await("unexpected provider state",[&]{
            panel=brokerPanel();
            return panel && control(panel,text);
        },7000);
        return panel;
    };
    auto back=[&](HWND panel) {
        post(panel,WM_CLOSE,0);
        app.ready();
        await("child not released after closing panel",[&]{return box.active()==1;});
    };
    auto panel=open("off",L"文字识别已关闭");
    auto button=control(panel,L"开始识别");
    check(button && !IsWindowEnabled(button),"off started OCR");
    back(panel);
    panel=open("missing",L"只读取");
    post(control(panel,L"开始识别"),BM_CLICK,0);
    await("missing local adapter not reported",[&]{return control(panel,L"未找到识别程序")!=nullptr;});
    back(panel);
    post(overlay,WM_KEYDOWN,VK_RETURN);
    expectMessage(app,L"剪贴板正忙","selection lost after missing local adapter");
    panel=open("sample",L"提交前将确认");
    DWORD pid{};
    GetWindowThreadProcessId(panel,&pid);
    for(int i=0;i<2;++i) {
        post(control(panel,L"开始识别"),BM_CLICK,0);
        HWND prompt{};
        await("missing consent prompt",[&]{
            prompt=FindWindowW(L"#32770",L"确认联网识别");
            DWORD promptPid{};
            if(prompt) GetWindowThreadProcessId(prompt,&promptPid);
            return prompt && promptPid==pid && control(prompt,L"https://sample.invalid/ocr");
        });
        post(prompt,WM_COMMAND,IDNO);
        await("declined request not dismissed",[&]{return !IsWindow(prompt) && IsWindowEnabled(panel);});
        check(control(panel,L"提交前将确认")!=nullptr,"decline started adapter");
    }
    back(panel);
    // Keep the next launch independent of any saved user preferences.
    std::ofstream(config)<<"{}";
    fs::remove(extra);
}

void checkPanel(const Child& app,HWND overlay,Sandbox& box) {
    configuredPanel(app,overlay,box);
    post(overlay,WM_COMMAND,snap::CmdOcr);
    HWND panel{};
    await("OCR panel did not open",[&]{ return (panel=brokerPanel())!=nullptr; },9000);
    check(!IsWindowVisible(overlay),"overlay not hidden during OCR");
    ShowWindowAsync(panel,SW_MINIMIZE);
    await("minimize panel",[&]{return IsIconic(panel)!=FALSE;});
    Child duplicate(box);
    duplicate.expectExit("duplicate during OCR");
    await("second launch must restore OCR panel",[&]{return !IsIconic(panel);});
    check(IsWindow(panel),"unexpected panel exit");
    post(overlay,WM_DISPLAYCHANGE,32,MAKELPARAM(1280,720));
    // A synchronous check after a posted change is not ordered: wait for the
    // modal pump to process it before simulating the user's close.
    Sleep(120);
    check(app.running() && IsWindow(panel),"display change closed active OCR");
    post(panel,WM_CLOSE,0);
    await("panel did not close",[&]{return !IsWindow(panel);});
    expectMessage(app,L"显示器布局已改变","no recovery after display change",3000,true);
    fs::remove(box.root/L"ocr.portable.json");
}
}

int wmain(int argc, wchar_t** argv) try {
    if(argc==1 && fs::path(argv[0]).filename()==L"adapter.exe") return verifyOriginal();
    check((argc == 2 || argc == 3) && fs::path(argv[1]).filename() == L"SnapFixture.exe",
          "usage: windows_smoke SnapFixture.exe [--ocr]");
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    Sandbox box;
    box.prepare(argv[1]);
    const auto beforeCancel = GetClipboardSequenceNumber();
    {
        Child app(box);
        post(app.ready(), WM_KEYDOWN, VK_ESCAPE);
        app.expectExit("S02: Esc without selection");
        box.checkExit();
    }
    if(argc==2) {
        Child selection(box);
        const HWND hwnd = selection.ready();
        post(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(40, 60));
        post(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(300, 210));
        await("S02 no selection", [&] { return selection.find(L"LightSnap.ToolStrip") != nullptr; });
        post(hwnd, WM_COMMAND, snap::CmdCancel);
        selection.expectExit("S02 cancel selection");
        box.checkExit();
        checkClipboard(beforeCancel);
        checkLaunches(box);
    }
    Child app(box);
    HWND overlay = app.ready();
    post(overlay, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(320, 220));
    post(overlay, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(60, 50));
    post(overlay, WM_LBUTTONUP, 0, MAKELPARAM(60, 50));
    if(argc==3) {
        checkPanel(app,overlay,box);
        app.expectExit("exit after declining recovery");
        box.checkExit();
        return 0;
    }
    Child duplicate(box);
    duplicate.expectExit("S03: duplicate did not yield to primary");
    check(app.running() && IsWindow(overlay), "S03: lost original overlay");
    post(overlay, WM_KEYDOWN, VK_RETURN);
    expectMessage(app, L"剪贴板正忙", "I02: no busy clipboard warning");
    auto adapter=box.root/L"adapter.exe";
    fs::copy_file(fs::absolute(argv[0]),adapter);
    auto path=adapter.generic_u8string();
    std::ofstream(box.root/L"ocr.portable.json")<<R"({"selected":"original"})";
    std::ofstream(box.root/L"ocr-providers.json")
        <<R"([{"id":"original","mode":"local","name":"Test","executable":")"
        <<std::string(path.begin(),path.end())<<R"("}])";
    post(overlay,WM_KEYDOWN,'R');
    post(overlay,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(90,80));
    post(overlay,WM_LBUTTONUP,0,MAKELPARAM(240,180));
    post(overlay,WM_COMMAND,snap::CmdOcr);
    HWND panel{},button{};
    await("embedded OCR did not open",[&]{
        panel=brokerPanel();
        return panel && (button=control(panel,L"开始识别")) && IsWindowEnabled(button);
    },9000);
    post(button,BM_CLICK,0);
    await("unmarked PNG not received",[&]{return control(panel,L"original-ok")!=nullptr;},6000);
    post(panel,WM_CLOSE,0);
    await("resume after OCR",[&]{return !IsWindow(panel) && IsWindowVisible(overlay) &&
        IsWindowEnabled(overlay) && box.active()==1;});
    fs::remove(box.root/L"ocr.portable.json");
    fs::remove(box.root/L"ocr-providers.json");
    fs::remove(adapter);
    post(overlay,WM_KEYDOWN,VK_ESCAPE);
    post(overlay,WM_KEYDOWN,VK_ESCAPE);
    expectMessage(app,L"放弃当前编辑","annotation lost after OCR");
    post(overlay,WM_COMMAND,snap::CmdUndo);
    post(overlay, WM_KEYDOWN, VK_ESCAPE);
    post(overlay, WM_KEYDOWN, VK_ESCAPE);
    app.expectExit("S02: Esc after selection");
    box.checkExit();
    std::cout << "Private desktop: standalone launch, selection, duplicate, embedded OCR, "
                 "clipboard failure recovery and Esc passed.\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
