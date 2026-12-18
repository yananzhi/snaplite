#pragma once

#include "core/RectPx.h"
#include "core/Settings.h"
#include <windows.h>
#include <objidl.h>
#include <functional>
#include <string>

namespace snap {
bool copyImage(HWND owner, const Image& image);
bool saveImage(HWND owner, const Image& image);
std::vector<unsigned char> encodePng(const Image& image);

namespace output {
struct Clipboard {
    virtual ~Clipboard() = default;
    virtual bool open() noexcept = 0;
    virtual bool clear() noexcept = 0;
    // Success transfers the movable block to the receiver.
    virtual bool publish(UINT format, HGLOBAL data) noexcept = 0;
    virtual void close() noexcept = 0;
    virtual void wait(DWORD ms) noexcept = 0;
};
enum class CopyResult { Copied, Busy, Failed };
CopyResult publishImage(Clipboard& destination, const Image& image);

// Commit only after the writer, the stream, and the same-directory rename
// have all succeeded. The writer reports failure by throwing.
void writeAtomically(const std::wstring& path, const std::function<void(IStream*)>& write, bool replace=true);
void savePng(const std::wstring& path, const Image& image);
std::wstring autoSave(const Settings&, const Image&, bool longImage=false);
std::wstring saveRecording(const Settings&, const unsigned char*,size_t);
std::wstring folderFor(const Settings&,Mode mode=Capture);
bool saveAs(HWND,const Image&,const Settings&,std::wstring& result);
}
} // namespace snap
