#pragma once
#include "platform/Desktop.h"
#include "ui/ToolStrip.h"
#include "core/Settings.h"
#include <optional>
#include <string>

namespace snap {
struct Session {
    Desktop screens;
    HANDLE activate{};
    HANDLE stopRecording{};
    Settings settings;
    bool forceEdit=true, preferEditor=false, testSession=false, triggerCtrl=false;
    void configure(Settings snapshot);
    void complete(int command);
    void success(const std::wstring& path,const Image* content,bool copied);
    bool saveAnimation(const unsigned char* bytes,size_t size);
    struct LastSave {
        std::wstring path;
        Rect crop;
        std::vector<std::shared_ptr<const Mark>> marks;
        bool longImage=false;
    } pending;
    HWND owner{};
    ToolStrip bar;
    Rect crop{},before{},world{};
    Point start{},cursor{};
    enum class Drag { None,Choose,Move,Resize,Draw,Edit,Pan } drag{};
    int edges=0, selected=-1, quick=0;
    bool modal=false, tracking=false;
    bool layoutChanged=false, ending=false;
    Tool tool=Tool::Move;
    Style style;
    Document doc;
    std::optional<Mark> draft;
    struct TextEntry {
        HWND field{};
        HFONT font{};
        Point anchor{};
        Style style{};
        int slot=-1;
        bool composing=false;
    } typing;
    bool textStyle() const;
    void startText(Screen& screen, Point p, int slot);
    void sizeTextBox(bool restyle);
    void endText(bool commit);
    static LRESULT CALLBACK editProc(HWND,UINT,WPARAM,LPARAM,UINT_PTR,DWORD_PTR);
    struct LongView {
        Image image;
        Document original;
        Screen* screen{};
        Point offset{},saved{};
        float zoom=1.f;
        std::unique_ptr<Surface> backBuffer;
        Rect bufferArea{};
    };
    std::optional<LongView> scroll;
    ~Session();
    void open(bool visible=true);
    void show(bool visible);
    void closeSession();
    void recoverImage();
    void refresh();
    void paint(Screen& s,HDC dc,Rect dirty);
    void compose(Screen& s,HDC dc,Rect dirty);
    void updateBar();
    Screen& primary();
    Rect viewport() const;
    Rect region() const;
    Point logical(Point p) const;
    void zoom(int delta,Point p);
    int handle(Point p,int size) const;
    void begin(Screen& s,Point p);
    void move(Point p,bool shift);
    void finish(Point p,bool shift);
    void cancel();
    void escape();
    void key(int k);
    void command(int id);
    void live(int id);
    void styleMenu(int id);
    void activateWindow();
    bool confirm();
    Image image(bool marks);
    LRESULT message(HWND window,UINT msg,WPARAM wp,LPARAM lp);
    static LRESULT CALLBACK dispatch(HWND,UINT,WPARAM,LPARAM);
};
}
