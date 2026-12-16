// SPDX-License-Identifier: GPL-3.0-or-later
#include "boot/standalone.h"
#include "sys/sys_public.h"
#include <shimmy/crash.h>
#include <exception>
#include <android/input.h>
#include <android/looper.h>
#include <android/native_activity.h>
#include <android/native_window.h>
#include <android/keycodes.h>
#include <cmath>
#include <mutex>
#include <thread>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <stdexcept>

namespace fs = std::filesystem;

namespace {

#ifndef DF_APP_VERSION
#define DF_APP_VERSION "0.1.0-unstable"
#endif

// Install Shimmy's shared POSIX crash handler pointing at ShimmyCrash.crashDir(context).
void watch_crashes(const fs::path &root) {
    static std::string crash_dir = (root / "shimmy_crashes").string();
    static std::string log_path = (root / "runtime.log").string();
    static ShimmyGameDescriptor game{};
    game.id = "dutyfree2000";
    game.title = "DutyFree2000";
    game.version = DF_APP_VERSION;
    game.executable_name = "dutyfree2000";
    game.accent_rgb = 0x2563eb;
    game.issue_url = "https://github.com/MoAttic/DutyFree2000/issues/new";
    ShimmyCrashConfig cfg{};
    cfg.desc = &game;
    cfg.crash_dir = crash_dir.c_str();
    cfg.log_path = log_path.c_str();
    cfg.present = SHIMMY_CRASH_PRESENT_NEXT_START;
    cfg.headless = true;
    char err[256]{};
    (void)shimmy_crash_install(&cfg, err, sizeof(err));
    std::set_terminate([] { std::abort(); });
}

struct AndroidApp {
    ANativeWindow *window = nullptr;
    AInputQueue *queue = nullptr;
    fs::path root;
    std::mutex mu;
    bool started = false;
    int width = 0, height = 0;
    uint16_t key_buttons = 0, axis_buttons = 0;
    dfs::sys::NativeInput input;
};

void on_window_created(ANativeActivity *act, ANativeWindow *win) {
    auto *app = static_cast<AndroidApp *>(act->instance);
    if (!app) return;
    bool launch = false;
    {
        std::lock_guard lock(app->mu);
        app->window = win;
        app->key_buttons = 0;
        app->axis_buttons = 0;
        app->input = {};
        app->width = win ? ANativeWindow_getWidth(win) : 0;
        app->height = win ? ANativeWindow_getHeight(win) : 0;
        if (!app->started) {
            app->started = true;
            launch = true;
        }
    }
    dfs::sys::android_surface(win);
    if (!launch) return;
    std::thread([app] {
        if (android_boot(app->root / "edition"))
            throw std::runtime_error("DutyFree2000 boot failed");
        std::lock_guard lock(app->mu);
        app->started = false;
    }).detach();
}

void on_window_resized(ANativeActivity *act, ANativeWindow *win) {
    auto *app = static_cast<AndroidApp *>(act->instance);
    if (!app || !win) return;
    std::lock_guard lock(app->mu);
    if (app->window != win) return;
    app->width = ANativeWindow_getWidth(win);
    app->height = ANativeWindow_getHeight(win);
}

void on_window_destroyed(ANativeActivity *act, ANativeWindow *window) {
    auto *app = static_cast<AndroidApp *>(act->instance);
    if (!app) return;
    bool clear = false;
    {
        std::lock_guard lock(app->mu);
        if (app->window == window) {
            app->window = nullptr;
            clear = true;
        }
    }
    if (clear) dfs::sys::android_surface(nullptr);
}

bool handle_input(AndroidApp *app, AInputEvent *event) {
    std::lock_guard lock(app->mu);
    if (!app->window) return false;
    if (AInputEvent_getType(event) == AINPUT_EVENT_TYPE_KEY) {
        const int code = AKeyEvent_getKeyCode(event);
        int bit = -1;
        if (code == AKEYCODE_BACK) bit = 13;
        else if (code == AKEYCODE_DPAD_CENTER || code == AKEYCODE_ENTER) bit = 14;
        else {
            constexpr int keys[]{AKEYCODE_BUTTON_SELECT, AKEYCODE_BUTTON_THUMBL, AKEYCODE_BUTTON_THUMBR,
                AKEYCODE_BUTTON_START, AKEYCODE_DPAD_UP, AKEYCODE_DPAD_RIGHT, AKEYCODE_DPAD_DOWN, AKEYCODE_DPAD_LEFT,
                AKEYCODE_BUTTON_L2, AKEYCODE_BUTTON_R2, AKEYCODE_BUTTON_L1, AKEYCODE_BUTTON_R1,
                AKEYCODE_BUTTON_Y, AKEYCODE_BUTTON_B, AKEYCODE_BUTTON_A, AKEYCODE_BUTTON_X};
            for (int i = 0; i < 16; ++i) if (code == keys[i]) { bit = i; break; }
        }
        if (bit >= 0) {
            if (AKeyEvent_getAction(event) == AKEY_EVENT_ACTION_DOWN) app->key_buttons |= 1u << bit;
            else app->key_buttons &= ~(1u << bit);
            app->input.buttons = app->key_buttons | app->axis_buttons;
            dfs::sys::android_input(app->input);
            return true;
        }
    }
    if (AInputEvent_getType(event) != AINPUT_EVENT_TYPE_MOTION ||
        AMotionEvent_getPointerCount(event) == 0)
        return false;
    if (AInputEvent_getSource(event) & AINPUT_SOURCE_CLASS_JOYSTICK) {
        constexpr int axes[]{AMOTION_EVENT_AXIS_Z, AMOTION_EVENT_AXIS_RZ, AMOTION_EVENT_AXIS_X, AMOTION_EVENT_AXIS_Y};
        for (int i = 0; i < 4; ++i) {
            float value = AMotionEvent_getAxisValue(event, axes[i], 0);
            app->input.axes[i] = std::abs(value) < 0.15f ? 128 : std::clamp(int(128 + value * 127), 0, 255);
        }
        uint16_t axis_mask = 0;
        const float hat_x = AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_HAT_X, 0);
        const float hat_y = AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_HAT_Y, 0);
        if (hat_y < -0.5f) axis_mask |= 1u << 4;
        if (hat_x > 0.5f) axis_mask |= 1u << 5;
        if (hat_y > 0.5f) axis_mask |= 1u << 6;
        if (hat_x < -0.5f) axis_mask |= 1u << 7;
        if (AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_LTRIGGER, 0) > 0.5f ||
            AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_BRAKE, 0) > 0.5f)
            axis_mask |= 1u << 8;
        if (AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_RTRIGGER, 0) > 0.5f ||
            AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_GAS, 0) > 0.5f)
            axis_mask |= 1u << 9;
        app->axis_buttons = axis_mask;
        app->input.buttons = app->key_buttons | app->axis_buttons;
        dfs::sys::android_input(app->input);
        return true;
    }
    if (!app->width || !app->height) return false;
    int action = AMotionEvent_getAction(event) & AMOTION_EVENT_ACTION_MASK;
    float x = AMotionEvent_getX(event, 0) / app->width;
    float y = AMotionEvent_getY(event, 0) / app->height;
    int bit = x > 0.5f ? (y < 0.33f ? 3 : y < 0.67f ? 14 : 13)
                       : (y < 0.33f ? 4 : y > 0.67f ? 6 : x < 0.25f ? 7 : 5);
    auto input = app->input;
    if (action != AMOTION_EVENT_ACTION_UP && action != AMOTION_EVENT_ACTION_CANCEL)
        input.buttons |= 1u << bit;
    dfs::sys::android_input(input);
    return true;
}

