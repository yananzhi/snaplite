// Exercise a copy of just one EXE on a private, non-input desktop.
#include "Fixture.h"
#include "tray/Resource.h"
#include <shellapi.h>
#include <iostream>
#include <string_view>

using namespace fixture;

int wmain(int argc, wchar_t** argv) try {
    const bool trayOnly=argc==3 && std::wstring_view(argv[2])==L"--tray-only";
    check(argc==2 || trayOnly,"usage: resident_tests SnapFixture.exe or SnapLite.exe --tray-only");
    Sandbox box;
    box.prepare(argv[1],trayOnly);
    Child resident(box,false,true);
    HWND tray{};
    await("missing tray window",[&] {
        tray=FindWindowW(L"LightSnap.Tray",nullptr);
        DWORD pid{};
        return tray && GetWindowThreadProcessId(tray,&pid) && pid==resident.p.dwProcessId;
    });
    check(!resident.find(overlayClass),"launched capture before any request");
    post(tray,WM_COMMAND,IDM_SETTINGS);
    HWND settings{};
    await("missing settings",[&]{
        settings=FindWindowW(L"#32770",L"SnapLite 设置");
        return settings && IsWindowVisible(settings) && GetDlgItem(settings,IDC_HOTKEY);
    });
    post(settings,WM_COMMAND,IDC_LICENSES);
    HWND notices{};
    await("no embedded third-party notices",[&]{
        notices=FindWindowW(L"#32770",L"SnapLite · 第三方许可");
        return notices && IsWindowVisible(notices);
    });
    wchar_t sample[256]{};
    DWORD_PTR count{};
    check(SendMessageTimeoutW(GetDlgItem(notices,312),WM_GETTEXT,256,
          reinterpret_cast<LPARAM>(sample),SMTO_ABORTIFHUNG,1000,&count) &&
          wcsstr(sample,L"libwebp") && wcsstr(sample,L"Google"),"libwebp license missing");
    post(notices,WM_COMMAND,IDOK);
    await("licenses did not close",[&]{return !IsWindow(notices);});
    post(settings,WM_CLOSE,0);
    await("settings did not close",[&]{return !IsWindow(settings);});

    if(!trayOnly) {
        auto overlay=[&] {
            HWND target{};
            await("capture process not visible",[&] {
                target=FindWindowW(overlayClass,nullptr);
                return target && IsWindowVisible(target) && box.active()==2;
            });
            return target;
        };
        // The test build substitutes white pixels and a permanently busy clipboard.
        post(tray,WM_APP+1,0,NIN_SELECT);
        auto first=overlay();
        post(first,WM_KEYDOWN,VK_ESCAPE);
        await("did not return to idle",[&]{return !IsWindow(first) && box.active()==1;});
        check(resident.running(),"cancel killed the tray");
        Child second(box,false,true);
        second.expectExit("second tray did not reuse the first");
        overlay();
        check(FindWindowW(L"LightSnap.Tray",nullptr)==tray,"unexpected replacement tray");
    }
    post(tray,WM_COMMAND,IDM_EXIT);
    resident.expectExit("tray did not shut down");
    box.checkExit();
    std::cout<<"Single executable: tray, settings, embedded notices and shutdown passed.\n";
    return 0;
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
