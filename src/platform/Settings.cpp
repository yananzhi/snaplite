#include "core/Settings.h"
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <algorithm>
#include <cwchar>
#include <filesystem>
#include <stdexcept>
#include <type_traits>

namespace snap {
namespace {
namespace fs=std::filesystem;
struct Key {
    HKEY value{};
    ~Key(){if(value) RegCloseKey(value);}
};
DWORD number(HKEY key,const wchar_t* name,DWORD fallback) {
    DWORD data{},size=sizeof(data);
    return RegGetValueW(key,nullptr,name,RRF_RT_REG_DWORD,nullptr,&data,&size)==ERROR_SUCCESS?data:fallback;
}
template<class T> void field(HKEY key,const wchar_t* name,T& value,bool write) {
    if(write) {
        DWORD v=static_cast<DWORD>(value);
        if(RegSetValueExW(key,name,0,REG_DWORD,reinterpret_cast<const BYTE*>(&v),sizeof(v))!=ERROR_SUCCESS)
            throw std::runtime_error("registry");
    } else value=static_cast<T>(number(key,name,static_cast<DWORD>(value)));
}
void field(HKEY key,const wchar_t* name,std::wstring& value,bool write) {
    if(write) {
        if(RegSetValueExW(key,name,0,REG_SZ,reinterpret_cast<const BYTE*>(value.c_str()),
                          DWORD((value.size()+1)*sizeof(wchar_t)))!=ERROR_SUCCESS) throw std::runtime_error("registry");
    } else {
        DWORD bytes=0;
        if(RegGetValueW(key,nullptr,name,RRF_RT_REG_SZ,nullptr,nullptr,&bytes)!=ERROR_SUCCESS ||
           bytes<2 || bytes>65536) return;
        std::wstring buf(bytes/2+1,0);
        if(RegGetValueW(key,nullptr,name,RRF_RT_REG_SZ,nullptr,buf.data(),&bytes)==ERROR_SUCCESS)
            value=buf.c_str();
    }
}
void transfer(HKEY key,Settings& s,bool write) {
    auto io=[&](const wchar_t* name,auto& v){field(key,name,v,write);};
    for(size_t i=0;i<s.keys.size();++i) {
        const auto name=i?L"Hotkey"+std::to_wstring(i):L"Hotkey";
        io(name.c_str(),s.keys[i]);
    }
    io(L"AutoStart",s.autoStart); io(L"EditFirst",s.editFirst);
    io(L"Notify",s.notify); io(L"Sound",s.sound); io(L"Magnifier",s.magnifier);
    io(L"Dimensions",s.dimensions); io(L"Coordinates",s.coordinates);
    io(L"Theme",s.theme); io(L"Language",s.language);
    io(L"Directory",s.directory); io(L"Pattern",s.pattern);
    io(L"Save",s.save); io(L"Copy",s.copy); io(L"Format",s.format);
    io(L"Lossless",s.webpLossless); io(L"Quality",s.quality);
    io(L"DateFolder",s.dateFolder); io(L"OpenAfter",s.openAfter);
    io(L"Color",s.color); io(L"BorderColor",s.borderColor); io(L"Shade",s.shade);
    io(L"BoxWidth",s.boxWidth); io(L"OvalWidth",s.ovalWidth);
    io(L"ArrowWidth",s.arrowWidth); io(L"PenWidth",s.penWidth);
    io(L"Font",s.font); io(L"FontSize",s.fontSize); io(L"Bold",s.bold);
    io(L"TextBackground",s.textBackground); io(L"MosaicSize",s.mosaicSize); io(L"RememberStyle",s.rememberStyle);
    io(L"ScrollAuto",s.scrollAuto); io(L"ScrollBorder",s.scrollBorder); io(L"ScrollPreview",s.scrollPreview);
    io(L"ScrollDetect",s.scrollDetect); io(L"ScrollEdit",s.scrollEdit); io(L"PreviewSize",s.previewSize);
    io(L"ScrollLeft",s.scrollLeft); io(L"ScrollRight",s.scrollRight); io(L"FixedTop",s.fixedTop);
    io(L"FixedBottom",s.fixedBottom); io(L"TrimFixed",s.trimFixed);
    io(L"MaxHeight",s.maxHeight); io(L"ScrollDirectory",s.scrollDirectory); io(L"ScrollFormat",s.scrollFormat);
    io(L"Fps",s.fps); io(L"MaxSeconds",s.maxSeconds); io(L"MaxSide",s.maxSide);
    io(L"Countdown",s.countdown); io(L"RecordQuality",s.recordQuality); io(L"Cursor",s.cursor);
    io(L"RecordLossless",s.recordLossless); io(L"RecordSave",s.recordSave);
    io(L"RecordPreview",s.recordPreview); io(L"RecordDirectory",s.recordDirectory);
    io(L"OcrProvider",s.ocrProvider); io(L"OcrLanguage",s.ocrLanguage); io(L"OcrCopy",s.ocrCopy);
    io(L"OcrPanel",s.ocrPanel); io(L"OcrKeepLines",s.ocrKeepLines); io(L"OcrSave",s.ocrSave);
}
bool updateStartup(bool enabled) {
    Key run;
    if(RegCreateKeyExW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                       0,nullptr,0,KEY_SET_VALUE,nullptr,&run.value,nullptr)!=ERROR_SUCCESS) return false;
    if(!enabled) {
        auto code=RegDeleteValueW(run.value,L"LightSnap");
        return code==ERROR_SUCCESS || code==ERROR_FILE_NOT_FOUND;
    }
    std::wstring exe(32768,0);
    DWORD n=GetModuleFileNameW(nullptr,exe.data(),DWORD(exe.size()));
    if(!n || n>=exe.size()) return false;
    exe=L"\""+exe.substr(0,n)+L"\" --startup";
    return RegSetValueExW(run.value,L"LightSnap",0,REG_SZ,reinterpret_cast<const BYTE*>(exe.c_str()),
        DWORD((exe.size()+1)*sizeof(wchar_t)))==ERROR_SUCCESS;
}
void normalize(Settings& s) {
    if(!s.save && !s.copy) s.copy=true;
    if(!s.recordSave && !s.recordPreview) s.recordPreview=true;
    if(!s.ocrPanel) s.ocrCopy=true;
    if(int(s.format)<0 || int(s.format)>3) s.format=Format::WebP;
    s.scrollFormat=std::clamp(s.scrollFormat,-1,3);
    s.theme=std::clamp(s.theme,0,2);
    s.quality=std::clamp(s.quality,1,100);
    s.recordQuality=std::clamp(s.recordQuality,1,100);
    s.shade=std::clamp(s.shade,0,90);
    s.fps=std::clamp(s.fps,1,30);
    s.maxSeconds=std::clamp(s.maxSeconds,1,120);
    s.maxSide=std::clamp(s.maxSide,0,16383);
    s.countdown=std::clamp(s.countdown,0,10);
    s.previewSize=std::clamp(s.previewSize,0,2);
    s.maxHeight=std::clamp(s.maxHeight,1000,30000);
    for(auto* v:{&s.scrollLeft,&s.scrollRight,&s.fixedTop,&s.fixedBottom}) *v=std::clamp(*v,0,30000);
    for(auto* v:{&s.boxWidth,&s.ovalWidth,&s.arrowWidth,&s.penWidth}) *v=std::clamp(*v,1,64);
    s.fontSize=std::clamp(s.fontSize,8,240);
    s.mosaicSize=std::clamp(s.mosaicSize,2,120);
    if(s.font.empty()) s.font=Settings{}.font;
    if(s.pattern.empty()) s.pattern=Settings{}.pattern;
}
}
Settings defaultSettings() {
    Settings s;
    PWSTR path=nullptr;
    if(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures,KF_FLAG_DONT_VERIFY,nullptr,&path))) {
        s.directory=(fs::path(path)/L"SnapLite").wstring();
        CoTaskMemFree(path);
    }
    return s;
}