int on_input_events(int, int, void *data) {
    auto *app = static_cast<AndroidApp *>(data);
    if (!app) return 1;
    AInputEvent *event = nullptr;
    while (app->queue && AInputQueue_getEvent(app->queue, &event) >= 0) {
        if (AInputQueue_preDispatchEvent(app->queue, event)) continue;
        AInputQueue_finishEvent(app->queue, event, handle_input(app, event));
    }
    return 1;
}

void on_input_created(ANativeActivity *act, AInputQueue *queue) {
    auto *app = static_cast<AndroidApp *>(act->instance);
    if (!app) return;
    app->queue = queue;
    AInputQueue_attachLooper(queue, ALooper_forThread(), ALOOPER_POLL_CALLBACK, on_input_events, app);
}

void on_input_destroyed(ANativeActivity *act, AInputQueue *queue) {
    auto *app = static_cast<AndroidApp *>(act->instance);
    if (!app) return;
    AInputQueue_detachLooper(queue);
    if (app->queue == queue) app->queue = nullptr;
}

void on_suspend(ANativeActivity *) {
    dfs::sys::android_paused(true);
    dfs::sys::audio_suspend();
}

void on_resume(ANativeActivity *) {
    dfs::sys::android_paused(false);
    dfs::sys::audio_resume();
}

void on_destroy(ANativeActivity *act) {
    dfs::sys::android_paused(true);
    dfs::sys::audio_suspend();
    if (auto *app = static_cast<AndroidApp *>(act->instance)) {
        if (app->queue) {
            AInputQueue_detachLooper(app->queue);
            app->queue = nullptr;
        }
        bool clear = false;
        {
            std::lock_guard lock(app->mu);
            if (app->window) {
                app->window = nullptr;
                clear = true;
            }
        }
        if (clear) dfs::sys::android_surface(nullptr);
    }
    act->instance = nullptr;
}

} // namespace

extern "C" void ANativeActivity_onCreate(ANativeActivity *activity, void *, size_t) {
    static AndroidApp session;
    auto *app = &session;
    std::lock_guard lock(app->mu);
    if (app->root.empty()) {
        app->root = activity->internalDataPath;
        dfs::sys::android_preferences(app->root);
        watch_crashes(app->root);
    }
    activity->instance = app;
    activity->callbacks->onNativeWindowCreated = on_window_created;
    activity->callbacks->onNativeWindowResized = on_window_resized;
    activity->callbacks->onNativeWindowDestroyed = on_window_destroyed;
    activity->callbacks->onInputQueueCreated = on_input_created;
    activity->callbacks->onInputQueueDestroyed = on_input_destroyed;
    activity->callbacks->onPause = on_suspend;
    activity->callbacks->onStop = on_suspend;
    activity->callbacks->onResume = on_resume;
    activity->callbacks->onDestroy = on_destroy;
}
