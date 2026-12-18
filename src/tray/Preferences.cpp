#include "Preferences.h"
#include "Tray.h"
#include "Resource.h"
#include "app/Help.h"
#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shobjidl.h>
#include <gdiplus.h>
#include <wrl/client.h>
#include <windowsx.h>
#include <algorithm>
#include <deque>
#include <memory>
#include <vector>

namespace snap {
namespace {
enum Page { General, Shortcuts, Output, Drawing, Scrolling, Recording, Ocr, About, Pages };
constexpr const wchar_t* titles[] = {
    L"常规", L"快捷键", L"保存与复制", L"标注", L"滚动截图", L"录制", L"文字识别", L"关于"
};
constexpr const wchar_t* symbols[] = {
    L"\xE713", L"\xE765", L"\xE74E", L"\xE70F", L"\xE8CB", L"\xE714", L"\xE8C1", L"\xE946"
};
constexpr int left = 192, right = 694, top = 62, sidebar = 166, guideWidth = 134;
enum Kind { Action, Nav, Toggle, Swatch, Key, Choice, Text, Number, Scrollbar };

struct Palette {
    COLORREF bg, card, text, secondary, edge, field, stroke, hover, tint, accent, primary, onPrimary, error;
};
Palette palette(bool dark, bool contrast) {
    if (contrast) {
        const auto paper = GetSysColor(COLOR_WINDOW), ink = GetSysColor(COLOR_WINDOWTEXT);
        const auto selected = GetSysColor(COLOR_HIGHLIGHT), label = GetSysColor(COLOR_HIGHLIGHTTEXT);
        return {paper, paper, ink, ink, ink, paper, ink, paper, selected, label, selected, label, ink};
    }
    if (dark) return {
        RGB(23,28,38), RGB(33,40,54), RGB(240,244,251), RGB(177,189,209), RGB(51,60,76),
        RGB(40,49,65), RGB(72,85,106), RGB(53,65,84), RGB(35,60,105), RGB(141,184,255),
        RGB(37,99,235), RGB(255,255,255), RGB(255,147,138)
    };
    return {
        RGB(245,247,251), RGB(255,255,255), RGB(23,32,51), RGB(92,107,131), RGB(227,232,241),
        RGB(255,255,255), RGB(203,212,227), RGB(238,243,251), RGB(231,239,255), RGB(29,87,213),
        RGB(37,99,235), RGB(255,255,255), RGB(186,45,44)
    };
}

void fill(HDC dc, RECT r, COLORREF color) {
    SetDCBrushColor(dc, color);
    FillRect(dc, &r, (HBRUSH)GetStockObject(DC_BRUSH));
}

void rounded(HDC dc, RECT box, int radius, COLORREF body, COLORREF edge) {
    using namespace Gdiplus;
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    GraphicsPath path;
    const int d = radius * 2;
    path.AddArc(box.left, box.top, d, d, 180, 90);
    path.AddArc(box.right - d, box.top, d, d, 270, 90);
    path.AddArc(box.right - d, box.bottom - d, d, d, 0, 90);
    path.AddArc(box.left, box.bottom - d, d, d, 90, 90);
    path.CloseFigure();
    auto color = [](COLORREF c) { return Color(GetRValue(c), GetGValue(c), GetBValue(c)); };
    SolidBrush brush(color(body));
    g.FillPath(&brush, &path);
    if (body != edge) {
        Pen pen(color(edge), 1.0f);
        g.DrawPath(&pen, &path);
    }
}

void label(HDC dc, RECT r, const std::wstring& text, HFONT font, COLORREF color, UINT flags = DT_LEFT) {
    auto old = SelectObject(dc, font);
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, text.c_str(), -1, &r, DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS | flags);
    SelectObject(dc, old);
}

std::wstring read(HWND hwnd) {
    std::wstring value(GetWindowTextLengthW(hwnd) + 1, L'\0');
    value.resize(GetWindowTextW(hwnd, value.data(), int(value.size())));
    return value;
}

std::wstring fileSize() {
    wchar_t exe[32768]{}, text[48]{};
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe)) ||
        !GetFileAttributesExW(exe, GetFileExInfoStandard, &data)) return {};
    swprintf_s(text, L"%.2f MB", data.nFileSizeLow / 1048576.0);
    return text;
}

struct Widget {
    Kind kind;
    HWND hwnd;
    int width;
    std::function<void()> populate, change;
    std::function<bool()> valid;
    uint32_t* color = nullptr;
};
struct Row {
    Page page;
    std::wstring title, tip;
    std::vector<Widget*> items;
    std::function<bool()> when;
    int y = 0, width = 0;
    int height() const { return page == Shortcuts ? 43 : tip.empty() ? 45 : 60; }
};

struct Panel {
    HWND& window;
    HICON icon;
    Settings draft;
    Commit commit;
    std::wstring conflict;
    ULONG_PTR token{};
    HWND bar{}, hot{}, status{}, copyOption{}, detectOption{}, topField{};
    std::deque<Widget> widgets;
    std::deque<Row> rows;
    std::array<Row*,3> paths{};
    Row *example{}, *brand{};
    Page page = General;
    int dpi = 96, height = 520, position = 0, extent = 0, wheel = 0;
    bool changing = true, error = false, contrast = false;
    Palette colors{};
    HFONT regular{}, hintFont{}, title{}, emphasis{}, glyph{}, latin{}, brandFont{};
    HICON logo{};
    HBRUSH field{};
    COLORREF customColors[16]{};
    int engine = 0;
    std::wstring adapter;
    int px(int n) const { return MulDiv(n, dpi, 96); }
    RECT box(int x, int y, int w, int h) const {
        return {px(x), px(y), px(x + w), px(y + h)};
    }
    int view() const { return height - top - 64; }
    void cleanup() {
        for (auto f : {regular, hintFont, title, emphasis, glyph, latin, brandFont}) DeleteObject(f);
        if (logo) DestroyIcon(logo);
    }
    ~Panel() {
        cleanup();
        DeleteObject(field);
        if (token) Gdiplus::GdiplusShutdown(token);
    }