Settings loadSettings(const wchar_t* key) {
    Settings s;
    Key h;
    if(RegOpenKeyExW(HKEY_CURRENT_USER,key,0,KEY_QUERY_VALUE,&h.value)==ERROR_SUCCESS)
        transfer(h.value,s,false);
    if(s.directory.empty()) s.directory=defaultSettings().directory;
    normalize(s);
    return s;
}

bool saveSettings(const Settings& proposed,std::wstring& error,const wchar_t* key) {
    auto s=proposed;
    error.clear();
    if(!s.save && !s.copy) error=L"请至少保留保存文件或复制图片中的一项。";
    else if(!s.recordSave && !s.recordPreview) error=L"请至少保留录制自动保存或预览中的一项。";
    else if(s.pattern.empty() || s.pattern.size()>180 || s.pattern.find_first_of(L"<>:\"/\\|?*\r\n")!=s.pattern.npos ||
            s.pattern.back()==L'.' || s.pattern.back()==L' ') error=L"文件名模板为空、过长或包含无效字符。";
    else if(!fs::path(s.directory).is_absolute() ||
            (!s.scrollDirectory.empty() && !fs::path(s.scrollDirectory).is_absolute()) ||
            (!s.recordDirectory.empty() && !fs::path(s.recordDirectory).is_absolute()))
        error=L"请为保存位置选择完整的文件夹路径。";
    for(size_t i=0; i<s.keys.size() && error.empty(); ++i)
        if(s.keys[i] && std::find(s.keys.begin(),s.keys.begin()+i,s.keys[i])!=s.keys.begin()+i)
            error=L"两个操作使用了相同的快捷键。";
    if(!error.empty()) return false;
    normalize(s);
    Key h;
    if(RegCreateKeyExW(HKEY_CURRENT_USER,key,0,nullptr,0,KEY_QUERY_VALUE|KEY_SET_VALUE,nullptr,&h.value,nullptr)!=ERROR_SUCCESS) {
        error=L"无法打开用户设置。";
        return false;
    }
    const bool old=number(h.value,L"AutoStart",0)!=0;
    const bool startup=std::wstring_view(key)==settingsKey && (old!=s.autoStart || s.autoStart);
    if(startup && !updateStartup(s.autoStart)) {
        error=L"无法更改开机启动设置。"; return false;
    }
    try { transfer(h.value,s,true); }
    catch(...) {
        if(startup) updateStartup(old);
        error=L"无法保存设置。"; return false;
    }
    return true;
}

