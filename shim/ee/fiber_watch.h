// SPDX-License-Identifier: GPL-3.0-or-later
// Tells ThreadSanitizer about the host stacks the guest threads run on. It follows one call stack
// for each thread of the system and cannot see a swapcontext, so a run would mix the stacks up and
// report nonsense. In every other build this is an empty type.
#pragma once
#if defined(__SANITIZE_THREAD__)
#define DF_WATCH_FIBERS 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define DF_WATCH_FIBERS 1
#endif
#endif

#ifdef DF_WATCH_FIBERS
#include <sanitizer/tsan_interface.h>
#include <utility>

/** What ThreadSanitizer knows of one host stack. */
class FiberWatch {
  public:
    FiberWatch() = default;
    FiberWatch(const FiberWatch &) = delete;
    FiberWatch &operator=(const FiberWatch &) = delete;
    ~FiberWatch() {
        drop();
    }
    /** Starts over for a fresh stack. It must not be the running one. */
    void make() {
        drop();
        made_ = __tsan_create_fiber(0);
        fiber_ = made_;
    }
    /** Takes the stack of the calling thread. */
    void adopt() {
        drop();
        fiber_ = __tsan_get_current_fiber();
    }
    /** Names this stack as the one that runs next. Call it right before the switch. */
    void enter() {
        __tsan_switch_to_fiber(fiber_, 0);
    }
    /** Forgets the stack. It must not be the running one. */
    void drop() {
        if (void *const made = std::exchange(made_, nullptr)) {
            __tsan_destroy_fiber(made);
        }
        fiber_ = nullptr;
    }

  private:
    void *fiber_ = nullptr; /**< The stack to name. */
    void *made_ = nullptr;  /**< The same one when it was made here. */
};
#else
/** Watches nothing outside a ThreadSanitizer build. */
class FiberWatch {
  public:
    /** Starts over for a fresh stack. */
    void make() {}
    /** Takes the stack of the calling thread. */
    void adopt() {}
    /** Names this stack as the one that runs next. */
    void enter() {}
    /** Forgets the stack. */
    void drop() {}
};
#endif
