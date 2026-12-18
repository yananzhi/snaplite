#pragma once
#include <windows.h>
#include <commdlg.h>

// Only the private-desktop test target sees these declarations. Unqualified
// calls elsewhere continue to resolve to Win32.
namespace snap::live {
BOOL pickTestPath(OPENFILENAMEW*);
BOOL rejectExclusion(HWND, DWORD);
inline constexpr auto GetSaveFileNameW = &pickTestPath;
inline constexpr auto SetWindowDisplayAffinity = &rejectExclusion;
}
namespace snap::output {
BOOL writeTestData(HANDLE, LPCVOID, DWORD, LPDWORD, LPOVERLAPPED);
inline constexpr auto WriteFile = &writeTestData;
}
