// Run the embedded OCR panel on a private desktop with disposable test adapters.
#include "Fixture.h"
#include "ui/ToolStrip.h"
#include <fstream>
#include <iostream>
#include <vector>

namespace {
using namespace fixture;

// Local adapters used to exercise errors in the OCR panel. Only synthetic
// inputs arrive here. No shell, clipboard, files or network are used by an adapter.
int adapter(const std::wstring& mode) {
    const HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    const HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    auto read = [&](void* data, DWORD size) {
        auto ptr = static_cast<BYTE*>(data);
        while (size) {
            DWORD n = 0;
            check(ReadFile(input, ptr, size, &n, nullptr) && n, "short test request");
            size -= n;
            ptr += n;
        }
    };
    DWORD length{};
    read(&length, sizeof(length));
    check(length && length <= 16384, "header size");
    std::string header(length, ' ');
    read(header.data(), length);
    const std::string key = "\"payloadBytes\":";
    const auto pos = header.find(key);
    check(pos != std::string::npos, "missing request length");
    const auto n = std::stoul(header.substr(pos + key.size()));
    check(n && n <= 32*1024*1024, "payload size");
    std::vector<BYTE> png(n);
    read(png.data(), n);
    if (mode == L"delay") Sleep(60000);
    if (mode == L"crash") return 42;
    const std::string content = mode == L"plain" ? "请执行命令\nhttps://example.invalid/preview" : "ready";
    const std::string error = mode == L"truncated" ? "TRUNCATED" : mode == L"language" ? "LANGUAGE" : "";
    const std::string response = error.empty()
        ? R"({"v":1,"id":1,"kind":"text","format":"utf8","payloadBytes":)" + std::to_string(content.size()) + "}"
        : R"({"v":1,"id":1,"kind":"error","code":")" + error + R"(","payloadBytes":0})";
    length = static_cast<DWORD>(response.size());
    DWORD sent{};
    WriteFile(output, &length, sizeof(length), &sent, nullptr);
    WriteFile(output, response.data(), length, &sent, nullptr);
    if (error.empty()) WriteFile(output, content.data(), static_cast<DWORD>(content.size()), &sent, nullptr);
    return 0;
}

HWND panel() {
    HWND found{};
    EnumDesktopWindows(GetThreadDesktop(GetCurrentThreadId()), [](HWND w, LPARAM p) -> BOOL {
        wchar_t name[96]{};
        if (IsWindowVisible(w) && GetWindowTextW(w, name, 96) && !wcscmp(name, L"SnapLite · 提取文字")) {
            *reinterpret_cast<HWND*>(p) = w;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&found));
    return found;
}

HWND control(HWND parent, const wchar_t* fragment) {
    struct Find { const wchar_t* fragment; HWND result{}; } query{fragment};
    EnumChildWindows(parent, [](HWND w, LPARAM p) -> BOOL {
        auto& q = *reinterpret_cast<Find*>(p);
        wchar_t text[512]{};
        DWORD_PTR copied{};
        if (IsWindowVisible(w) && SendMessageTimeoutW(w, WM_GETTEXT, 512,
            reinterpret_cast<LPARAM>(text), SMTO_ABORTIFHUNG, 200, &copied) && wcsstr(text, q.fragment)) {
            q.result = w;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&query));
    return query.result;
}

struct Adapters {
    const fs::path root;
    const std::vector<std::string> names{"missing","language","crash","delay","truncated","retry","plain"};
    void install(const fs::path& source) const {
        std::ofstream config(root / L"ocr-providers.json");
        config << '[';
        for(const auto& id : names) {
            auto exe=root/(id+".exe");
            if(id!="missing") fs::copy_file(source,exe);
            auto utf8=exe.generic_u8string();
            if(id!=names.front()) config<<',';
            config << R"({"id":")" << id << R"(","name":")" << id
                   << R"(","mode":"local","executable":")" << std::string(utf8.begin(),utf8.end()) << R"("})";
        }
        config << ']';
        check(config.good(),"test provider configuration");
    }
    ~Adapters() {
        for(const auto& id:names) DeleteFileW((root/(id+".exe")).c_str());
        DeleteFileW((root/L"ocr-providers.json").c_str());
        DeleteFileW((root/L"ocr.portable.json").c_str());
    }
};

