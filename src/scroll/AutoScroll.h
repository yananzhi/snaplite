#pragma once

#include "scroll/Session.h"
#include <windows.h>

namespace snap::scroll {

enum class AutoState { Off, Armed, Moving, End, Stopped };

// Advance at most once per confirmed stable view. Keep this policy independent
// of window and input APIs so replay tests can exercise the stop conditions.
class StepPolicy {
public:
    enum class Action { Wait, Step, End, Stop };

    Action next(Status status, std::int64_t ms) {
        if (status == Status::Invalid || status == Status::Uncertain ||
            status == Status::Backward || status == Status::Limit)
            return Action::Stop;
        if (status == Status::Waiting)
            return sent_ && ms - last_ > 2000 ? Action::Stop : Action::Wait;
        if (status == Status::Appended) changed_ = true;
        if (sent_) {
            if (ms - last_ < (changed_ ? 400 : 800)) return Action::Wait;
            misses_ = changed_ ? 0 : misses_ + 1;
            if (misses_ >= 3) return Action::End;
        }
        last_ = ms;
        sent_ = true;
        changed_ = false;
        return Action::Step;
    }

private:
    std::int64_t last_ = 0;
    int misses_ = 0;
    bool sent_ = false;
    bool changed_ = false;
};

// Resolve and validate the target separately from the session state machine.
// The only part which sends a real wheel message lives in WindowTarget.
class WindowTarget {
public:
    bool locate(RECT area);
    AutoState check(std::int64_t elapsed);
    bool wheel();

private:
    RECT area_{};
    HWND target_ = nullptr;
    HWND receiver_ = nullptr;
    POINT cursor_{};
    DWORD process_ = 0;
};

template<class Target>
class Automatic {
public:
    explicit Automatic(Target target = {}) : target_(target) {}
    bool start(RECT area, std::int64_t ms) {
        policy_ = {};
        armed_ = ms;
        active_ = target_.locate(area);
        return active_;
    }
    bool active() const { return active_; }
    void stop() { active_ = false; }
    AutoState tick(Status sample, std::int64_t ms) {
        if (!active_) return AutoState::Off;
        auto state = target_.check(ms - armed_);
        if (state == AutoState::Armed) return state;
        if (state == AutoState::Moving) {
            switch (policy_.next(sample, ms)) {
            case StepPolicy::Action::Wait: return AutoState::Moving;
            case StepPolicy::Action::Step:
                if (target_.wheel()) return AutoState::Moving;
                break;
            case StepPolicy::Action::End: stop(); return AutoState::End;
            case StepPolicy::Action::Stop: break;
            }
        }
        stop();
        return AutoState::Stopped;
    }
private:
    Target target_;
    StepPolicy policy_;
    std::int64_t armed_ = 0;
    bool active_ = false;
};

using AutoScroll = Automatic<WindowTarget>;

} // namespace snap::scroll
