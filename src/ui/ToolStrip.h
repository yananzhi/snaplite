#pragma once

#include "core/Document.h"
#include <windows.h>
#include <array>

namespace snap {

enum Command {
    CmdMove = 100, CmdBox, CmdOval, CmdArrow, CmdPen, CmdSelect, CmdText, CmdMosaic,
    CmdUndo, CmdRedo, CmdOcr, CmdScroll, CmdRecord, CmdSave,
    CmdCancel, CmdCopy, CmdDone, CmdColor, CmdWeight, CmdSaveAs
};

class ToolStrip {
public:
    ToolStrip() = default;
    ~ToolStrip();
    ToolStrip(const ToolStrip&) = delete;
    ToolStrip& operator=(const ToolStrip&) = delete;
    void show(HWND owner, Rect selection, Rect work, int dpi, Tool tool, Style style,
              bool undo, bool redo, bool longImage, bool textStyle=false, bool dark=false);
    void hide();
    bool key(UINT vk, bool shift);

private:
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK buttonProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    void create(HWND owner);
    void draw(const DRAWITEMSTRUCT& item) const;
    void invoke(int id);
    int px(int value) const { return MulDiv(value, dpi_, 96); }
    HWND window_{}, owner_{}, tips_{};
    HFONT font_{};
    std::array<HWND, 18> buttons_{};
    int dpi_ = 0;
    Rect bounds_{};
    int layoutWidth_{};
    int active_ = CmdMove, focused_ = 0, hover_ = 0;
    Style style_;
    bool compact_ = false;
    bool contrast_ = false;
    bool textStyle_ = false;
    bool dark_ = false;
};

} // namespace snap
