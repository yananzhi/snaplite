#include "app/Session.h"
#include "Painter.h"
#include <commctrl.h>
#include <utility>

namespace snap {
namespace {
std::wstring fieldText(HWND field) {
    std::wstring text(size_t(GetWindowTextLengthW(field))+1,L'\0');
    text.resize(GetWindowTextW(field,text.data(),int(text.size())));
    return text;
}
}

bool Session::textStyle() const {
    return typing.field || tool==Tool::Text ||
           (selected>=0 && doc.items.at(selected)->kind==Tool::Text);
}

void Session::startText(Screen& screen,Point p,int slot) {
    if(typing.field || drag!=Drag::None) return;
    owner=screen.hwnd;
    const Mark* old=slot<0?nullptr:doc.items.at(slot).get();
    typing.anchor=old?old->pts.front():logical(p);
    typing.style=old?old->style:style;
    typing.slot=slot;
    selected=-1;
    auto h=CreateWindowExW(WS_EX_CLIENTEDGE,L"EDIT",L"",
        WS_CHILD|ES_MULTILINE|ES_WANTRETURN|ES_AUTOVSCROLL|ES_AUTOHSCROLL|ES_NOHIDESEL,
        0,0,1,1,owner,nullptr,GetModuleHandleW(nullptr),nullptr);
    if(!h || !SetWindowSubclass(h,editProc,1,reinterpret_cast<DWORD_PTR>(this))) {
        if(h) DestroyWindow(h);
        typing={};
        MessageBoxW(owner,L"无法打开文字输入框。",L"SnapLite",MB_ICONWARNING);
        return;
    }
    typing.field=h;
    SendMessageW(h,EM_SETLIMITTEXT,4096,0);
    SetWindowTextW(h,old?old->text.c_str():L"");
    sizeTextBox(true);
    ShowWindow(h,SW_SHOW);
    SetFocus(h);
    SendMessageW(h,EM_SETSEL,0,-1);
    refresh();
}

void Session::sizeTextBox(bool restyle) {
    HWND field=typing.field;
    if(!field) return;
    const auto dpi=GetDpiForWindow(owner);
    auto dip=[=](int n){return MulDiv(n,int(dpi),96);};
    float scale=scroll?scroll->zoom:1.f;
    const int size=std::clamp(int(std::round(typing.style.fontSize*scale)),dip(12),dip(100));
    if(restyle) {
        auto font=CreateFontW(-size,0,0,0,typing.style.bold?FW_BOLD:FW_NORMAL,FALSE,FALSE,FALSE,
                             DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,typing.style.font.c_str());
        SendMessageW(field,WM_SETFONT,reinterpret_cast<WPARAM>(font),TRUE);
        if(typing.font) DeleteObject(typing.font);
        typing.font=font;
        SendMessageW(field,EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,MAKELPARAM(dip(3),dip(3)));
    }
    const auto text=fieldText(field);
    HDC dc=GetDC(field);
    auto prev=SelectObject(dc,typing.font);
    RECT bounds{};
    DrawTextW(dc,text.c_str(),-1,&bounds,DT_CALCRECT|DT_NOPREFIX|DT_EXPANDTABS);
    TEXTMETRICW tm{};
    GetTextMetricsW(dc,&tm);
    SelectObject(dc,prev);
    ReleaseDC(field,dc);

    RECT wr{};
    GetWindowRect(owner,&wr);
    Rect screen{wr.left,wr.top,wr.right,wr.bottom};
    auto visible=region().clip(screen);
    if(scroll) visible=visible.clip(viewport());
    if(!visible.valid()) return;
    Point at=typing.anchor;
    if(scroll) at=scroll->offset+Point{int(std::round(at.x*scale)),int(std::round(at.y*scale))};
    // Keep the insertion point over the original image even when the edit box
    // must extend outside a small crop to leave room for the input method.
    int width=std::clamp(int(bounds.right)+size+dip(16),dip(96),std::max(dip(96),screen.w()));
    int lines=1+int(std::count(text.begin(),text.end(),L'\n'));
    int height=std::min(std::max(int(tm.tmHeight)*lines,int(bounds.bottom))+dip(10),screen.h());
    int x=std::clamp(at.x-screen.l-dip(4),0,std::max(0,screen.w()-width));
    int y=std::clamp(at.y-screen.t-dip(3),0,std::max(0,screen.h()-height));
    SetWindowPos(field,HWND_TOP,x,y,width,height,SWP_NOACTIVATE);
    InvalidateRect(field,nullptr,TRUE);
}

void Session::endText(bool commit) {
    if(!typing.field) return;
    auto entry=std::exchange(typing,TextEntry{});
    auto value=commit?fieldText(entry.field):std::wstring{};
    DestroyWindow(entry.field);
    if(entry.font) DeleteObject(entry.font);
    if(commit && value.find_first_not_of(L" \t\r\n")!=std::wstring::npos) {
        Mark mark{Tool::Text,entry.style,{entry.anchor},std::move(value)};
        measureText(mark);
        const auto area=scroll?scroll->image.bounds():crop;
        auto r=mark.bounds();
        Point anchor{std::clamp(r.l,area.l,std::max(area.l,area.r-r.w())),
                     std::clamp(r.t,area.t,std::max(area.t,area.b-r.h()))};
        mark.move(anchor-r.origin());
        doc.put(std::move(mark),entry.slot);
    }
    if(!ending && !layoutChanged) {
        SetFocus(owner);
        refresh();
    }
}

LRESULT CALLBACK Session::editProc(HWND h,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR ref) {
    auto& session=*reinterpret_cast<Session*>(ref);
    if(msg==WM_NCDESTROY) RemoveWindowSubclass(h,editProc,id);
    if(msg==WM_IME_STARTCOMPOSITION) session.typing.composing=true;
    if(msg==WM_IME_ENDCOMPOSITION) session.typing.composing=false;
    if(msg==WM_KEYDOWN && !session.typing.composing) {
        if(wp==VK_ESCAPE || (wp==VK_RETURN && GetKeyState(VK_SHIFT)>=0)) {
            PostMessageW(session.owner,WM_APP+44,wp==VK_RETURN,reinterpret_cast<LPARAM>(h));
            return 0;
        }
        if(GetKeyState(VK_CONTROL)<0) {
            if(wp=='A') return SendMessageW(h,EM_SETSEL,0,-1);
            if(wp=='S') {
                PostMessageW(session.owner,WM_COMMAND,GetKeyState(VK_SHIFT)<0?CmdSaveAs:CmdSave,0);
                return 0;
            }
        }
    }
    if(msg==WM_CHAR && !session.typing.composing &&
       (wp==VK_ESCAPE || (wp==VK_RETURN && GetKeyState(VK_SHIFT)>=0))) return 0;
    return DefSubclassProc(h,msg,wp,lp);
}
}