void rememberBrush(const Settings& before,const Settings& after,const wchar_t* key) {
    if(!before.rememberStyle) return;
    Key h;
    if(RegCreateKeyExW(HKEY_CURRENT_USER,key,0,nullptr,0,KEY_QUERY_VALUE|KEY_SET_VALUE,nullptr,&h.value,nullptr)!=ERROR_SUCCESS ||
       !number(h.value,L"RememberStyle",1)) return;
    // An editor may outlive a settings window. Never overwrite a newer preference.
    auto update=[&](const wchar_t* name,DWORD oldValue,DWORD next) {
        if(oldValue!=next && number(h.value,name,oldValue)==oldValue)
            RegSetValueExW(h.value,name,0,REG_DWORD,reinterpret_cast<const BYTE*>(&next),sizeof(next));
    };
    update(L"Color",before.color,after.color);
    update(L"BoxWidth",before.boxWidth,after.boxWidth);
    update(L"OvalWidth",before.ovalWidth,after.ovalWidth);
    update(L"ArrowWidth",before.arrowWidth,after.arrowWidth);
    update(L"PenWidth",before.penWidth,after.penWidth);
    update(L"MosaicSize",before.mosaicSize,after.mosaicSize);
    update(L"FontSize",before.fontSize,after.fontSize);
}

std::wstring sampleName(const Settings& s) {
    SYSTEMTIME t{};
    GetLocalTime(&t);
    std::wstring name=s.pattern;
    auto apply=[&](const wchar_t* token, int value,int digits) {
        wchar_t numberText[12]{};
        swprintf_s(numberText,L"%0*d",digits,value);
        for(size_t at=0;(at=name.find(token,at))!=name.npos;at+=digits)
            name.replace(at,wcslen(token),numberText);
    };
    apply(L"{yyyy}",t.wYear,4); apply(L"{MM}",t.wMonth,2); apply(L"{dd}",t.wDay,2);
    apply(L"{HH}",t.wHour,2); apply(L"{mm}",t.wMinute,2);
    apply(L"{ss}",t.wSecond,2); apply(L"{fff}",t.wMilliseconds,3);
    constexpr const wchar_t* suffix[]={L".webp",L".png",L".jpg",L".bmp"};
    return name+suffix[std::clamp(int(s.format),0,3)];
}

bool openFolder(const std::wstring& path) {
    std::error_code ec;
    if(!fs::path(path).is_absolute()) return false;
    fs::create_directories(path,ec);
    return !ec && fs::is_directory(path,ec) &&
           INT_PTR(ShellExecuteW(nullptr,L"open",path.c_str(),nullptr,nullptr,SW_SHOWNORMAL))>32;
}
bool darkTheme(int theme) {
    if(theme) return theme==2;
    DWORD light=1,bytes=sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme",RRF_RT_REG_DWORD,nullptr,&light,&bytes);
    return !light;
}
}
