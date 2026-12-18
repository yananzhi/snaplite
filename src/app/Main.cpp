#include "Session.h"
#include "ocr/Ocr.h"
#include "tray/Tray.h"
#include "tray/Resource.h"
#include "ui/Toast.h"
#include "platform/Output.h"
#include <dwmapi.h>
#include <sddl.h>
#include <objbase.h>
#include <shellapi.h>
#include <chrono>
#include <filesystem>
#include <cstdio>

namespace {
using namespace snap;
using Clock=std::chrono::steady_clock;

struct Instance {
    HANDLE event{};
    bool exists=false;
    explicit Instance(const wchar_t* role) {
        HANDLE token{};
        if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token)) return;
        alignas(TOKEN_USER) BYTE info[sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE];
        DWORD size=0;
        BOOL found=GetTokenInformation(token,TokenUser,info,sizeof(info),&size);
        CloseHandle(token);
        LPWSTR sid{};
        if(!found || !ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(info)->User.Sid,&sid)) return;
        std::wstring user=sid;
        LocalFree(sid);
        wchar_t desk[260]{};
        GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()),UOI_NAME,desk,sizeof(desk),&size);
        auto name=std::wstring(L"Local\\LightSnap.")+role+L"_"+user+L"_"+desk;
        auto acl=L"D:P(A;;GA;;;"+user+L")";
        SECURITY_ATTRIBUTES sa{sizeof(sa)};
        if(!ConvertStringSecurityDescriptorToSecurityDescriptorW(acl.c_str(),SDDL_REVISION_1,
            &sa.lpSecurityDescriptor,nullptr)) return;
        // An auto-reset event also acts as an atomic instance claim.
        event=CreateEventW(&sa,FALSE,FALSE,name.c_str());
        exists=event && GetLastError()==ERROR_ALREADY_EXISTS;
        LocalFree(sa.lpSecurityDescriptor);
    }
    ~Instance(){ if(event) CloseHandle(event); }
};

// A capture owns its screen buffers, editors and modal message loops.
// Keep only the tray's icon, hotkey and job handle alive between captures.
struct CaptureJob {
    HANDLE handle=CreateJobObjectW(nullptr,nullptr);
    CaptureJob() {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
        info.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if(handle && !SetInformationJobObject(handle,JobObjectExtendedLimitInformation,&info,sizeof(info))) {
            CloseHandle(handle);
            handle=nullptr;
        }
    }
    ~CaptureJob(){ if(handle) CloseHandle(handle); }
};

bool launchCapture(int mode) {
    if(mode==Folder) return openFolder(output::folderFor(loadSettings()));
    if(mode==StopRecording) {
        Instance stop(L"StopRecording");
        if(stop.event && stop.exists) SetEvent(stop.event);
        return true;
    }
    static constexpr const wchar_t* arguments[]={L"--capture",L"--edit",L"--fullscreen",
        L"--scroll",L"--record",L"--ocr"};
    if(mode<0 || mode>=int(std::size(arguments))) return false;
    static CaptureJob job;
    if(!job.handle) return false;
    std::wstring exe(32768,L'\0');
    auto n=GetModuleFileNameW(nullptr,exe.data(),DWORD(exe.size()));
    if(!n || n>=exe.size()) return false;
    exe.resize(n);
    auto cmd=L"\""+exe+L"\" "+arguments[mode];
    STARTUPINFOW startup{sizeof(startup)};
    wchar_t desktop[256]{};
    DWORD bytes=0;
    if(!GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()),UOI_NAME,
                                  desktop,sizeof(desktop),&bytes)) return false;
    startup.lpDesktop=desktop;
    PROCESS_INFORMATION child{};
    if(!CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_SUSPENDED,
                       nullptr,nullptr,&startup,&child)) return false;
    AllowSetForegroundWindow(child.dwProcessId);
    bool ok=AssignProcessToJobObject(job.handle,child.hProcess) &&
            ResumeThread(child.hThread)!=DWORD(-1);
    if(!ok) TerminateProcess(child.hProcess,1);
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    return ok;
}

