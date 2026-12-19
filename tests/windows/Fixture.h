#pragma once
#include <windows.h>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>

namespace fixture {
namespace fs = std::filesystem;
constexpr wchar_t overlayClass[] = L"LightSnap.Overlay";

inline void check(bool ok, const char* step) {
    if (!ok) throw std::runtime_error(step);
}

template<class Predicate>
void await(const char* step, Predicate test, DWORD timeout = 4000) {
    const auto end = GetTickCount64() + timeout;
    do {
        if (test()) return;
        Sleep(15);
    } while (GetTickCount64() < end);
    throw std::runtime_error(step);
}

struct Sandbox {
    std::wstring name = L"LightSnapTest" + std::to_wstring(GetCurrentProcessId()) +
                        L"_" + std::to_wstring(GetTickCount64());
    fs::path root = fs::temp_directory_path() / (L"截图 " + name);
    fs::path exe = root / "SnapLite.exe";
    HDESK original = GetThreadDesktop(GetCurrentThreadId());
    HDESK desktop = nullptr;
    HANDLE job = nullptr;
    bool created = false;

    void prepare(const wchar_t* input, bool trayOnly = false) {
        // The released binary carries the version suffix (SnapLite-v1.0.0.exe);
        // the sandbox copy below keeps the plain name.
        auto file = fs::path(input).filename().wstring();
        check(trayOnly ? file.starts_with(L"SnapLite") : file == L"SnapFixture.exe",
              "unexpected test program");
        created = fs::create_directory(root);
        check(created, "create clean package directory");
        fs::copy_file(input, exe);
        desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
        check(desktop && SetThreadDesktop(desktop), "create private desktop");
        job = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        check(job && SetInformationJobObject(job, JobObjectExtendedLimitInformation,
                                             &limits, sizeof(limits)), "isolate test processes");
    }
    DWORD active() const {
        JOBOBJECT_BASIC_ACCOUNTING_INFORMATION counts{};
        check(QueryInformationJobObject(job, JobObjectBasicAccountingInformation,
                                         &counts, sizeof(counts), nullptr) != FALSE, "query test processes");
        return counts.ActiveProcesses;
    }
    void checkExit() const {
        await("test process left running", [&] { return active() == 0; }, 1500);
        for (const auto& item : fs::directory_iterator(root))
            check(item.path() == exe, "unexpected file after cancellation");
    }
    ~Sandbox() {
        if (job) CloseHandle(job);
        if (desktop) {
            SetThreadDesktop(original);
            CloseDesktop(desktop);
        }
        if (created) {
            DeleteFileW(exe.c_str());
            RemoveDirectoryW(root.c_str());
        }
    }
};

struct Child {
    PROCESS_INFORMATION p{};
    Child(const Child&) = delete;
    Child& operator=(const Child&) = delete;
    explicit Child(Sandbox& box, bool suspended = false, bool resident = false,
                   const wchar_t* mode = L"--capture") {
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.lpDesktop = box.name.data();
        auto args = L"\"" + box.exe.wstring() + L"\"";
        if (!resident) args += L" " + std::wstring(mode);
        check(CreateProcessW(box.exe.c_str(), args.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED,
                             nullptr, box.root.c_str(), &si, &p) != FALSE, "launch SnapLite.exe");
        if (!AssignProcessToJobObject(box.job, p.hProcess) ||
            (!suspended && ResumeThread(p.hThread) == DWORD(-1))) {
            terminate();
            throw std::runtime_error("start isolated test process");
        }
        if (!suspended) {
            CloseHandle(p.hThread);
            p.hThread = nullptr;
        }
    }
    void resume() {
        check(ResumeThread(p.hThread) != DWORD(-1), "resume concurrent test");
        CloseHandle(p.hThread);
        p.hThread = nullptr;
    }
    ~Child() { terminate(); }
private:
    void terminate() {
        if (p.hThread) CloseHandle(p.hThread);
        if (WaitForSingleObject(p.hProcess, 0) == WAIT_TIMEOUT) {
            TerminateProcess(p.hProcess, 2);
            WaitForSingleObject(p.hProcess, 2000);
        }
        CloseHandle(p.hProcess);
    }
public:
    bool running() const { return WaitForSingleObject(p.hProcess, 0) == WAIT_TIMEOUT; }
    void expectExit(const char* step) const {
        DWORD code;
        check(WaitForSingleObject(p.hProcess, 3000) == WAIT_OBJECT_0 &&
              GetExitCodeProcess(p.hProcess, &code) && code == 0, step);
    }
    HWND find(const wchar_t* cls) const {
        struct Search { DWORD pid; const wchar_t* cls; HWND found; } query{p.dwProcessId, cls, nullptr};
        EnumDesktopWindows(GetThreadDesktop(GetCurrentThreadId()), [](HWND hwnd, LPARAM data) -> BOOL {
            auto& q = *reinterpret_cast<Search*>(data);
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            wchar_t name[128]{};
            if (pid == q.pid && IsWindowVisible(hwnd) && GetClassNameW(hwnd, name, 128) &&
                wcscmp(name, q.cls) == 0) {
                q.found = hwnd;
                return FALSE;
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&query));
        return query.found;
    }
    HWND ready() const {
        HWND window = nullptr;
        await("no interactive overlay", [&] {
            if (!running()) {
                DWORD code = 0;
                GetExitCodeProcess(p.hProcess, &code);
                throw std::runtime_error("process exited before selection: " + std::to_string(code));
            }
            window = find(overlayClass);
            return window != nullptr && IsWindowEnabled(window);
        });
        return window;
    }
};

inline void post(HWND hwnd, UINT msg, WPARAM key, LPARAM data = 0) {
    check(PostMessageW(hwnd, msg, key, data) != FALSE, "send window input");
}
} // namespace fixture
