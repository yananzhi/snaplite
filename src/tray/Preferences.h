#pragma once
#include "core/Settings.h"
#include <windows.h>
#include <functional>

namespace snap {
inline constexpr const wchar_t* keyNames[] = {
    L"快速截图", L"编辑截图", L"全屏截图", L"滚动截图",
    L"录制动图", L"文字识别", L"打开截图文件夹", L"停止录制"
};
std::wstring displayKey(WORD key);

// A non-empty result keeps the pending edits in the dialog for correction.
using Commit = std::function<std::wstring(const Settings&)>;
void openPreferences(HWND& dialog, HWND owner, HICON icon, const Settings& current,
                     const std::wstring& conflict, Commit commit);
}
