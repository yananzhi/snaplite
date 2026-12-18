#include "Help.h"
#include <shellapi.h>

namespace snap {
constexpr wchar_t helpUrl[] = L"https://github.com/yananzhi/snaplite/blob/main/README.md";

void showHelp(HWND owner) {
    if (INT_PTR(ShellExecuteW(owner, L"open", helpUrl, nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
        MessageBoxW(owner, helpUrl, L"SnapLite · 请在浏览器中打开使用帮助", MB_ICONWARNING);
}
}
