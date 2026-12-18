// Opt-in P03/P06 run. Only launch the white-frame build on a private desktop.
#include "Fixture.h"
#include "ui/ToolStrip.h"
#include <psapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cwctype>
#include <fstream>
#include <iostream>
#include <vector>

namespace {
using namespace fixture;
constexpr int runs = 100;

void send(HWND hwnd, UINT msg, WPARAM command = 0, LPARAM data = 0) {
    DWORD_PTR result{};
    check(SendMessageTimeoutW(hwnd, msg, command, data, SMTO_ABORTIFHUNG | SMTO_BLOCK,
                              3000, &result) != 0, "unresponsive test overlay");
}

int modules(HANDLE process) {
    // A DLL can unload between enumerating module handles and looking up a
    // name. Collect names and handles from one snapshot of this fixture.
    HANDLE raw = INVALID_HANDLE_VALUE;
    const DWORD pid = GetProcessId(process);
    check(pid != 0, "fixture PID");
    for (int attempt = 0; attempt < 5; ++attempt) {
        raw = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid);
        if (raw != INVALID_HANDLE_VALUE || GetLastError() != ERROR_BAD_LENGTH) break;
    }
    check(raw != INVALID_HANDLE_VALUE, "snapshot fixture modules");
    std::unique_ptr<void, decltype(&CloseHandle)> snapshot(raw, &CloseHandle);
    MODULEENTRY32W item{};
    item.dwSize = sizeof(item);
    check(Module32FirstW(snapshot.get(), &item) != FALSE, "first fixture module");
    int count = 0;
    do {
        ++count;
        std::wstring value(item.szModule);
        std::transform(value.begin(), value.end(), value.begin(), [](wchar_t c) {
            return static_cast<wchar_t>(std::towlower(c));
        });
        if (value.starts_with(L"python") || value.starts_with(L"torch") ||
            value.starts_with(L"onnxruntime") || value == L"snaplive.dll" ||
            value == L"snapocr.exe" || value == L"clr.dll" || value == L"coreclr.dll") {
            std::wcerr << L"Unexpected loaded module " << value << L'\n';
            throw std::runtime_error("P06 heavyweight dependency loaded");
        }
    } while (Module32NextW(snapshot.get(), &item));
    check(GetLastError() == ERROR_NO_MORE_FILES, "incomplete module snapshot");
    return count;
}

struct Stats {
    DWORD gdi{}, user{}, peakGdi{}, peakUser{}, handles{};
    SIZE_T commit{}, peakCommit{}, peakWorkingSet{};
    int loaded{};
    explicit Stats(HANDLE process) {
        gdi = GetGuiResources(process, GR_GDIOBJECTS);
        user = GetGuiResources(process, GR_USEROBJECTS);
        peakGdi = GetGuiResources(process, GR_GDIOBJECTS_PEAK);
        peakUser = GetGuiResources(process, GR_USEROBJECTS_PEAK);
        check(gdi && user && GetProcessHandleCount(process, &handles), "read handle counts");
        PROCESS_MEMORY_COUNTERS_EX memory{};
        memory.cb = sizeof(memory);
        check(GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),
                                   sizeof(memory)) != 0, "read memory");
        commit = memory.PrivateUsage;
        peakCommit = memory.PeakPagefileUsage;
        peakWorkingSet = memory.PeakWorkingSetSize;
        loaded = modules(process);
    }
};

void report(const char* stage, const std::vector<Stats>& records) {
    auto range = [&](auto field) {
        auto [lo, hi] = std::minmax_element(records.begin(), records.end(),
            [&](const Stats& a, const Stats& b) { return a.*field < b.*field; });
        return std::pair{(*lo).*field, (*hi).*field};
    };
    const auto [gdiMin, gdiMax] = range(&Stats::gdi);
    const auto [userMin, userMax] = range(&Stats::user);
    const auto [modMin, modMax] = range(&Stats::loaded);
    const auto peak = range(&Stats::peakCommit).second;
    std::cout << stage << " samples " << records.size()
              << ", GDI " << gdiMin << '-' << gdiMax
              << ", USER " << userMin << '-' << userMax
              << ", peak commit " << peak << " bytes"
              << ", peak working set " << range(&Stats::peakWorkingSet).second
              << " bytes, modules " << modMin << '-' << modMax << std::endl;
    check(peak <= 180u * 1024 * 1024, "P03 peak private commit exceeded 180 MiB");
    // Compare equivalent states, allowing caches to settle during the first
    // ten edits and comparing ten-sample windows rather than a single outlier.
    for (auto field : {&Stats::gdi, &Stats::user}) {
        int growth = 0;
        for (int i = 0; i < 10; ++i)
            growth += int(records[runs - 10 + i].*field) - int(records[10 + i].*field);
        check(growth <= 20, "P03 sustained GUI handle growth");
    }
}

