#pragma once
#include <array>
#include <cstdint>
#include <string>

namespace snap {
enum class Format { WebP, PNG, JPEG, BMP };
enum Mode { Capture, Direct, Fullscreen, Scroll, Record, Recognize, Folder, StopRecording };
inline constexpr wchar_t settingsKey[]=L"Software\\LightSnap";
struct Settings {
    bool autoStart=false, notify=true, sound=false, magnifier=true, dimensions=true, coordinates=false;
    int theme=0; // system / light / dark
    std::wstring language=L"zh-CN";
    // The index is also the persisted Hotkey slot. Bits 0x05 mean Shift + Alt.
    std::array<uint16_t,8> keys{0x055a,0x0558};
    std::wstring directory, pattern=L"{yyyy}-{MM}-{dd}_{HH}-{mm}-{ss}-{fff}";
    bool save=true, copy=true, webpLossless=true, dateFolder=false, openAfter=false;
    Format format=Format::WebP;
    int quality=90;
    uint32_t color=0xef4148, borderColor=0x2563eb;
    int boxWidth=4, ovalWidth=4, arrowWidth=4, penWidth=4, fontSize=32, mosaicSize=12, shade=45;
    bool bold=false, textBackground=false, rememberStyle=true;
    std::wstring font=L"Microsoft YaHei UI";
    bool scrollAuto=false, scrollBorder=true, scrollPreview=true, scrollDetect=true, scrollEdit=false;
    int previewSize=2, maxHeight=30000; // 0 small / 1 medium / 2 large
    int scrollLeft=0, scrollRight=0, fixedTop=0, fixedBottom=0;
    bool trimFixed=false;
    std::wstring scrollDirectory;
    int scrollFormat=-1; // -1 follows format
    int fps=10, maxSeconds=30, maxSide=1280, countdown=1, recordQuality=80;
    bool cursor=true, recordLossless=true, recordSave=true, recordPreview=false;
    std::wstring recordDirectory;
    std::wstring ocrProvider=L"windows-2x", ocrLanguage;
    bool ocrCopy=false, ocrPanel=true, ocrKeepLines=true, ocrSave=false;
};
Settings defaultSettings();
Settings loadSettings(const wchar_t* key=settingsKey);
bool saveSettings(const Settings& settings, std::wstring& error, const wchar_t* key=settingsKey);
void rememberBrush(const Settings& before, const Settings& after, const wchar_t* key=settingsKey);
std::wstring sampleName(const Settings& settings);
bool openFolder(const std::wstring& path);
bool darkTheme(int theme);
}
