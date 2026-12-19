#pragma once

#include "Capture.h"
#include "LiveApi.h"
#include <wtsapi32.h>
#include <shellscalingapi.h>
#include <string>
#include <algorithm>

namespace snap::live {

enum Command {
    None, Interrupted, Cancel = IDCANCEL, Pause = 11, Stop, Auto, Undo, Retry, Save, Again, EditImage,
    TitleLine, StatusLine, InfoLine, Dismiss
};

struct Place {
    RECT capture;
    int width;
    int height;
    bool floating;
    HMONITOR chosen{};
    int x{}, y{};
    UINT dpi = 96;
    int px(int dip) const { return MulDiv(dip, dpi, 96); }
    bool locate(HMONITOR monitor);
};

class Panel {
    Place place_;
    Surface canvas_;
    bool dark_;
    HWND window_{};
    HFONT font_{}, title_{}, symbols_{};
    HWND hot_{};
    Command command_ = None;
    bool session_ = false;
    static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l);
    void draw(const DRAWITEMSTRUCT& item);
public:
    Panel(Place placement, bool dark);
    ~Panel();
    Panel(const Panel&) = delete;
    Panel& operator=(const Panel&) = delete;
    HWND hwnd() const { return window_; }
    int px(int dip) const { return place_.px(dip); }
    HWND item(int id) const { return GetDlgItem(window_, id); }
    void add(int id, const wchar_t* text, int x, int y, int w, int h = 32);
    void text(int id, const std::wstring& value) {
        wchar_t previous[256]{};
        GetWindowTextW(item(id), previous, 256);
        if (value != previous) SetWindowTextW(item(id), value.c_str());
    }
    void show();
    void preview(int x, int y, int w, int h, const void* pixels, int width, int height);
    Command poll(HANDLE activate, DWORD wait, HANDLE stop = nullptr);
};

} // namespace snap::live
