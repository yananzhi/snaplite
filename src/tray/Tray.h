#pragma once
#include <windows.h>

namespace snap {
// -1 starts in the tray, -2 opens settings. Other values are capture modes.
int runTray(HINSTANCE instance, HANDLE activate, int initial, bool (*capture)(int),
            const wchar_t* registryPath = L"Software\\LightSnap");
void showLicenses(HWND parent);
}
