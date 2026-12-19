#pragma once
#include <windows.h>
#include <vector>
#include <functional>
#include <optional>

namespace snap {
// Dispatch OCR subprocesses before claiming the desktop's screenshot instance.
std::optional<int> runOcrCommand(int argc, wchar_t* const* argv);

// True when .NET Framework 4.8 is registered and its CLR shim can be loaded.
bool ocrRuntimeAvailable();

// The caller keeps the edit document and supplies only the original crop.
bool showOcr(HWND owner, HANDLE activate, const std::function<std::vector<unsigned char>()>& original);
}
