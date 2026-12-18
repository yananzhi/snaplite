#include "Session.h"
#include "platform/Output.h"
#include "ui/Painter.h"
#include "ui/Toast.h"
#include "live/LiveApi.h"
#include "ocr/Ocr.h"
#include <commdlg.h>
#include <dwmapi.h>
#include <cstring>
#include <filesystem>

namespace snap {
void Session::configure(Settings snapshot) {
    settings=std::move(snapshot);
    settings.theme=darkTheme(settings.theme)?2:1;
    style={settings.color,settings.boxWidth,settings.fontSize,settings.font,settings.bold,settings.textBackground};
}

void Session::success(const std::wstring& path,const Image* content,bool copied) {
    if(testSession) return;
    if(settings.sound) MessageBeep(MB_OK);
    if(settings.openAfter && !path.empty())
        openFolder(std::filesystem::path(path).parent_path().wstring());
    if(settings.notify) notifySaved(path,content,copied,settings.theme,native(primary().work));
}

bool Session::saveAnimation(const unsigned char* bytes,size_t size) {
    try {
        auto path=output::saveRecording(settings,bytes,size);
        success(path,nullptr,false);
        return true;
    } catch(...) { return false; }
}

void Session::complete(int id) {
    bar.hide();
    const bool save=id==CmdSave || id==CmdSaveAs || (id==CmdDone && settings.save);
    const bool copy=id==CmdCopy || (id==CmdDone && settings.copy);
    auto img=image(true);
    std::wstring path;
    if(save) {
        if(id==CmdSaveAs) {
            if(!output::saveAs(owner,img,settings,path)) return;
        } else if(!pending.path.empty() && pending.crop==crop && pending.marks==doc.items &&
                  pending.longImage==scroll.has_value() && GetFileAttributesW(pending.path.c_str())!=INVALID_FILE_ATTRIBUTES) {
            path=pending.path;
        } else {
            try {
                path=output::autoSave(settings,img,scroll.has_value());
            } catch(const std::exception& ex) {
                const bool large=dynamic_cast<const std::length_error*>(&ex)!=nullptr;
                auto reason=large ? L"WebP 的单边上限为 16383 像素。要改存为 PNG 吗？" :
                    L"无法保存到指定目录。要换个位置另存吗？取消会返回编辑。";
                if(MessageBoxW(owner,reason,L"SnapLite · 图片仍在",MB_OKCANCEL|MB_TOPMOST|MB_ICONWARNING)!=IDOK ||
                   !output::saveAs(owner,img,settings,path)) return;
            }
        }
    }
    if(copy && !copyImage(owner,img)) {
        if(!path.empty()) {
            pending={path,crop,doc.items,scroll.has_value()};
            success(path,&img,false);
        }
        return;
    }
    show(false);
    success(path,&img,copy);
    closeSession();
}

Image Session::image(bool marks) {
    Image img=scroll?scroll->image:extract(screens,crop);
    if(marks) flatten(img,scroll?Point{}:crop.origin(),doc,
                      {scroll?scroll->image.bounds():crop,scroll?&scroll->image:nullptr,scroll?nullptr:&screens});
    return img;
}

void Session::updateBar() {
    if(scroll && drag!=Drag::None) return;
    if(modal || !crop.valid() || drag!=Drag::None) return bar.hide();
    auto& s=primary();
    auto area=scroll?viewport():crop.clip(s.area);
    auto current=typing.field?typing.style:selected>=0?doc.items.at(selected)->style:style;
    bar.show(s.hwnd,area,s.work,s.dpi,tool,current,doc.undoable(),doc.redoable(),scroll.has_value(),textStyle(),settings.theme==2);
}
void Session::refresh() {
    if(layoutChanged || ending) return;
    for(auto& s:screens) {
        if(scroll && scroll->backBuffer && scroll->screen!=s.get()) continue;
        InvalidateRect(s->hwnd,nullptr,FALSE);
    }
    updateBar();
}

void Session::closeSession() {
    ending=true;
    PostQuitMessage(0);
}

void Session::recoverImage() {
    if(modal || ending) return;
    modal=true;
    endText(true);
    cancel();
    show(false);
    // The old desktop no longer matches the window coordinates. Keep the
    // frozen pixels and any completed long image until explicitly dismissed.
    if(crop.valid()) {
        while(MessageBoxW(owner,L"显示器布局已改变。是否将当前图片保存为 PNG？"
                              L"\n选择“否”将放弃图片并退出。",
                          L"SnapLite · 保留图片",MB_YESNO|MB_ICONQUESTION|MB_TOPMOST)==IDYES) {
            try {
                if(saveImage(owner,image(true))) break;
            } catch(...) {
                MessageBoxW(owner,L"暂时无法生成图片。请释放内存后重试。",L"SnapLite",MB_ICONWARNING|MB_TOPMOST);
            }
        }
    }
    closeSession();
}

static BOOL WINAPI acceptImage(void* context,const uint32_t* src,int w,int h) {
    try {
        if(!src || w<=0 || h<=0 || int64_t(w)*h>48'000'000 || h>30000) return FALSE;
        Image img(w,h);
        std::memcpy(img.pixels.data(),src,img.pixels.size()*4);
        *static_cast<Image*>(context)=std::move(img);
        return TRUE;
    } catch(...) { return FALSE; }
}

void Session::live(int id) {
    if(scroll) return;
    auto& s=primary();
    if(crop.clip(s.area)!=crop) {
        MessageBoxW(s.hwnd,L"请在同一块显示器内框选滚动或录制区域。",L"SnapLite",MB_TOPMOST);
        return;
    }
    Image result;
    SnapLiveOptions options{sizeof(SnapLiveOptions),SNAP_LIVE_API,
        id==CmdScroll?SNAP_SCROLL:SNAP_RECORD,native(crop),activate,&result,acceptImage};
    options.settings=&settings;
    if(id==CmdRecord) {
        if(stopRecording) ResetEvent(stopRecording);
        options.stopRecording=stopRecording;
        options.context=this;
        options.acceptImage=nullptr;
        options.saveRecording=[](void* context,const unsigned char* bytes,size_t n,int,int) {
            return static_cast<Session*>(context)->saveAnimation(bytes,n);
        };
    }
    show(false);
    DwmFlush();
    auto code=SnapLiveRun(&options);
    if(code==SNAP_WEBP_SAVED) return closeSession();
    if((code==SNAP_LONG_IMAGE || code==SNAP_LONG_EDIT) && !result.pixels.empty()) {
        scroll.emplace();
        scroll->image=std::move(result);
        scroll->original=std::move(doc);
        doc={};
        scroll->screen=&s;
        auto area=viewport();
        scroll->zoom=std::min(1.f,float(area.w())/scroll->image.width);
        scroll->offset=area.origin();
        zoom(0,{});
        tool=Tool::Move;
        selected=-1;
        if(code==SNAP_LONG_IMAGE && !settings.scrollEdit && !layoutChanged) {
            complete(CmdDone);
            if(ending) return;
        }
    }
    show(true);
}

void Session::styleMenu(int id) {
    auto current=typing.field?typing.style:selected>=0?doc.items.at(selected)->style:style;
    const bool isText=textStyle();
    const bool isMosaic=(selected>=0?doc.items.at(selected)->kind:tool)==Tool::Mosaic;
    if(isMosaic && id==CmdColor) return;
    auto menu=CreatePopupMenu();
    if(!menu) return;
    constexpr uint32_t colors[]={0xef4148,0xff9426,0xffdc40,0x10ad7a,0x2463eb,0x151b2f};
    constexpr const wchar_t* names[]={L"红色",L"橙色",L"黄色",L"绿色",L"蓝色",L"墨黑"};
    if(id==CmdColor) {
        for(int i=0;i<6;++i) AppendMenuW(menu,colors[i]==current.rgb?MF_CHECKED:0,i+1,names[i]);
        AppendMenuW(menu,0,7,L"自定义颜色…");
    } else if(isText) {
        for(int px:{14,18,22,26,32,40,48,64,80,96})
            AppendMenuW(menu,px==current.fontSize?MF_CHECKED:0,px,
                        (std::to_wstring(px)+L" px").c_str());
    } else if(isMosaic) {
        for(int width:{4,8,12,16,24,32,48,64}) AppendMenuW(menu,width==current.width?MF_CHECKED:0,width,
            (std::to_wstring(width)+L" px").c_str());
    } else {
        for(int width:{1,2,4,6,8,12,16}) AppendMenuW(menu,width==current.width?MF_CHECKED:0,width,
            (std::to_wstring(width)+L" px").c_str());
    }
    POINT pt{};
    GetCursorPos(&pt);
    auto pick=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_NONOTIFY,pt.x,pt.y,0,owner,nullptr);
    DestroyMenu(menu);
    if(!pick) return;
    if(id==CmdWeight && isText) current.fontSize=pick;
    else if(id==CmdWeight) current.width=pick;
    else if(pick==7) {
        static COLORREF custom[16]{};
        CHOOSECOLORW cc{sizeof(cc)};
        cc.hwndOwner=owner;
        cc.lpCustColors=custom;
        auto swap=[](DWORD c){ return RGB(GetBValue(c),GetGValue(c),GetRValue(c)); };
        cc.rgbResult=swap(current.rgb);
        cc.Flags=CC_FULLOPEN|CC_RGBINIT;
        if(!ChooseColorW(&cc)) return;
        current.rgb=swap(cc.rgbResult);
    } else current.rgb=colors[pick-1];
    if(selected<0 && typing.slot<0) {
        auto beforeChange=settings;
        if(id==CmdColor) settings.color=current.rgb;
        else if(isText) settings.fontSize=current.fontSize;
        else if(isMosaic) settings.mosaicSize=current.width;
        else if(tool==Tool::Oval) settings.ovalWidth=current.width;
        else if(tool==Tool::Arrow) settings.arrowWidth=current.width;
        else if(tool==Tool::Pen) settings.penWidth=current.width;
        else settings.boxWidth=current.width;
        if(!testSession) rememberBrush(beforeChange,settings);
    }
    if(typing.field) {
        typing.style=current;
        if(typing.slot<0) style=current;
        sizeTextBox(true);
    } else if(selected<0) style=current;
    else {
        Mark m=*doc.items.at(selected);
        m.style=current;
        if(m.kind==Tool::Text) measureText(m);
        doc.put(std::move(m),selected);
    }
}

