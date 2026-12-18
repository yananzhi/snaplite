#include "tray/Tray.h"
#include <string>

namespace snap {
namespace {
INT_PTR CALLBACK dialogProc(HWND window,UINT msg,WPARAM wp,LPARAM) {
    if(msg==WM_INITDIALOG) {
        auto entry=FindResourceW(nullptr,MAKEINTRESOURCEW(310),RT_RCDATA);
        auto bytes=static_cast<const char*>(LockResource(LoadResource(nullptr,entry)));
        const int count=int(SizeofResource(nullptr,entry));
        int size=MultiByteToWideChar(CP_UTF8,0,bytes,count,nullptr,0);
        std::wstring text(size,L'\0');
        MultiByteToWideChar(CP_UTF8,0,bytes,count,text.data(),size);
        std::wstring lines;
        for(auto c:text) {
            if(c==L'\n') lines+=L'\r';
            if(c!=L'\r') lines+=c;
        }
        SetDlgItemTextW(window,312,lines.c_str());
        SetFocus(GetDlgItem(window,IDOK));
        return FALSE;
    }
    if(msg==WM_CLOSE || (msg==WM_COMMAND && (LOWORD(wp)==IDOK || LOWORD(wp)==IDCANCEL))) {
        EndDialog(window,0);
        return TRUE;
    }
    return FALSE;
}
}
void showLicenses(HWND parent) {
    DialogBoxW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(311),parent,dialogProc);
}
}
