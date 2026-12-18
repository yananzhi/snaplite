#include "Ocr.h"

#include <cstring>
#include <string>

namespace snap {
namespace {
struct Handle {
    HANDLE value;
    explicit Handle(HANDLE h = nullptr) : value(h) {}
    Handle(const Handle&) = delete;
    ~Handle() { if (value) CloseHandle(value); }
};

HWND findPanel(DWORD pid) {
    struct Query { DWORD pid; HWND window; } query{pid,nullptr};
    EnumDesktopWindows(GetThreadDesktop(GetCurrentThreadId()),[](HWND hwnd,LPARAM param) -> BOOL {
        auto& q=*reinterpret_cast<Query*>(param);
        DWORD ownerPid=0;
        GetWindowThreadProcessId(hwnd,&ownerPid);
        if(ownerPid!=q.pid || !IsWindowVisible(hwnd) || !IsWindowEnabled(hwnd)) return TRUE;
        q.window=hwnd;
        return FALSE;
    },reinterpret_cast<LPARAM>(&query));
    return query.window;
}

// Only this mapping is inherited. The broker and its children are tied to
// this session's lifetime, even when the main process dies unexpectedly.
bool launch(HWND owner, HANDLE activate, const std::wstring& exe,
            const std::vector<unsigned char>& png, bool& timedOut,bool& finished) {
    const auto size = static_cast<DWORD>(png.size());
    Handle memory(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, size, nullptr));
    void* view = MapViewOfFile(memory.value, FILE_MAP_WRITE, 0, 0, size);
    if (!view) return false;
    std::memcpy(view, png.data(), size);
    UnmapViewOfFile(view);
    Handle read;
    if (!DuplicateHandle(GetCurrentProcess(), memory.value, GetCurrentProcess(), &read.value,
                         FILE_MAP_READ, TRUE, 0)) return false;

    Handle job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job.value, JobObjectExtendedLimitInformation,
                                 &limit, sizeof(limit))) return false;

    auto command = L"\"" + exe + L"\" --panel " +
        std::to_wstring(reinterpret_cast<ULONG_PTR>(read.value)) + L" " + std::to_wstring(size);
    auto dir = exe.substr(0, exe.find_last_of(L'\\') + 1);
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    wchar_t desktop[256]{};
    DWORD required;
    if (!GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME,
                                   desktop, sizeof(desktop), &required)) return false;
    startup.StartupInfo.lpDesktop = desktop;
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    std::vector<unsigned char> buffer(bytes);
    startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
    if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &bytes)) return false;
    PROCESS_INFORMATION process{};
    bool created = UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                             &read.value, sizeof(HANDLE), nullptr, nullptr) &&
                   CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE,
                                  EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED | CREATE_NO_WINDOW,
                                  nullptr, dir.c_str(), &startup.StartupInfo, &process);
    DeleteProcThreadAttributeList(startup.lpAttributeList);
    if (!created) return false;

    Handle child(process.hProcess), thread(process.hThread);
    AllowSetForegroundWindow(process.dwProcessId);
    if (!AssignProcessToJobObject(job.value, child.value) || ResumeThread(thread.value) == DWORD(-1)) {
        TerminateProcess(child.value, 1);
        return false;
    }
    const bool enabled = IsWindowEnabled(owner) != FALSE;
    EnableWindow(owner, FALSE);
    // The provider timeout cannot handle a failure to open the panel.
    // Limit the wait for a visible window without imposing a time limit on proofreading.
    const auto deadline=GetTickCount64()+10000;
    const HANDLE handles[]{child.value,activate};
    bool stop=false, shown=false;
    while (!stop && IsWindow(owner)) {
        const auto result=MsgWaitForMultipleObjectsEx(2,handles,shown?INFINITE:150,
                                                       QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        if(result==WAIT_OBJECT_0 || result==WAIT_FAILED) break;
        if(result==WAIT_OBJECT_0+1 || (!shown && GetTickCount64()>=deadline)) {
            auto panel=findPanel(process.dwProcessId);
            if(panel) {
                shown=true;
                if(result==WAIT_OBJECT_0+1) {
                    if(IsIconic(panel)) ShowWindowAsync(panel,SW_RESTORE);
                    SetForegroundWindow(panel);
                }
            } else if(GetTickCount64()>=deadline) {
                timedOut=true;
                break;
            }
        }
        if(result!=WAIT_OBJECT_0+2) continue;
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                PostQuitMessage(static_cast<int>(msg.wParam));
                stop = true;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (stop || !IsWindow(owner)) return true;
    if (enabled) EnableWindow(owner, TRUE);
    if (IsWindowVisible(owner)) SetForegroundWindow(owner);
    DWORD code;
    if(!GetExitCodeProcess(child.value, &code)) return false;
    finished=code==10;
    return finished || code==0;
}
}

bool showOcr(HWND owner, HANDLE activate, const std::function<std::vector<unsigned char>()>& original) {
    auto error = [owner](const wchar_t* message) {
        MessageBoxW(owner, message, L"SnapLite · 提取文字", MB_OK | MB_ICONINFORMATION | MB_TOPMOST);
        return false;
    };
    std::wstring path(32768, 0);
    DWORD n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!n || n >= path.size()) return error(L"未找到程序路径。");
    path.resize(n);
    auto png = original();
    if (png.empty() || png.size() > 32 * 1024 * 1024)
        return error(L"识别图片无效或超过 32 MiB。请缩小选区后重试。");
    bool timedOut=false, finished=false;
    if (!launch(owner, activate, path, png, timedOut,finished))
        return error(timedOut ? L"文字识别窗口启动超时。可以继续编辑或复制截图。"
                       : L"文字识别程序启动失败或意外退出。可以继续编辑或复制截图。");
    return finished;
}
}