void Session::command(int id) {
    if(modal || drag!=Drag::None || !crop.valid()) return;
    modal=true;
    try {
        if(typing.field && id!=CmdColor && id!=CmdWeight) endText(true);
        if(id>=CmdMove && id<=CmdMosaic) {
            auto next=Tool(id-CmdMove);
            tool=tool==next?Tool::Move:next;
            selected=-1;
            if(tool==Tool::Box) style.width=settings.boxWidth;
            if(tool==Tool::Oval) style.width=settings.ovalWidth;
            if(tool==Tool::Arrow) style.width=settings.arrowWidth;
            if(tool==Tool::Pen) style.width=settings.penWidth;
            if(tool==Tool::Mosaic) style.width=settings.mosaicSize;
        } else switch(id) {
        case CmdUndo: doc.undo(); selected=-1; break;
        case CmdRedo: doc.redo(); selected=-1; break;
        case CmdCancel: if(confirm()) closeSession(); break;
        case CmdSave: case CmdCopy: case CmdSaveAs: case CmdDone: complete(id); break;
        case CmdOcr: {
            if(settings.ocrProvider==L"off") {
                MessageBoxW(owner,L"文字识别已关闭。可在托盘的“设置 → 文字识别”中启用。",
                            L"SnapLite",MB_ICONINFORMATION|MB_TOPMOST);
                break;
            }
            bool finished=showOcr(owner,activate,[this]{
                auto original=image(false);
                if(settings.ocrSave) output::autoSave(settings,original,scroll.has_value());
                auto png=encodePng(original);
                show(false);
                return png;
            });
            if(finished) closeSession();
            else if(!IsWindowVisible(owner)) show(true);
            break;
        }
        case CmdScroll: case CmdRecord: live(id); break;
        case CmdColor: case CmdWeight: styleMenu(id); break;
        }
    } catch(...) {
        show(true);
        MessageBoxW(owner,L"操作未完成。请缩小选区或重试。",L"SnapLite",MB_ICONWARNING|MB_TOPMOST);
    }
    modal=false;
    if(layoutChanged) return recoverImage();
    if(typing.field) SetFocus(typing.field);
    refresh();
}

