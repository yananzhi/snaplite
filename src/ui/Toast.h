#pragma once
#include <windows.h>
#include <optional>
#include <string>

namespace snap {
struct Image;
// The preview is copied before returning. The caller can immediately release
// its screenshot, windows and singleton claim.
void notifySaved(const std::wstring& path, const Image* image, bool copied, int theme, RECT monitorWork) noexcept;
std::optional<int> runToastCommand(int argc, wchar_t* const* argv);
}