int run(Clock::time_point entry) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    int argc=0;
    auto args=CommandLineToArgvW(GetCommandLineW(),&argc);
    if(!args) return 2;
    if(auto code=runToastCommand(argc,args)) {
        LocalFree(args);
        return *code;
    }
    if(auto code=runOcrCommand(argc,args)) {
        LocalFree(args);
        return *code;
    }
    std::wstring arg=argc==2 ? args[1] : L"";
    LocalFree(args);
    if(argc>2) return 2;
    const bool resident=argc==1 || arg==L"--settings" || arg==L"--startup";
    if(arg==L"--folder") return launchCapture(Folder)?0:1;
    if(arg==L"--stop-recording") return launchCapture(StopRecording)?0:1;
    std::wstring probe;
    int quick=0;
    if(arg==L"--ocr") quick=CmdOcr;
    else if(arg==L"--scroll") quick=CmdScroll;
    else if(arg==L"--record") quick=CmdRecord;
    else if(!resident && arg!=L"--capture" && arg!=L"--edit" && arg!=L"--fullscreen") {
        constexpr std::wstring_view prefix=L"--probe-ready=Local\\LightSnapProbe_";
        if(!arg.starts_with(prefix) || arg.size()!=prefix.size()+32 ||
           arg.find_first_not_of(L"0123456789abcdefABCDEF",prefix.size())!=std::wstring::npos) return 2;
        probe=arg.substr(14);
    }
    Instance instance(resident?L"Tray":L"Capture");
    if(!instance.event) return 3;
    if(instance.exists) {
        if(!probe.empty()) return 4;
        if(arg==L"--settings") {
            if(auto window=FindWindowW(L"LightSnap.Tray",nullptr))
                PostMessageW(window,WM_COMMAND,IDM_SETTINGS,0);
        } else if(arg!=L"--startup") SetEvent(instance.event);
        return 0;
    }
    if(resident) return runTray(GetModuleHandleW(nullptr),instance.event,arg==L"--settings"?-2:-1,launchCapture);
    Instance stop(L"StopRecording");
    Session app;
    app.stopRecording=stop.event;
#ifdef SNAP_TEST_DESKTOP
    auto prefs=Settings{};
    prefs.directory=std::filesystem::current_path().wstring();
    prefs.notify=false;
    prefs.save=false;
    prefs.scrollEdit=true;
    app.testSession=true;
#else
    auto prefs=loadSettings();
#endif
    app.configure(std::move(prefs));
    app.forceEdit=arg==L"--edit" || app.settings.editFirst;
    app.triggerCtrl=(HIBYTE(app.settings.keys[Quick]) & 2) && GetAsyncKeyState(VK_CONTROL)<0;
    app.activate=instance.event;
    app.quick=quick;
    app.screens=freeze();
    auto captured=Clock::now();
    app.open(arg!=L"--fullscreen");
    if(arg==L"--fullscreen") {
        app.crop=app.world;
        app.command(CmdDone);
        if(app.ending) return 0;
        app.show(true);
    }
    auto painted=Clock::now();
    constexpr UINT ready=WM_APP+42;
    if(!probe.empty()) {
        if(FAILED(DwmFlush()) || !PostMessageW(app.owner,ready,0,0)) return 5;
    }
    for(;;) {
        auto result=MsgWaitForMultipleObjectsEx(1,&instance.event,INFINITE,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        if(result==WAIT_FAILED) return 6;
        if(result==WAIT_OBJECT_0) app.activateWindow();
        MSG msg;
        while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
            if(msg.message==WM_QUIT) return int(msg.wParam);
            if(!probe.empty() && msg.message==ready) {
                auto signal=OpenEventW(EVENT_MODIFY_STATE,FALSE,probe.c_str());
                if(!signal) return 7;
                BOOL sent=SetEvent(signal);
                CloseHandle(signal);
                auto ms=[](auto a,auto b){ return std::chrono::duration<double,std::milli>(b-a).count(); };
                std::fprintf(stderr,"capture=%.2f paint=%.2f ready=%.2f ms\n",
                    ms(entry,captured),ms(captured,painted),ms(painted,Clock::now()));
                return sent?0:8;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
}
}
int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR,int) {
    auto entry=Clock::now();
    auto init=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED|COINIT_DISABLE_OLE1DDE);
    int code=1;
    try { code=run(entry); }
    catch(...) {
        MessageBoxW(nullptr,L"无法捕获当前桌面。请检查显示器连接和可用内存，再重新启动 SnapLite。",
            L"SnapLite",MB_ICONERROR|MB_TOPMOST);
    }
    if(SUCCEEDED(init)) CoUninitialize();
    return code;
}
