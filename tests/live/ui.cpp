#include "live/Capture.h"
#include "live/Panel.h"
#include "Scene.h"
#include <psapi.h>
#include <filesystem>
#include <fstream>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace {
using namespace snap::live;
namespace fs = std::filesystem;
using std::string_view;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)

struct Run {
    string_view mode;
    fs::path oldFile, retry;
    int opened{}, released{}, read{}, errors{}, saveAs{}, writes{}, exclusions{};
    int64_t started{}, stop{}, preview{}, deadline{};
    bool injected{}, warned{}, recovered{}, matched{}, saving{}, sourceGone{}, oldPreserved{};
    std::wstring notice;
    HANDLE hotkey{};
    std::string encoded;
    int saves{};
    bool bench() const { return mode == "static" || mode == "scroll" || mode == "noise"; }
} run;

std::string contents(const fs::path& file) {
    std::ifstream input(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}

class Scripted final : public FrameSource {
    Scene scene{run.mode};
public:
    Scripted() { ++run.opened; }
    ~Scripted() { ++run.released; }
    bool read(Surface& s, int64_t& stamp) override {
        if (run.mode == "timeout") return false;
        if (run.mode == "device" && run.read == 3) throw std::runtime_error("device removed");
        scene.draw(run.read);
        if (run.bench()) {
            CHECK(s.count() == scene.pixels.size());
            std::copy(scene.pixels.begin(), scene.pixels.end(), s.bits);
        } else {
            std::fill_n(s.bits, s.count(), 0xff183858u + run.read);
        }
        stamp = timeMs();
        if (!run.read) {
            run.started = stamp;
            if (run.mode == "deadline") stamp -= 27000; // enter final three seconds
        }
        ++run.read;
        return true;
    }
};

void send(HWND window, int command) {
    PostMessageW(window, WM_COMMAND, MAKEWPARAM(command, BN_CLICKED), 0);
}

BOOL CALLBACK drive(HWND window, LPARAM) {
    wchar_t name[64]{}, line[256]{};
    GetClassNameW(window, name, 64);
    if (!wcscmp(name, L"#32770")) {
        if (IsWindowVisible(window)) {
            ++run.errors;
            SendMessageW(window, WM_CLOSE, 0, 0);
        }
        return TRUE;
    }
    if (wcscmp(name, L"LightSnap.Live.v1")) return TRUE;
    const auto mode = run.mode;
    const auto now = timeMs();
    if (GetDlgItem(window, Stop)) {
        GetDlgItemTextW(window, StatusLine, line, 256);
        if (wcsstr(line, L"秒后自动停止")) run.warned = true;
        if (mode == "countdown" && wcsstr(line, L"秒后开始")) {
            run.warned = true;
            SetEvent(run.hotkey);
        }
        if (run.read < 3 || run.stop) return TRUE;
        if (mode == "escape") {
            if (!run.injected) {
                run.injected = true;
                PostMessageW(window, WM_KEYDOWN, VK_ESCAPE, 0);
            }
            return TRUE;
        }
        if (mode == "hide" && !run.injected) {
            run.injected = true;
            ShowWindow(window, SW_HIDE);
        } else if (mode == "hide" && IsWindowVisible(window)) {
            run.recovered = true;
            run.stop = now;
            send(window, Stop);
        } else if (mode == "destroy") {
            run.stop = now;
            DestroyWindow(window);
        } else if (mode == "lock" || mode == "display") {
            run.stop = now;
            if (mode == "lock") PostMessageW(window, WM_WTSSESSION_CHANGE, WTS_SESSION_LOCK, 0);
            else PostMessageW(window, WM_DISPLAYCHANGE, 0, 0);
        } else if (mode == "hotkey") {
            run.stop = now;
            SetEvent(run.hotkey);
        } else if (mode == "disk" || mode == "saved" || mode == "preview-escape" ||
                   (run.bench() && now - run.started >= 14990)) {
            run.stop = now;
            send(window, Stop);
        }
    } else if (GetDlgItem(window, Save)) {
        if (run.saving) return TRUE;
        GetDlgItemTextW(window, InfoLine, line, 256);
        run.notice = line;
        run.sourceGone = run.opened == run.released;
        // Wait for the real panel to draw its first decoded frame.
        HDC dc = GetDC(window);
        const auto dpi = GetDpiForWindow(window);
        const auto pixel = GetPixel(dc, MulDiv(250, dpi, 96), MulDiv(184, dpi, 96));
        ReleaseDC(window, dc);
        if (pixel == CLR_INVALID || pixel == GetSysColor(COLOR_BTNFACE)) return TRUE;
        if (!run.preview) run.preview = now;
        if (mode == "disk") {
            run.saving = true;
            send(window, Save);
        } else {
            GetDlgItemTextW(window, StatusLine, line, 256);
            run.matched = wcsstr(line, mode == "static" ? L"静态 WebP" : L"毫秒") != nullptr;
            if (mode == "preview-escape") {
                if (!run.injected) {
                    run.injected = true;
                    PostMessageW(window, WM_KEYDOWN, VK_ESCAPE, 0);
                }
            } else send(window, Cancel);
        }
    }
    return TRUE;
}

void CALLBACK tick(HWND, UINT, UINT_PTR, DWORD) {
    if (timeMs() > run.deadline) {
        std::fprintf(stderr, "Timeout in %.*s, %d frames, saves %d, opened %d, errors %d, preview %lld\n",
                     int(run.mode.size()), run.mode.data(), run.read, run.saveAs, run.opened, run.errors, run.preview);
        ExitProcess(3);
    }
    EnumThreadWindows(GetCurrentThreadId(), drive, 0);
}

void one(string_view mode, const fs::path& folder) {
    run = {};
    run.mode = mode;
    run.oldFile = folder / L"已有 影像.webp";
    run.retry = folder / L"retry.webp";
    std::ofstream(run.oldFile, std::ios::binary) << "original";
    run.deadline = timeMs() + (run.bench() ? 25000 : 10000);
    const auto timer = SetTimer(nullptr, 0, 10, tick);
    CHECK(timer);
    RECT crop{0, 0, run.bench() ? 1280 : 320, run.bench() ? 720 : 200};
    SnapLiveOptions request{sizeof(request), SNAP_LIVE_API, SNAP_RECORD, crop, nullptr, nullptr, nullptr};
    snap::Settings settings;
    settings.countdown = mode == "countdown" ? 3 : 0;
    settings.maxSeconds = mode == "timer" ? 1 : 30;
    settings.recordSave = mode == "timer" || mode == "hotkey" || mode == "disk" ||
                          mode == "saved" || mode == "countdown";
    settings.recordPreview = mode == "saved" || !settings.recordSave;
    request.settings = &settings;
    request.stopRecording = run.hotkey = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    CHECK(run.hotkey);
    request.saveRecording = [](void*, const unsigned char* bytes, size_t length, int w, int h) {
        ++run.saves;
        run.sourceGone = run.opened == run.released;
        run.encoded.assign(reinterpret_cast<const char*>(bytes), length);
        return w == 320 && h == 200 && run.mode != "disk";
    };
    const auto result = SnapLiveRun(&request);
    KillTimer(nullptr, timer);
    CloseHandle(run.hotkey);
    CHECK(run.exclusions == 1);
    CHECK(run.opened == run.released);
    CHECK(contents(run.oldFile) == "original");
    if (mode == "countdown") {
        CHECK(result == SNAP_RETURN && run.warned && !run.opened && !run.saves && !run.preview);
    } else if (mode == "escape") {
        CHECK(result == SNAP_EXIT && run.opened == 1 && run.opened == run.released &&
              !run.preview && !run.saves && !run.errors);
    } else if (mode == "preview-escape") {
        CHECK(result == SNAP_EXIT && run.sourceGone && run.preview && !run.saves && !run.errors);
    } else if (mode == "timer" || mode == "hotkey" || mode == "saved") {
        CHECK(result == SNAP_WEBP_SAVED && run.sourceGone && run.saves == 1 && !run.errors && !run.saveAs);
        CHECK((mode == "saved") == (run.preview != 0));
        WebPData data{reinterpret_cast<const uint8_t*>(run.encoded.data()), run.encoded.size()};
        auto* decoder = WebPAnimDecoderNew(&data, nullptr);
        CHECK(decoder);
        int ms = 0;
        uint8_t* rgba = nullptr;
        while (WebPAnimDecoderHasMoreFrames(decoder)) CHECK(WebPAnimDecoderGetNext(decoder, &rgba, &ms));
        WebPAnimDecoderDelete(decoder);
        CHECK(mode == "timer" ? ms == 1000 : ms > 0 && ms < 1000);
    } else if (mode == "unavailable" || mode == "timeout" || mode == "encode") {
        CHECK(result == SNAP_LIVE_ERROR && run.errors && !run.preview && !run.saveAs);
        if (mode == "encode") CHECK(run.read >= 1);
        else CHECK(!run.read);
    } else {
        CHECK(run.preview && run.sourceGone);
        if (mode == "disk") {
            CHECK(result == SNAP_WEBP_SAVED && run.saveAs == 2 && run.writes == 2);
            CHECK(run.oldPreserved && run.errors);
            const auto payload = contents(run.retry);
            CHECK(run.saves == 1 && payload == run.encoded);
            WebPData data{reinterpret_cast<const uint8_t*>(payload.data()), payload.size()};
            auto* decoder = WebPAnimDecoderNew(&data, nullptr);
            CHECK(decoder);
            int frames = 0, ms = 0;
            uint8_t* rgba = nullptr;
            while (WebPAnimDecoderHasMoreFrames(decoder)) {
                CHECK(WebPAnimDecoderGetNext(decoder, &rgba, &ms));
                CHECK(rgba[0] == 0x18 && rgba[1] == 0x38 && rgba[2] == 0x58 + frames);
                ++frames;
            }
            WebPAnimDecoderDelete(decoder);
            CHECK(frames == run.read);
            fs::remove(run.retry);
        } else {
            CHECK(result == SNAP_RETURN && run.matched);
            if (mode == "hide") CHECK(run.recovered);
            if (mode == "deadline") CHECK(run.warned);
            if (mode == "device" || mode == "lock" || mode == "display" || mode == "destroy")
                CHECK(run.notice.find(L"采集中断") != std::wstring::npos);
        }
    }
    std::printf("%.*s: inputs=%d, source released=%d, save attempts=%d", int(mode.size()), mode.data(),
                run.read, run.released, run.saveAs);
    if (run.bench()) {
        PROCESS_MEMORY_COUNTERS_EX counters{};
        CHECK(GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                                   sizeof(counters)));
        const double peak = counters.PeakPagefileUsage / 1048576.0;
        std::printf(", peak=%.2f MiB", peak);
        if (run.stop) std::printf(", stop-to-painted-preview=%lld ms", run.preview - run.stop);
        else std::printf(", automatic memory stop");
        if (mode == "scroll") CHECK(run.stop && run.preview - run.stop <= 2000 && peak <= 384);
        if (!run.stop) CHECK(mode == "noise" && run.notice.find(L"内存保护") != std::wstring::npos);
    }
    std::puts("");
    std::fflush(stdout);
    fs::remove(run.oldFile);
    CHECK(fs::is_empty(folder));
}
}