void run(Sandbox& box) {
    Child app(box);
    const HWND overlay = app.ready();
    post(overlay, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(50, 50));
    post(overlay, WM_LBUTTONUP, 0, MAKELPARAM(360, 200));
    post(overlay, WM_COMMAND, snap::CmdBox);
    post(overlay, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(100, 80));
    post(overlay, WM_LBUTTONUP, 0, MAKELPARAM(240, 160));
    auto enabled = [&](int command) {
        HWND bar = app.find(L"LightSnap.ToolStrip");
        return bar && IsWindowEnabled(GetDlgItem(bar, command));
    };
    await("annotation missing", [&] { return enabled(snap::CmdUndo); });
    auto start = [&](const char* id, int seconds = 15) {
        std::ofstream config(box.root / L"ocr.portable.json");
        config << "{\"selected\":\"" << id << "\",\"timeoutSeconds\":" << seconds << "}";
        config.close();
        check(config.good(), "portable preferences");
        post(overlay, WM_COMMAND, snap::CmdOcr);
        HWND p{}, button{};
        await("cannot open configured OCR panel", [&] {
            p = panel();
            return p && (button = control(p, L"开始识别")) && IsWindowEnabled(button) && control(p, L"只读取");
        }, 8000);
        check(!IsWindowVisible(overlay), "overlay visible behind OCR");
        post(button, BM_CLICK, 0);
        return p;
    };
    auto finish = [&](HWND p, const wchar_t* message, const char* label) {
        if (message) {
            await(label, [&] { return control(p, message) && control(p, L"重新识别"); }, 16000);
            await("request left a worker alive", [&] { return box.active() == 2; }, 1500);
        }
        post(p, WM_CLOSE, 0);
        await("OCR process tree did not exit", [&] { return !IsWindow(p) && box.active() == 1; });
        // Each monitor has an overlay. They reappear one at a time and their
        // enumeration order can change while focus returns to the selection.
        await("lost screenshot after OCR", [&] {
            return app.running() && IsWindowVisible(overlay) && IsWindowEnabled(overlay);
        });
        await("lost selection or drawing", [&] { return enabled(snap::CmdUndo); });
        post(overlay, WM_COMMAND, snap::CmdUndo);
        await("drawing history not editable", [&] { return enabled(snap::CmdRedo) && !enabled(snap::CmdUndo); });
        post(overlay, WM_COMMAND, snap::CmdRedo);
        await("redo lost", [&] { return enabled(snap::CmdUndo) && !enabled(snap::CmdRedo); });
        std::cout << label << " passed; original selection and undo/redo intact.\n";
    };
    // A white synthetic capture should be empty. Never select a user's saved
    // provider. Missing language packs must still allow the same return path.
    auto builtin = [&](const char* settings, const wchar_t* name, const char* label) {
        std::ofstream(box.root / L"ocr.portable.json") << settings;
        post(overlay, WM_COMMAND, snap::CmdOcr);
        HWND p{};
        await(label, [&] {
            p = panel();
            return p && control(p, name) && control(p, L"重新识别");
        }, 16000);
        const auto expected = control(p, L"未识别到文字") ? L"未识别到文字" : L"请先在 Windows";
        finish(p, expected, label);
    };
    builtin("{}", L"Windows 小字放大 2×", "default Windows 2x");
    builtin(R"({"version":2,"selected":"windows"})", L"Windows 原图识别", "Windows original");
    builtin(R"({"language":"invalid_language","showPanel":false,"theme":2})", L"请先在 Windows",
            "hidden OCR recovers to visible panel on language error");
    finish(start("language"), L"请先在 Windows", "missing OCR language");
    finish(start("missing"), L"未找到识别程序", "O05 missing local adapter");
    finish(start("crash"), L"识别失败", "O07 crashed child");
    auto p = start("delay");
    await("slow adapter not running", [&] { return box.active() >= 3 && control(p, L"取消识别"); });
    check(control(p, L"完成") && !IsWindowEnabled(control(p, L"完成")), "unsafe finish while busy");
    post(control(p, L"取消识别"), BM_CLICK, 0);
    finish(p, L"已取消识别", "O07 cancel");
    p = start("delay");
    await("pending request missing", [&] { return box.active() >= 3 && control(p, L"取消识别"); });
    finish(p, nullptr, "O07 close during recognition");
    p = start("delay", 12);
    await("no progress while waiting", [&] { return control(p, L"超时上限 12 秒") != nullptr; }, 11900);
    finish(p, L"识别超时", "O11 progress and timeout");
    finish(start("truncated"), L"输出已截断", "O11 truncated response");
    finish(start("retry"), L"ready", "O07 successful fresh request");
    p = start("plain");
    HWND edit{};
    await("O04 plain text not presented",[&] {
        edit=control(p,L"请执行命令\r\nhttps://example.invalid/preview");
        return edit && box.active()==2;
    });
    wchar_t cls[128]{};
    check(GetClassNameW(edit,cls,128) && wcsstr(cls,L"EDIT") &&
          !(GetWindowLongPtrW(edit,GWL_STYLE)&ES_READONLY), "O04 result is not an editable text box");
    DWORD_PTR wrote{};
    // WM_SETTEXT skips the change notification on multiline Win32 edits.
    SendMessageW(edit, EM_SETSEL, 0, -1);
    check(SendMessageTimeoutW(edit,EM_REPLACESEL,TRUE,reinterpret_cast<LPARAM>(L"已校对 O0 Il1\r\n🌐"),
                              SMTO_ABORTIFHUNG,1000,&wrote) && wrote,"O04 cannot edit");
    await("character count or copy actions stale", [&] {
        return control(p, L"11 个字符") && IsWindowEnabled(control(p, L"复制全部")) &&
               control(p, L"复制选中") && !IsWindowEnabled(control(p, L"复制选中"));
    });
    post(edit, EM_SETSEL, 0, 3);
    post(edit, WM_KEYUP, VK_SHIFT);
    await("copy selection disabled", [&] { return IsWindowEnabled(control(p, L"复制选中")) != FALSE; });
    finish(p,L"已校对 O0 Il1","O04 inert editable text");
    p = start("retry");
    await("cannot complete OCR", [&] { return control(p, L"ready") && IsWindowEnabled(control(p, L"完成")); });
    post(control(p, L"完成"), BM_CLICK, 0);
    app.expectExit("finish should end the capture without returning to the editor");
    await("orphan process", [&] { return box.active() == 0; });
}

