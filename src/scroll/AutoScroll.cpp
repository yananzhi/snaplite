#include "scroll/AutoScroll.h"

#include <climits>

namespace snap::scroll {

bool WindowTarget::locate(RECT area) {
    *this = {};
    area_ = area;
    const POINT middle{area.left + (area.right - area.left) / 2,
                       area.top + (area.bottom - area.top) / 2};
    const HWND root = GetAncestor(WindowFromPoint(middle), GA_ROOT);
    if (!root || root == GetDesktopWindow() || !GetWindowThreadProcessId(root, &process_) ||
        process_ == GetCurrentProcessId()) return false;
    target_ = root;
    return true;
}

AutoState WindowTarget::check(std::int64_t elapsed) {
    DWORD process = 0;
    if (!GetWindowThreadProcessId(target_, &process) || process != process_ ||
        !GetCursorPos(&cursor_) || cursor_.x < SHRT_MIN || cursor_.x > SHRT_MAX ||
        cursor_.y < SHRT_MIN || cursor_.y > SHRT_MAX)
        return AutoState::Stopped;

    const HWND hit = WindowFromPoint(cursor_);
    const bool ready = PtInRect(&area_, cursor_) && GetAncestor(hit, GA_ROOT) == target_ &&
                       GetForegroundWindow() == target_ &&
                       (GetAsyncKeyState(VK_LBUTTON) & 0x8000) == 0 &&
                       (GetAsyncKeyState(VK_CONTROL) & 0x8000) == 0;
    if (!receiver_ && !ready && elapsed < 8000) return AutoState::Armed;
    if (!ready || (receiver_ && hit != receiver_)) return AutoState::Stopped;
    receiver_ = hit;
    return AutoState::Moving;
}

bool WindowTarget::wheel() {
    // Address the verified HWND directly. A racing foreground change cannot
    // redirect a queued global wheel event into an unrelated application.
    return SendMessageTimeoutW(receiver_, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA),
                               MAKELPARAM(cursor_.x, cursor_.y), SMTO_ABORTIFHUNG | SMTO_BLOCK,
                               80, nullptr) != 0;
}

} // namespace snap::scroll