namespace snap::live {
std::unique_ptr<FrameSource> FrameSource::open(const RECT&, bool) {
    if (run.mode == "unavailable") throw std::runtime_error("unsupported capture API");
    return std::make_unique<Scripted>();
}
BOOL pickTestPath(OPENFILENAMEW* dialog) {
    auto& path = ++run.saveAs == 1 ? run.oldFile : run.retry;
    if (run.saveAs == 2) run.oldPreserved = contents(run.oldFile) == "original";
    if (run.saveAs > 2) return FALSE;
    return wcscpy_s(dialog->lpstrFile, dialog->nMaxFile, path.c_str()) == 0;
}
BOOL rejectExclusion(HWND, DWORD) {
    ++run.exclusions;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}
}

namespace snap::output {
BOOL writeTestData(HANDLE h, LPCVOID bytes, DWORD count, LPDWORD written, LPOVERLAPPED async) {
    if (++run.writes == 1) {
        ::WriteFile(h, bytes, count / 2, written, async);
        SetLastError(ERROR_DISK_FULL);
        run.saving = false;
        return FALSE;
    }
    return ::WriteFile(h, bytes, count, written, async);
}
}

extern "C" int TestEncoderAdd(WebPAnimEncoder* enc, WebPPicture* picture, int ms, const WebPConfig* cfg) {
    if (run.mode == "encode") return 0;
    return WebPAnimEncoderAdd(enc, picture, ms, cfg);
}
extern "C" int TestEncoderAssemble(WebPAnimEncoder* enc, WebPData* data) {
    return WebPAnimEncoderAssemble(enc, data);
}
extern "C" void TestPictureFree(WebPPicture* picture) { WebPPictureFree(picture); }