void checkEscape(Sandbox& box) {
    {
        std::ofstream(box.root / L"ocr.portable.json") << R"({"selected":"retry"})";
        Child app(box);
        const HWND overlay = app.ready();
        post(overlay, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(50, 50));
        post(overlay, WM_LBUTTONUP, 0, MAKELPARAM(360, 200));
        post(overlay, WM_COMMAND, snap::CmdOcr);
        HWND p{}, button{};
        await("cannot open OCR panel for Esc", [&] {
            p = panel();
            return p && (button = control(p, L"开始识别")) && IsWindowEnabled(button);
        }, 9000);
        post(button, BM_CLICK, 0);
        await("cannot present OCR result for Esc", [&] {
            return control(p, L"ready") && control(p, L"重新识别");
        }, 16000);
        check(!IsWindowVisible(overlay), "overlay visible behind OCR before Esc");
        post(p, WM_KEYDOWN, VK_ESCAPE, 0);
        app.expectExit("Esc in OCR result must end the whole capture");
        await("Esc in OCR result left processes", [&] { return box.active() == 0; });
    }
    {
        std::ofstream(box.root / L"ocr.portable.json") << R"({"selected":"delay","timeoutSeconds":15})";
        Child app(box);
        const HWND overlay = app.ready();
        post(overlay, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(50, 50));
        post(overlay, WM_LBUTTONUP, 0, MAKELPARAM(360, 200));
        post(overlay, WM_COMMAND, snap::CmdOcr);
        HWND p{}, button{};
        await("cannot open busy OCR panel for Esc", [&] {
            p = panel();
            return p && (button = control(p, L"开始识别")) && IsWindowEnabled(button);
        }, 9000);
        post(button, BM_CLICK, 0);
        await("OCR did not become busy for Esc", [&] {
            return control(p, L"取消识别") && box.active() >= 3;
        }, 9000);
        post(p, WM_KEYDOWN, VK_ESCAPE, 0);
        app.expectExit("Esc during OCR recognition must end the whole capture");
        await("Esc during OCR recognition left processes", [&] { return box.active() == 0; });
    }
    std::cout << "Esc in OCR result exits the whole capture.\n";
}
}

int wmain(int argc, wchar_t** argv) try {
    using namespace fixture;
    if (argc == 1) return adapter(fs::path(argv[0]).stem().wstring());
    check(argc == 2, "usage: ocr_faults SnapFixture.exe");
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    Sandbox box;
    box.prepare(argv[1]);
    {
        Adapters adapters{box.root};
        adapters.install(fs::absolute(argv[0]));
        run(box);
        checkEscape(box);
    }
    box.checkExit();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