void Session::key(int k) {
    bool ctrl=GetKeyState(VK_CONTROL)<0,shift=GetKeyState(VK_SHIFT)<0;
    if(bar.key(k,shift)) return;
    if(k==VK_ESCAPE) return escape();
    if(k=='E' && drag==Drag::Choose) { preferEditor=true;return; }
    if(!crop.valid() || drag!=Drag::None) return;
    if(k==VK_RETURN) return command(CmdDone);
    if(ctrl && k=='C') return command(CmdCopy);
    if(ctrl && k=='S') return command(shift?CmdSaveAs:CmdSave);
    if(ctrl && k=='Z') return command(shift?CmdRedo:CmdUndo);
    if(ctrl && k=='Y') return command(CmdRedo);
    if(k=='T') return command(ctrl?CmdOcr:CmdText);
    if(k=='V') return command(CmdSelect);
    if(k=='R') return command(CmdBox);
    if(k=='O') return command(CmdOval);
    if(k=='A') return command(CmdArrow);
    if(k=='P') return command(CmdPen);
    if(k=='M') return command(CmdMosaic);
    if(k=='L') return command(CmdScroll);
    if(k=='W') return command(CmdRecord);
    if(k==VK_DELETE && selected>=0) {
        doc.remove(selected);
        selected=-1;
    } else if(k>=VK_LEFT && k<=VK_DOWN) {
        auto step=shift?10:1;
        Point d{step*((k==VK_RIGHT)-(k==VK_LEFT)),step*((k==VK_DOWN)-(k==VK_UP))};
        if(selected>=0) {
            Mark m=*doc.items.at(selected);
            m.move(d);
            doc.put(std::move(m),selected);
        } else if(scroll) {
            scroll->offset=scroll->offset-d;
            zoom(0,{});
        } else if(crop.moved(d).clip(world)==crop.moved(d)) crop=crop.moved(d);
    } else return;
    refresh();
}
}