int main(int argc, char** argv) try {
    const auto name = L"SnapLiveTest-" + std::to_wstring(GetCurrentProcessId()) +
                      L"-" + std::to_wstring(GetTickCount64());
    if (argc == 3 && !std::strcmp(argv[1], "--child")) {
        wchar_t desktop[128]{};
        DWORD bytes{};
        CHECK(GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME,
                                        desktop, sizeof(desktop), &bytes));
        CHECK(std::wstring_view(desktop).starts_with(L"SnapLiveTest-"));
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const auto folder = fs::current_path() / name;
        CHECK(fs::create_directory(folder));
        one(argv[2], folder);
        CHECK(fs::remove(folder));
        return 0;
    }
    // Each child owns all test windows and exits before we close its desktop.
    // Never switch the user's input desktop. Each benchmark starts from zero.
    HDESK desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    CHECK(desktop);
    wchar_t exe[32768]{};
    CHECK(GetModuleFileNameW(nullptr, exe, 32768));
    bool ran = false;
    for (std::string_view mode : {"unavailable", "timeout", "encode", "device", "lock", "display",
                                  "destroy", "hide", "deadline", "disk", "saved", "hotkey", "timer",
                                  "countdown", "escape", "preview-escape", "scroll", "static", "noise"}) {
        if (argc == 2 ? mode != argv[1] : mode == "scroll" || mode == "static" || mode == "noise") continue;
        std::wstring command = L"\"" + std::wstring(exe) + L"\" --child " + std::wstring(mode.begin(), mode.end());
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.lpDesktop = const_cast<wchar_t*>(name.c_str());
        startup.dwFlags = STARTF_USESTDHANDLES;
        HANDLE process = GetCurrentProcess();
        CHECK(DuplicateHandle(process, GetStdHandle(STD_OUTPUT_HANDLE), process,
                              &startup.hStdOutput, 0, TRUE, DUPLICATE_SAME_ACCESS));
        startup.hStdError = startup.hStdOutput;
        PROCESS_INFORMATION proc{};
        CHECK(CreateProcessW(exe, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                             nullptr, nullptr, &startup, &proc));
        CloseHandle(startup.hStdOutput);
        CloseHandle(proc.hThread);
        const DWORD result = WaitForSingleObject(proc.hProcess, 30000);
        if (result == WAIT_TIMEOUT) TerminateProcess(proc.hProcess, 4);
        DWORD code{};
        CHECK(GetExitCodeProcess(proc.hProcess, &code));
        CloseHandle(proc.hProcess);
        if (result || code) {
            std::fprintf(stderr, "Private desktop: %.*s failed (%lu)\n", int(mode.size()), mode.data(), code);
            return 1;
        }
        ran = true;
    }
    CHECK(ran && CloseDesktop(desktop));
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Failed in %.*s: %s\n", int(run.mode.size()), run.mode.data(), e.what());
    return 1;
}