    void message(const std::wstring& text = {}, bool failed = false) {
        error = failed;
        SetWindowTextW(status, text.c_str());
        InvalidateRect(status, nullptr, TRUE);
    }
    Widget& add(Kind kind, const std::wstring& name, int width, int id = 0, DWORD extra = 0) {
        if (!id) id = 2000 + int(widgets.size());
        const auto cls = kind == Key ? HOTKEY_CLASSW : kind == Choice ? WC_COMBOBOXW :
                         (kind == Text || kind == Number) ? WC_EDITW : WC_BUTTONW;
        auto h = CreateWindowExW(0, cls, name.c_str(), WS_CHILD | WS_TABSTOP | extra,
                                 0, 0, 0, 0, window, HMENU(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
        auto& w = widgets.emplace_back(Widget{kind, h, width});
        SetWindowSubclass(h, control, kind, DWORD_PTR(this));
        if (!rows.empty() && id != IDOK && id != IDCANCEL) {
            rows.back().items.push_back(&w);
            rows.back().width += width + 8;
        }
        return w;
    }

    Row& row(const wchar_t* name, const wchar_t* tip = L"") {
        return rows.emplace_back(Row{page, name, tip});
    }
    Row& toggle(const wchar_t* name, bool& value, const wchar_t* tip = L"", int id = 0) {
        auto& entry = row(name, tip);
        auto& w = add(Toggle, name, 44, id, BS_AUTOCHECKBOX);
        w.populate = [h=w.hwnd, &value] { Button_SetCheck(h, value); };
        w.change = [h=w.hwnd, &value] { value = Button_GetCheck(h) == BST_CHECKED; };
        return entry;
    }
    template<typename T>
    Row& choice(const wchar_t* name, T& value, std::initializer_list<const wchar_t*> values,
                int id = 0, int offset = 0, const wchar_t* tip = L"") {
        auto& entry = row(name, tip);
        auto& w = add(Choice, L"", 190, id, CBS_DROPDOWNLIST | CBS_HASSTRINGS | CBS_OWNERDRAWFIXED | WS_VSCROLL);
        for (auto text : values) ComboBox_AddString(w.hwnd, text);
        w.populate = [h=w.hwnd, &value, offset] { ComboBox_SetCurSel(h, int(value) - offset); };
        w.change = [h=w.hwnd, &value, offset] { value = T(ComboBox_GetCurSel(h) + offset); };
        return entry;
    }
    Row& number(const wchar_t* name, int& value, const wchar_t* tip, int low, int high,
                bool allowZero = false, int id = 0) {
        auto& entry = row(name, tip);
        auto& w = add(Number, L"", 90, id, ES_NUMBER | ES_CENTER);
        SendMessageW(w.hwnd, EM_SETLIMITTEXT, 5, 0);
        w.populate = [h=w.hwnd, &value] { SetWindowTextW(h, std::to_wstring(value).c_str()); };
        w.change = [h=w.hwnd, &value] {
            const auto s = read(h);
            value = s.empty() || s.find_first_not_of(L"0123456789") != s.npos ? -1 : _wtoi(s.c_str());
        };
        w.valid = [&value, low, high, allowZero] {
            return (value >= low && value <= high) || (allowZero && !value);
        };
        return entry;
    }
    Row& edit(const wchar_t* name, std::wstring& value, int limit, int id = 0, int width = 256) {
        auto& entry = row(name);
        auto& w = add(Text, L"", width, id, ES_AUTOHSCROLL);
        SendMessageW(w.hwnd, EM_SETLIMITTEXT, limit, 0);
        w.populate = [h=w.hwnd, &value] { SetWindowTextW(h, value.c_str()); };
        w.change = [h=w.hwnd, &value] { value = read(h); };
        return entry;
    }
    void location(int index, std::wstring& path) {
        paths[index] = &row(L"保存位置");
        add(Action, L"更改", 64).change = [this, &path] {
            using Microsoft::WRL::ComPtr;
            ComPtr<IFileOpenDialog> picker;
            if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&picker)))) {
                message(L"无法打开文件夹选择器。", true);
                return;
            }
            picker->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_DONTADDTORECENT);
            picker->SetTitle(L"选择保存位置");
            ComPtr<IShellItem> folder;
            if (SUCCEEDED(SHCreateItemFromParsingName((path.empty() ? draft.directory : path).c_str(),
                                                      nullptr, IID_PPV_ARGS(&folder)))) picker->SetFolder(folder.Get());
            if (FAILED(picker->Show(window))) return;
            PWSTR selected = nullptr;
            if (SUCCEEDED(picker->GetResult(folder.ReleaseAndGetAddressOf())) &&
                SUCCEEDED(folder->GetDisplayName(SIGDN_FILESYSPATH, &selected))) {
                path = selected;
                CoTaskMemFree(selected);
            }
        };
        add(Action, L"打开", 64).change = [this, &path] {
            auto target = path.empty() ? draft.directory : path;
            if (draft.dateFolder) {
                SYSTEMTIME time{};
                GetLocalTime(&time);
                wchar_t date[16]{};
                swprintf_s(date, L"%04u-%02u-%02u", time.wYear, time.wMonth, time.wDay);
                if (!target.empty() && target.back() != L'\\') target += L'\\';
                target += date;
            }
            if (!openFolder(target))
                message(L"无法打开文件夹，请检查保存位置和权限。", true);
        };
        if (index) add(Action, L"跟随截图", 84).change = [&path] { path.clear(); };
    }
    void swatch(const wchar_t* name, uint32_t& color) {
        row(name);
        auto& w = add(Swatch, name, 128);
        w.color = &color;
        w.change = [this, &color] {
            CHOOSECOLORW cc{sizeof(cc)};
            cc.hwndOwner = window;
            cc.rgbResult = RGB(color >> 16, color >> 8, color);
            cc.lpCustColors = customColors;
            cc.Flags = CC_FULLOPEN | CC_RGBINIT;
            if (ChooseColorW(&cc)) color = RGB(GetBValue(cc.rgbResult), GetGValue(cc.rgbResult), GetRValue(cc.rgbResult));
        };
    }
    void create() {
        auto& s = draft;
        for (int i = 0; i < Pages; ++i) add(Nav, titles[i], 142, IDC_PAGE + i);
        add(Action, L"使用帮助", guideWidth, IDC_HELP_GUIDE);
        toggle(L"开机启动", s.autoStart, L"登录 Windows 时在托盘运行", IDC_STARTUP);
        toggle(L"显示成功通知", s.notify);
        toggle(L"播放提示音", s.sound);
        toggle(L"像素放大镜", s.magnifier);
        toggle(L"显示选区尺寸", s.dimensions);
        toggle(L"显示光标坐标", s.coordinates);
        choice(L"主题", s.theme, {L"跟随系统", L"浅色", L"深色"}, IDC_THEME);
        row(L"界面语言", L"简体中文");

        page = Shortcuts;
        for (int i : {Capture, Direct, Recognize, Scroll, Record, Fullscreen, Folder, StopRecording}) {
            row(keyNames[i], i == Capture ? L"显示工具栏" :
                             i == Direct ? L"松手即保存或复制" : L"");
            auto& key = add(Key, L"", 202, IDC_HOTKEY + i);
            key.populate = [this, i] { SendDlgItemMessageW(window, IDC_HOTKEY + i, HKM_SETHOTKEY, draft.keys[i], 0); };
            add(Action, L"清除", 55, IDC_CLEAR + i);
            add(Action, L"默认", 55, IDC_DEFAULT + i);
        }
        page = Output;
        location(0, s.directory);
        toggle(L"自动保存到文件夹", s.save, L"", IDC_SAVE);
        toggle(L"复制图片到剪贴板", s.copy, L"", IDC_COPY);
        choice(L"图片格式", s.format, {L"WebP", L"PNG", L"JPEG", L"BMP"}, IDC_FORMAT);
        toggle(L"无损压缩", s.webpLossless).when = [&s] { return s.format == Format::WebP; };
        number(L"图片质量", s.quality, L"1 – 100 %", 1, 100, false, IDC_OUTPUT_QUALITY).when = [&s] {
            return s.format == Format::JPEG || (s.format == Format::WebP && !s.webpLossless);
        };
        edit(L"文件名模板", s.pattern, 160, IDC_PATTERN, 343);
        example = &row(L"文件名示例");
        toggle(L"按日期创建子文件夹", s.dateFolder);
        toggle(L"保存后打开文件夹", s.openAfter);

        page = Drawing;
        swatch(L"默认标注颜色", s.color);
        number(L"矩形线宽", s.boxWidth, L"1 – 64 像素", 1, 64);
        number(L"椭圆线宽", s.ovalWidth, L"1 – 64 像素", 1, 64);
        number(L"箭头线宽", s.arrowWidth, L"1 – 64 像素", 1, 64);
        number(L"画笔粗细", s.penWidth, L"1 – 64 像素", 1, 64);
        edit(L"文字字体", s.font, LF_FACESIZE - 1);
        number(L"文字大小", s.fontSize, L"8 – 240 像素", 8, 240);
        toggle(L"文字加粗", s.bold);
        toggle(L"文字背景", s.textBackground);
        number(L"马赛克大小", s.mosaicSize, L"2 – 120 像素", 2, 120);
        toggle(L"记住上次标注样式", s.rememberStyle);
        swatch(L"选区边框颜色", s.borderColor);
        number(L"遮罩不透明度", s.shade, L"0 – 90 %", 0, 90);

        page = Scrolling;
        choice(L"滚动方式", s.scrollAuto, {L"手动滚动", L"自动滚动"});
        toggle(L"显示选区边框", s.scrollBorder);
        toggle(L"显示拼接预览", s.scrollPreview);
        choice(L"预览大小", s.previewSize, {L"小", L"中", L"大"}).when = [&s] { return s.scrollPreview; };
        toggle(L"自动识别固定栏", s.scrollDetect, L"手动填写顶部或底部高度时，优先使用手动值");
        detectOption = widgets.back().hwnd;
        toggle(L"裁掉固定栏", s.trimFixed, L"保存时移除手动设置的顶部和底部区域");
        number(L"左侧边界", s.scrollLeft, L"0 – 30,000 像素，0 表示自动", 0, 30000);
        number(L"右侧边界", s.scrollRight, L"0 – 30,000 像素，0 表示自动", 0, 30000);
        number(L"顶部固定栏", s.fixedTop, L"0 – 30,000 像素，0 表示自动", 0, 30000);
        topField = widgets.back().hwnd;
        number(L"底部固定栏", s.fixedBottom, L"0 – 30,000 像素，0 表示自动", 0, 30000);
        number(L"最大高度", s.maxHeight, L"1,000 – 30,000 像素，总计不超过 4,800 万像素", 1000, 30000);
        toggle(L"完成后进入编辑", s.scrollEdit);
        choice(L"长图格式", s.scrollFormat, {L"跟随截图", L"WebP", L"PNG", L"JPEG", L"BMP"}, 0, -1);
        location(1, s.scrollDirectory);

        page = Recording;
        number(L"帧率", s.fps, L"1 – 30 帧 / 秒", 1, 30, false, IDC_RECORD_FPS);
        number(L"最长录制时间", s.maxSeconds, L"1 – 120 秒", 1, 120);
        number(L"长边上限", s.maxSide, L"320 – 16,383 像素，0 表示原始尺寸", 320, 16383, true);
        toggle(L"录制鼠标指针", s.cursor);
        number(L"开始倒计时", s.countdown, L"0 – 10 秒，0 表示立即录制", 0, 10);
        toggle(L"无损压缩", s.recordLossless, L"生成循环播放的 WebP 动图");
        number(L"动图质量", s.recordQuality, L"1 – 100 %", 1, 100).when = [&s] { return !s.recordLossless; };
        toggle(L"停止后自动保存", s.recordSave);
        toggle(L"停止后显示预览", s.recordPreview);
        location(2, s.recordDirectory);

        page = Ocr;
        choice(L"识别服务", engine, {L"Windows · 放大 2×", L"Windows · 原图", L"关闭", L"外接服务"});
        edit(L"服务 ID", adapter, 96).when = [this] { return engine == 3; };
        constexpr const wchar_t* languages[] = {L"", L"zh-Hans", L"zh-Hant", L"en-US", L"ja-JP", L"ko-KR"};
        row(L"识别语言", L"需安装对应的 Windows 识别语言包").when = [this] { return engine < 2; };
        auto& lang = add(Choice, L"", 190, 0, CBS_DROPDOWNLIST | CBS_HASSTRINGS | CBS_OWNERDRAWFIXED | WS_VSCROLL);
        for (auto text : {L"自动", L"简体中文", L"繁体中文", L"英语", L"日语", L"韩语"}) ComboBox_AddString(lang.hwnd, text);
        lang.populate = [h=lang.hwnd,&s,languages] {
            auto pos = std::find(std::begin(languages), std::end(languages), s.ocrLanguage);
            ComboBox_SetCurSel(h, pos == std::end(languages) ? 0 : int(pos - std::begin(languages)));
        };
        lang.change = [h=lang.hwnd,&s,languages] {
            const int i = ComboBox_GetCurSel(h);
            if (i >= 0 && i < int(std::size(languages))) s.ocrLanguage = languages[i];
        };
        toggle(L"显示结果面板", s.ocrPanel, L"关闭面板后，识别结果将自动复制");
        toggle(L"自动复制识别结果", s.ocrCopy);
        copyOption = widgets.back().hwnd;
        toggle(L"保留换行", s.ocrKeepLines);
        toggle(L"同时保存原截图", s.ocrSave);

        page = About;
        auto version = L"0.6.0  ·  Windows x64  ·  " + fileSize();
        brand = &row(L"版本信息", version.c_str());
        row(L"第三方许可", L"查看内置组件的版权和许可声明");
        add(Action, L"查看许可", 100, IDC_LICENSES);
        row(L"恢复默认设置", L"将重置全部页面，应用后生效");
        add(Action, L"恢复默认", 100, IDC_RESET).change = [this] {
            draft = defaultSettings();
            populate();
            message(L"已恢复默认值，点击“应用”保存。");
        };

        status = CreateWindowW(WC_STATICW, L"", WS_CHILD | WS_VISIBLE | SS_NOPREFIX,
                               0, 0, 0, 0, window, HMENU(IDC_STATUS), GetModuleHandleW(nullptr), nullptr);
        add(Action, L"应用", 86, IDOK, BS_DEFPUSHBUTTON);
        add(Action, L"关闭", 86, IDCANCEL);
        bar = CreateWindowW(WC_SCROLLBARW, L"", WS_CHILD | SBS_VERT,
                            0, 0, 0, 0, window, nullptr, GetModuleHandleW(nullptr), nullptr);
        SetWindowSubclass(bar, control, Scrollbar, DWORD_PTR(this));
        page = conflict.empty() ? General : Shortcuts;
        populate();
        message(conflict, !conflict.empty());
    }

    void populate() {
        changing = true;
        auto& value = draft.ocrProvider;
        engine = value == L"windows-2x" ? 0 : value == L"windows" ? 1 : value == L"off" ? 2 : 3;
        adapter = engine == 3 ? value : L"";
        for (auto& w : widgets) if (w.populate) w.populate();
        changing = false;
        theme();
        refresh();
    }

    void theme() {
        HIGHCONTRASTW hc{sizeof(hc)};
        contrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON);
        const BOOL dark = !contrast && darkTheme(draft.theme);
        colors = palette(dark != FALSE, contrast);
        DeleteObject(field);
        field = CreateSolidBrush(colors.field);
        DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    }
    void refresh() {
        auto& s = draft;
        paths[0]->tip = s.directory;
        paths[1]->tip = s.scrollDirectory.empty() ? L"跟随截图" : s.scrollDirectory;
        paths[2]->tip = s.recordDirectory.empty() ? L"跟随截图" : s.recordDirectory;
        example->tip = sampleName(s);
        Button_SetCheck(copyOption, !s.ocrPanel || s.ocrCopy);
        EnableWindow(copyOption, s.ocrPanel);
        updateDetection();
        layout();
    }
    void updateDetection() {
        const bool automatic = draft.fixedTop <= 0 && draft.fixedBottom <= 0;
        Button_SetCheck(detectOption, automatic && draft.scrollDetect);
        EnableWindow(detectOption, automatic);
    }

    void apply() {
        for (const auto& r : rows) {
            if (r.when && !r.when()) continue;
            for (auto* w : r.items) if (w->valid && !w->valid()) {
                navigate(r.page);
                SetFocus(w->hwnd);
                Edit_SetSel(w->hwnd, 0, -1);
                message(L"“" + r.title + L"”超出范围，请重新输入。", true);
                return;
            }
        }
        for (int i = 0; i < int(draft.keys.size()); ++i)
            draft.keys[i] = WORD(SendDlgItemMessageW(window, IDC_HOTKEY + i, HKM_GETHOTKEY, 0, 0));
        draft.ocrProvider = engine == 0 ? L"windows-2x" : engine == 1 ? L"windows" : engine == 2 ? L"off" : adapter;
        if (engine == 3 && adapter.empty()) {
            navigate(Ocr);
            message(L"请填写外接服务 ID。", true);
            return;
        }
        if (!draft.save && !draft.copy) {
            navigate(Output);
            message(L"请至少开启自动保存或复制图片。", true);
            return;
        }
        if (draft.trimFixed && !draft.fixedTop && !draft.fixedBottom) {
            navigate(Scrolling);
            SetFocus(topField);
            message(L"请先填写顶部或底部固定栏的高度。", true);
            return;
        }
        if (!draft.recordSave && !draft.recordPreview) {
            navigate(Recording);
            message(L"请至少开启录制自动保存或预览。", true);
            return;
        }
        auto next = draft;
        if (!next.ocrPanel) next.ocrCopy = true;
        const auto failure = commit(next);
        if (failure.find(L"快捷键") != failure.npos || failure.find(L"组合键") != failure.npos)
            navigate(Shortcuts);
        if (failure.find(L"文件名") != failure.npos) {
            navigate(Output);
            SetFocus(GetDlgItem(window, IDC_PATTERN));
        }
        message(failure.empty() ? L"设置已应用" : failure, !failure.empty());
    }
    void navigate(Page target) {
        page = target;
        position = 0;
        message(page == Shortcuts ? L"单击输入框，按下新的组合键。" : L"");
        layout();
        SetFocus(GetDlgItem(window, IDC_PAGE + page));
    }

    void resize(int newDpi, const RECT* suggested = nullptr) {
        cleanup();
        POINT pt{};
        if (suggested) pt = {suggested->left, suggested->top};
        else GetCursorPos(&pt);
        MONITORINFO screen{sizeof(screen)};
        GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &screen);
        RECT frame{};
        AdjustWindowRectExForDpi(&frame, DWORD(GetWindowLongPtrW(window, GWL_STYLE)), FALSE,
                                 DWORD(GetWindowLongPtrW(window, GWL_EXSTYLE)), newDpi);
        const auto area = screen.rcWork;
        const int roomW = area.right - area.left - frame.right + frame.left;
        const int roomH = area.bottom - area.top - frame.bottom + frame.top;
        // A high-scale laptop or portrait monitor may have fewer than 720 logical pixels.
        dpi = std::max(72, std::min({newDpi, roomW * 96 / 720, roomH * 96 / 336}));
        auto make = [this](int size, int weight = FW_NORMAL, const wchar_t* face = L"Microsoft YaHei UI") {
            return CreateFontW(-px(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
        };
        regular = make(14);
        hintFont = make(13);
        title = make(21, FW_BOLD);
        brandFont = make(20, FW_SEMIBOLD, L"Segoe UI");
        emphasis = make(15, FW_BOLD);
        glyph = make(17, FW_NORMAL, L"Segoe Fluent Icons");
        latin = make(15, FW_NORMAL, L"Segoe UI");
        logo = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_SNAP), IMAGE_ICON,
                                 px(40), px(40), 0);
        for (const auto& w : widgets) {
            SendMessageW(w.hwnd, WM_SETFONT, WPARAM(w.kind == Number ? latin : regular), FALSE);
            if (w.kind == Choice) {
                SendMessageW(w.hwnd, CB_SETITEMHEIGHT, WPARAM(-1), px(28));
                SendMessageW(w.hwnd, CB_SETITEMHEIGHT, 0, px(30));
            }
        }
        SendMessageW(status, WM_SETFONT, WPARAM(hintFont), FALSE);
        const int w = px(720) + frame.right - frame.left;
        height = std::clamp(roomH * 96 / dpi, 336, 520);
        const int h = px(height) + frame.bottom - frame.top;
        SetWindowPos(window, nullptr, suggested ? pt.x : (area.left + area.right - w) / 2,
                     suggested ? pt.y : (area.top + area.bottom - h) / 2, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        layout();
    }

    static void place(HWND h, RECT r) {
        SetWindowPos(h, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    void layout() {
        if (!regular) return;
        int step = std::min(46, (height - 74) / Pages);
        for (int i = 0; i < Pages; ++i)
            place(GetDlgItem(window, IDC_PAGE + i), box(12, 68 + step * i, 142, step - 4));
        place(GetDlgItem(window, IDC_HELP_GUIDE), box(right - guideWidth, 15, guideWidth, 34));
        place(status, box(left, height - 48, 306, 42));
        place(GetDlgItem(window, IDOK), box(right - 182, height - 49, 86, 34));
        place(GetDlgItem(window, IDCANCEL), box(right - 86, height - 49, 86, 34));
        extent = 2;
        for (auto& r : rows) {
            if (r.page == page && (!r.when || r.when())) {
                r.y = extent;
                extent += r.height() + 6;
            } else {
                r.y = -1;
                for (auto* w : r.items) if (GetWindowLongW(w->hwnd, GWL_STYLE) & WS_VISIBLE) ShowWindow(w->hwnd, SW_HIDE);
            }
        }
        position = std::clamp(position, 0, std::max(0, extent - view()));
        for (auto& r : rows) {
            if (r.y < 0) continue;
            int x = right - 16 - r.width + 8;
            const int mid = top + r.y - position + r.height() / 2;
            for (auto* w : r.items) {
                auto h = w->hwnd;
                const bool input = w->kind == Number || w->kind == Text;
                auto bounds = input ? box(x + 9, mid - 10, w->width - 18, 21) :
                                      box(x, mid - 16, w->width, w->kind == Choice ? 280 : 32);
                place(h, bounds);
                RECT actual{};
                GetWindowRect(h, &actual);
                const int first = std::max(0, px(top) - int(bounds.top));
                const int last = std::min(int(actual.bottom - actual.top), px(top + view()) - int(bounds.top));
                // Keep offscreen controls in tab order. Their focus handler scrolls the row into view.
                HRGN clip = first || last < actual.bottom - actual.top ?
                    CreateRectRgn(0, first, bounds.right - bounds.left, std::max(first, last)) : nullptr;
                if (!SetWindowRgn(h, clip, FALSE) && clip) DeleteObject(clip);
                x += w->width + 8;
            }
        }
        if (extent > view()) {
            place(bar, box(right + 6, top, 15, view()));
            SCROLLINFO info{sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS, 0, extent - 1, UINT(view()), position};
            SetScrollInfo(bar, SB_CTL, &info, FALSE);
        } else ShowWindow(bar, SW_HIDE);
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
    }

    void scroll(int n) {
        int next = std::clamp(n, 0, std::max(0, extent - view()));
        if (next != position) {
            position = next;
            layout();
        }
    }
    void reveal(HWND h) {
        for (auto& r : rows) if (r.y >= 0)
            for (auto* w : r.items) if (w->hwnd == h) {
                if (r.y < position) scroll(r.y - 2);
                if (r.y + r.height() > position + view()) scroll(r.y + r.height() - view() + 6);
                return;
            }
    }

    void paint(HDC dest) {
        const auto& c = colors;
        RECT area{};
        GetClientRect(window, &area);
        HDC dc = CreateCompatibleDC(dest);
        auto buffer = CreateCompatibleBitmap(dest, area.right, area.bottom);
        auto saved = SelectObject(dc, buffer);
        fill(dc, area, c.bg);
        fill(dc, box(0, 0, sidebar, height), c.card);
        fill(dc, box(sidebar, 0, 1, height), c.edge);
        DrawIconEx(dc, px(18), px(18), logo, px(34), px(34), 0, nullptr, DI_NORMAL);
        label(dc, box(61, 14, 98, 40), L"SnapLite", brandFont, c.text);
        label(dc, box(left, 9, right - left - guideWidth - 12, 46), titles[page], title, c.text);
        fill(dc, box(sidebar + 1, height - 64, 554, 1), c.edge);
        IntersectClipRect(dc, px(left - 1), px(top), px(right + 1), px(top + view()));
        for (const auto& r : rows) {
            const int y = top + r.y - position;
            if (r.y < 0 || y + r.height() < top || y >= top + view()) continue;
            rounded(dc, box(left, y, right - left, r.height()), px(11), c.card, c.edge);
            const int mid = y + r.height() / 2;
            int offset = 16;
            if (&r == brand) {
                DrawIconEx(dc, px(left + offset), px(mid - 20), logo, px(40), px(40), 0, nullptr, DI_NORMAL);
                offset += 54;
            }
            const int available = right - left - offset - 20 - r.width;
            label(dc, box(left + offset, mid - (r.tip.empty() ? 13 : 23), available, 26),
                  r.title, regular, c.text);
            if (!r.tip.empty()) label(dc, box(left + offset, mid + 1, available, 24), r.tip, hintFont, c.secondary);
            for (auto* w : r.items) if (w->kind == Number || w->kind == Text) {
                rounded(dc, box(right - 16 - w->width, mid - 16, w->width, 32), px(7), c.field,
                        GetFocus() == w->hwnd ? c.primary : c.stroke);
            }
        }
        BitBlt(dest, 0, 0, area.right, area.bottom, dc, 0, 0, SRCCOPY);
        SelectObject(dc, saved);
        DeleteObject(buffer);
        DeleteDC(dc);
    }

    void paintControl(HWND h, HDC dc, Kind kind) {
        RECT r{};
        GetClientRect(h, &r);
        const auto& c = colors;
        if (kind == Scrollbar) {
            fill(dc, r, c.bg);
            SCROLLBARINFO info{sizeof(info)};
            if (!GetScrollBarInfo(h, OBJID_CLIENT, &info) || info.xyThumbBottom <= info.xyThumbTop) {
                const int length = r.bottom - 2 * r.right;
                info.xyThumbTop = r.right + MulDiv(length, position, extent);
                info.xyThumbBottom = info.xyThumbTop + MulDiv(length, view(), extent);
            }
            if (info.xyThumbBottom > info.xyThumbTop) {
                int radius = px(hot == h ? 4 : 2);
                RECT thumb{r.right / 2 - radius, info.xyThumbTop, r.right / 2 + radius, info.xyThumbBottom};
                rounded(dc, thumb, radius, c.secondary, c.secondary);
            }
            return;
        }
        int id = GetDlgCtrlID(h);
        const bool focus = GetFocus() == h && !(SendMessageW(h, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS);
        const bool pressed = (kind != Choice && kind != Key && (Button_GetState(h) & BST_PUSHED));
        const auto surface = pressed ? c.tint : hot == h ? c.hover : c.field;
        const auto edge = focus || hot == h ? c.primary : c.stroke;
        fill(dc, r, id == IDOK || id == IDCANCEL || id == IDC_HELP_GUIDE ? c.bg : c.card);
        InflateRect(&r, -1, -1);
        if (kind == Nav) {
            int n = id - IDC_PAGE;
            const auto color = page == n ? c.accent : c.text;
            const auto bg = (page == n || pressed) ? c.tint : hot == h ? c.hover : c.card;
            rounded(dc, r, px(8), bg, focus ? c.primary : bg);
            RECT iconBox{0, 0, px(46), r.bottom};
            label(dc, iconBox, symbols[n], glyph, color, DT_CENTER);
            r.left = px(46);
            label(dc, r, titles[n], page == n ? emphasis : regular, color);
        } else if (id == IDC_HELP_GUIDE) {
            rounded(dc, r, px(7), surface, edge);
            const bool inverted = contrast && pressed;
            label(dc, box(9, 0, 22, 34), L"\xE897", glyph,
                  contrast ? (inverted ? c.onPrimary : c.text) : c.accent, DT_CENTER);
            label(dc, box(34, 0, 62, 34), read(h), regular, inverted ? c.onPrimary : c.text, DT_CENTER);
            rounded(dc, box(99, 7, 25, 20), px(4), c.bg, c.edge);
            label(dc, box(99, 7, 25, 20), L"F1", hintFont, c.secondary, DT_CENTER);
        } else if (kind == Toggle) {
            const bool on = Button_GetCheck(h) == BST_CHECKED;
            const auto bg = !IsWindowEnabled(h) ? c.stroke : on ? c.primary : surface;
            if (focus) rounded(dc, r, px(10), c.card, c.primary);
            rounded(dc, box(3, 6, 38, 20), px(10), bg, on ? bg : c.secondary);
            auto knob = on ? c.onPrimary : c.secondary;
            rounded(dc, box(on ? 24 : 6, 9, 14, 14), px(7), knob, knob);
        } else if (kind == Choice) {
            rounded(dc, r, px(7), surface, edge);
            RECT arrow{r.right - px(36), r.top, r.right, r.bottom};
            label(dc, arrow, L"\xE70D", glyph, c.secondary, DT_CENTER);
            r.left += px(12);
            r.right -= px(32);
            label(dc, r, read(h), regular, c.text);
        } else if (kind == Key) {
            rounded(dc, r, px(7), GetFocus() == h ? c.tint : surface, edge);
            auto key = WORD(SendMessageW(h, HKM_GETHOTKEY, 0, 0));
            label(dc, r, displayKey(key), key ? latin : regular, key ? c.text : c.secondary, DT_CENTER);
        } else if (kind == Swatch) {
            const auto w = std::find_if(widgets.begin(), widgets.end(), [h](auto& v) { return v.hwnd == h; });
            const auto value = *w->color;
            const auto color = RGB(value >> 16, value >> 8, value);
            rounded(dc, r, px(7), surface, edge);
            rounded(dc, box(12, 7, 18, 18), px(5), color, color);
            r.left += px(30);
            wchar_t code[10]{};
            swprintf_s(code, L"#%06X", value);
            label(dc, r, code, latin, c.text, DT_CENTER);
        } else {
            const auto color = id == IDOK ? c.onPrimary : c.text;
            auto bg = id == IDOK ? c.primary : surface;
            if (id == IDOK && !contrast) bg = pressed ? RGB(29,64,166) : hot == h ? RGB(29,78,216) : bg;
            rounded(dc, r, px(7), bg, id == IDOK ? bg : edge);
            label(dc, r, read(h), regular, color, DT_CENTER);
            if (focus && id == IDOK) {
                InflateRect(&r, -px(3), -px(3));
                DrawFocusRect(dc, &r);
            }
        }
    }
    static LRESULT CALLBACK control(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR kind, DWORD_PTR data) {
        auto& p = *reinterpret_cast<Panel*>(data);
        const bool edit = kind == Text || kind == Number;
        // Leave function keys available for assignment in the shortcut editor.
        if (msg == WM_KEYDOWN && wp == VK_F1 && kind != Key)
            return SendMessageW(p.window, msg, wp, lp);
        if (msg == WM_SETFOCUS) p.reveal(h);
        if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) InvalidateRect(edit ? p.window : h, nullptr, FALSE);
        if (msg == WM_MOUSEWHEEL && (kind != Choice || !ComboBox_GetDroppedState(h)))
            return SendMessageW(p.window, msg, wp, lp);
        if (edit) return DefSubclassProc(h, msg, wp, lp);
        if (msg == WM_MOUSEMOVE && p.hot != h) {
            p.hot = h;
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, h};
            TrackMouseEvent(&track);
            InvalidateRect(h, nullptr, FALSE);
        }
        if (msg == WM_MOUSELEAVE) {
            if (p.hot == h) p.hot = nullptr;
            InvalidateRect(h, nullptr, FALSE);
        }
        if (msg == WM_KEYDOWN && kind == Nav && (wp == VK_UP || wp == VK_DOWN)) {
            int n = (GetDlgCtrlID(h) - IDC_PAGE + Pages + (wp == VK_UP ? -1 : 1)) % Pages;
            p.navigate(Page(n));
            return 0;
        }
        if (msg == WM_GETDLGCODE && kind == Nav) return DLGC_WANTARROWS | DLGC_BUTTON;
        if (msg == WM_PAINT || msg == WM_PRINTCLIENT) {
            PAINTSTRUCT ps{};
            auto dc = wp ? HDC(wp) : BeginPaint(h, &ps);
            p.paintControl(h, dc, Kind(kind));
            if (!wp) EndPaint(h, &ps);
            return 0;
        }
        if (msg == WM_ERASEBKGND) return TRUE;
        if (msg == BM_SETSTATE || (kind == Key && msg == HKM_SETHOTKEY)) InvalidateRect(h, nullptr, FALSE);
        auto result = DefSubclassProc(h, msg, wp, lp);
        if (msg == WM_SETFOCUS && kind == Key) HideCaret(h);
        return result;
    }

    void command(int id, int notify) {
        if (changing) return;
        if (id == IDCANCEL) { DestroyWindow(window); return; }
        if (id == IDOK) { apply(); return; }
        if (id == IDC_LICENSES) { showLicenses(window); return; }
        if (id == IDC_HELP_GUIDE && notify == BN_CLICKED) { showHelp(window); return; }
        if (id >= IDC_PAGE && id < IDC_PAGE + Pages) { navigate(Page(id - IDC_PAGE)); return; }
        if ((id >= IDC_CLEAR && id < IDC_CLEAR + int(draft.keys.size())) ||
            (id >= IDC_DEFAULT && id < IDC_DEFAULT + int(draft.keys.size()))) {
            bool reset = id >= IDC_DEFAULT;
            int i = id - (reset ? IDC_DEFAULT : IDC_CLEAR);
            SendDlgItemMessageW(window, IDC_HOTKEY + i, HKM_SETHOTKEY, reset ? Settings{}.keys[i] : 0, 0);
            message(L"点击“应用”保存快捷键。");
            return;
        }
        for (auto& w : widgets) if (id == GetDlgCtrlID(w.hwnd)) {
            int event = w.kind == Choice ? CBN_SELCHANGE :
                        (w.kind == Number || w.kind == Text || w.kind == Key) ? EN_CHANGE : BN_CLICKED;
            if (notify != event) return;
            message();
            if (w.change) w.change();
            if (!window) return; // A modal picker can dispatch a tray exit.
            if (w.kind == Number && page == Scrolling) updateDetection();
            if (id == IDC_THEME) theme();
            if (w.kind != Key && w.kind != Number && (w.kind != Text || id == IDC_PATTERN)) refresh();
            return;
        }
    }
    INT_PTR handle(UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
        case WM_INITDIALOG: {
            Gdiplus::GdiplusStartupInput input;
            Gdiplus::GdiplusStartup(&token, &input, nullptr);
            SendMessageW(window, WM_SETICON, ICON_SMALL, LPARAM(icon));
            SetDialogDpiChangeBehavior(window, DDC_DISABLE_ALL, DDC_DISABLE_ALL);
            create();
            resize(GetDpiForWindow(window));
            SetFocus(GetDlgItem(window, IDC_PAGE + page));
            return FALSE;
        }
        case WM_CLOSE: DestroyWindow(window); return TRUE;
        case WM_THEMECHANGED:
        case WM_SETTINGCHANGE: theme(); layout(); return FALSE;
        case WM_DPICHANGED: resize(HIWORD(wp), reinterpret_cast<RECT*>(lp)); return TRUE;
        case WM_HELP: showHelp(window); return TRUE;
        case WM_KEYDOWN:
            if (wp != VK_F1) return FALSE;
            if (!(lp & (1L << 30))) showHelp(window);
            return TRUE;
        case WM_COMMAND: command(LOWORD(wp), HIWORD(wp)); return TRUE;
        case WM_MOUSEWHEEL:
            wheel += GET_WHEEL_DELTA_WPARAM(wp);
            scroll(position - wheel / WHEEL_DELTA * 54);
            wheel %= WHEEL_DELTA;
            return TRUE;
        case WM_VSCROLL:
            switch (LOWORD(wp)) {
            case SB_LINEUP: scroll(position - 24); break;
            case SB_LINEDOWN: scroll(position + 24); break;
            case SB_PAGEUP: scroll(position - view()); break;
            case SB_PAGEDOWN: scroll(position + view()); break;
            case SB_THUMBTRACK:
            case SB_THUMBPOSITION: scroll(HIWORD(wp)); break;
            }
            return TRUE;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            paint(BeginPaint(window, &ps));
            EndPaint(window, &ps);
            return TRUE;
        }
        case WM_PRINTCLIENT: paint(HDC(wp)); return TRUE;
        case WM_ERASEBKGND: return TRUE;
        case WM_CTLCOLORSTATIC:
            SetTextColor(HDC(wp), error ? colors.error : colors.secondary);
            SetBkColor(HDC(wp), colors.bg);
            SetDCBrushColor(HDC(wp), colors.bg);
            return INT_PTR(GetStockObject(DC_BRUSH));
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX:
            SetTextColor(HDC(wp), colors.text);
            SetBkColor(HDC(wp), colors.field);
            return INT_PTR(field);
        case WM_DRAWITEM: {
            const auto& d = *reinterpret_cast<DRAWITEMSTRUCT*>(lp);
            if (d.CtlType != ODT_COMBOBOX || d.itemID == UINT(-1)) break;
            const bool selected = d.itemState & ODS_SELECTED;
            auto rect = d.rcItem;
            fill(d.hDC, rect, selected ? colors.tint : colors.field);
            wchar_t text[100]{};
            ComboBox_GetLBText(d.hwndItem, d.itemID, text);
            rect.left += px(10);
            label(d.hDC, rect, text, regular, selected ? colors.accent : colors.text);
            return TRUE;
        }
        }
        return FALSE;
    }
    static INT_PTR CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        using Handle = std::shared_ptr<Panel>;
        auto slot = reinterpret_cast<Handle*>(GetWindowLongPtrW(hwnd, DWLP_USER));
        if (msg == WM_INITDIALOG) {
            slot = new Handle(*reinterpret_cast<Handle*>(lp));
            SetWindowLongPtrW(hwnd, DWLP_USER, LONG_PTR(slot));
            (*slot)->window = hwnd;
        }
        if (!slot) return FALSE;
        // Retain the draft through nested dialog loops (color and folder pickers).
        auto self = *slot;
        if (msg == WM_NCDESTROY) {
            SetWindowLongPtrW(hwnd, DWLP_USER, 0);
            self->window = nullptr;
            delete slot;
            return FALSE;
        }
        return self->handle(msg, wp, lp);
    }
};
} // namespace

void openPreferences(HWND& dialog, HWND owner, HICON icon, const Settings& current,
                     const std::wstring& conflict, Commit commit) {
    if (!dialog) {
        std::shared_ptr<Panel> panel(new Panel{dialog, icon, current, std::move(commit), conflict});
        if (!CreateDialogParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_SETTINGS),
                                owner, Panel::proc, LPARAM(&panel))) {
            MessageBoxW(owner, L"无法打开设置。", L"SnapLite", MB_ICONERROR);
            return;
        }
    }
    ShowWindow(dialog, SW_SHOWNORMAL);
    SetForegroundWindow(GetLastActivePopup(dialog));
}
} // namespace snap
