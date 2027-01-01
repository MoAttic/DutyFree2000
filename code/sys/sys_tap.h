// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
/**
 * The touches of a host that has no SDL events, on their way to the support screen. The activity
 * hands them in on its thread and the renderer takes them on its own. The box is shut unless the
 * support screen is up, and a shut box keeps nothing, so no other screen ever sees a touch.
 */
#include "sys/sys_public.h"
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>

namespace dfs::sys {
/** The touches waiting for the support screen. x and y of an event are pixels of the window. */
class TapBox {
  public:
    /** The most touches that wait. A later one is dropped. */
    static constexpr size_t kMost = 32;
    /** Opens the box while the support screen is up and empties it when it shuts. */
    void open(bool up) {
        const std::lock_guard lock(mutex_);
        open_ = up;
        if (!up) {
            events_.clear();
        }
    }
    bool is_open() const {
        const std::lock_guard lock(mutex_);
        return open_;
    }
    /** Keeps a touch and answers whether the open box had room for it. */
    bool post(const Event &event) {
        const std::lock_guard lock(mutex_);
        if (!open_ || events_.size() >= kMost) {
            return false;
        }
        events_.push_back(event);
        return true;
    }
    /** Takes the oldest touch, and false when none waits. */
    bool take(Event &event) {
        const std::lock_guard lock(mutex_);
        if (events_.empty()) {
            return false;
        }
        event = events_.front();
        events_.pop_front();
        return true;
    }

  private:
    mutable std::mutex mutex_;
    std::deque<Event> events_;
    bool open_ = false;
};

/** Opens a link on a host whose browser is reached through its activity, and answers whether the
 *  phone took it. The activity sets it before it starts the game. */
inline std::function<bool(const char *)> &activity_opener() {
    static std::function<bool(const char *)> opener;
    return opener;
}

/** The one box of the program. */
inline TapBox &tap_box() {
    static TapBox box;
    return box;
}
} // namespace dfs::sys