HWND ready(const Child& app) {
    const HWND overlay = app.ready();
    send(overlay, WM_NULL);
    check(WaitForInputIdle(app.p.hProcess, 3000) == 0, "wait for first paint");
    return overlay;
}

void edit(const Child& app, HWND overlay, int iteration) {
    const int dx = iteration % 61;
    send(overlay, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(60 + dx, 60));
    send(overlay, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(420 + dx, 260));
    send(overlay, WM_LBUTTONUP, 0, MAKELPARAM(420 + dx, 260));
    const auto toolbar = app.find(L"LightSnap.ToolStrip");
    check(toolbar && !IsWindowEnabled(GetDlgItem(toolbar, snap::CmdUndo)) &&
          !IsWindowEnabled(GetDlgItem(toolbar, snap::CmdRedo)), "new selection inherited history");
    send(overlay, WM_COMMAND, snap::CmdBox);
    send(overlay, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(90 + dx, 90));
    send(overlay, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(300 + dx, 180));
    send(overlay, WM_LBUTTONUP, 0, MAKELPARAM(300 + dx, 180));
    check(IsWindowEnabled(GetDlgItem(toolbar, snap::CmdUndo)), "missing edit history");
    send(overlay, WM_PAINT);
    send(overlay, WM_COMMAND, snap::CmdUndo);
    check(!IsWindowEnabled(GetDlgItem(toolbar, snap::CmdUndo)) &&
          IsWindowEnabled(GetDlgItem(toolbar, snap::CmdRedo)), "undo did not restore selection");
    send(overlay, WM_COMMAND, snap::CmdMove);
    send(overlay, WM_KEYDOWN, VK_ESCAPE);
    check(!IsWindowVisible(toolbar) && app.running(), "return to selection");
    send(overlay, WM_PAINT);
}
} // namespace

int wmain(int argc, wchar_t** argv) try {
    check(argc == 2 || argc == 3, "usage: windows_stress SnapFixture.exe [new.csv]");
    std::ofstream csv;
    if (argc == 3) {
        const fs::path path = argv[2];
        check(!fs::exists(path), "CSV output already exists");
        csv.open(path);
        check(csv.good(), "open CSV output");
        csv << "stage,iteration,pid,gdi,user,peak_gdi,peak_user,handles,private_bytes,"
               "peak_commit_bytes,peak_working_set_bytes,module_count\n";
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    Sandbox box;
    box.prepare(argv[1]);
    std::cout << "SnapFixture only, private desktop, synthetic pixels. "
              << GetSystemMetrics(SM_CMONITORS) << " monitor(s), "
              << GetSystemMetrics(SM_CXVIRTUALSCREEN) << 'x' << GetSystemMetrics(SM_CYVIRTUALSCREEN)
              << ", fixture bytes " << fs::file_size(box.exe) << std::endl;
    const auto record = [&](std::vector<Stats>& into, const char* stage, const Child& app) {
        check(box.active() == 1, "P06 unexpected child process");
        auto& r = into.emplace_back(app.p.hProcess);
        if (csv.is_open()) {
            csv << stage << ',' << into.size() << ',' << app.p.dwProcessId << ',' << r.gdi << ','
                << r.user << ',' << r.peakGdi << ',' << r.peakUser << ',' << r.handles << ','
                << r.commit << ',' << r.peakCommit << ',' << r.peakWorkingSet << ',' << r.loaded << '\n';
        }
    };
    std::vector<Stats> launches, edits;
    for (int i = 0; i < runs; ++i) {
        Child app(box);
        const auto window = ready(app);
        record(launches, "launch", app);
        post(window, WM_KEYDOWN, VK_ESCAPE);
        app.expectExit("P03 repeated Esc");
        box.checkExit();
    }
    {
        Child app(box);
        const auto window = ready(app);
        for (int i = 0; i < runs; ++i) {
            edit(app, window, i);
            record(edits, "edit", app);
        }
        post(window, WM_KEYDOWN, VK_ESCAPE);
        app.expectExit("P03 exit after repeated edits");
        box.checkExit();
    }
    if (csv.is_open()) {
        csv.close();
        check(csv.good(), "write CSV output");
    }
    report("launch", launches);
    report("edit", edits);
    std::cout << "No remaining fixture processes or output files. No forbidden modules at sample times.\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
