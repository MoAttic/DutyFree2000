// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_display_modes.h"
#include "sys_gpu.h"
#include "sys_overlay.h"
#include "sys_presenter.h"
#include "sys_public.h"
#include "sys_report.h"
#include "sys_time.h"
#include "sys_video_host.h"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
extern "C" {
#include <shimmy/runtime.h>
}
#include <stdexcept>
#include <string>
#include <unistd.h>

namespace dfs::sys {
namespace {
/** The fullscreen mode values of the Display Mode option. */
constexpr int kModeFullscreenDesktop = 1;
constexpr int kModeFullscreenExclusive = 2;
/** The title of the window. */
constexpr const char *kWindowTitle = "DutyFree2000";

/** The first priority a program may give a function that runs before main. */
constexpr int kBeforeEverything = 101;

/**
 * Ends the program with plain words on a processor that cannot run it. The physics engine builds
 * constants with SSE4 before main, so this runs in front of every other initializer. A player who
 * started the game from a desktop has no terminal and gets a box, which SDL shows without a start.
 */
[[gnu::constructor(kBeforeEverything)]] void refuse_old_processor() {
    if (processor_ready()) {
        return;
    }
    dfs_write_text(stderr, "%s", kProcessorRefusal);
    dfs_write_text(stderr, "\n");
    if (isatty(fileno(stderr)) == 0) {
        (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, kWindowTitle, kProcessorRefusal,
                                       nullptr);
    }
    std::_Exit(1);
}

SDL_Window *g_win;
/** The thread that owns what draws. It is never freed, so a late enqueue finds it intact. */
PresenterThread *g_presenter;
/** Whether a show waits for the display, as the presenter thread last read it. */
std::atomic<bool> g_vsync{false};

/** The window state saved before a mode change, so a failed change can be undone. */
struct DisplaySnapshot {
    Uint32 fullscreen;
    SDL_DisplayMode mode;
    int x, y, width, height;
    bool vsync;
};
std::optional<DisplaySnapshot> g_prior_display;

/** An SDL mode in the terms of MoTech, whose rate is in millihertz. */
MoTechDisplayMode listed_mode(const SDL_DisplayMode &mode) {
    const auto mhz = std::lround(mode.refresh_rate * float(MOTECH_MILLIHERTZ_PER_HERTZ));
    return {static_cast<uint32_t>(mode.w), static_cast<uint32_t>(mode.h),
            static_cast<uint32_t>(std::max(mhz, 0L))};
}

/** Finds the fullscreen mode nearest to size and returns error text when none fits. */
std::string closest_mode(Size size, bool exact, SDL_DisplayMode &closest) {
    const bool found = SDL_GetClosestFullscreenDisplayMode(SDL_GetDisplayForWindow(g_win), size.w,
                                                           size.h, 0, true, &closest);
    if (!found) {
        return "Fullscreen resolution is unavailable";
    }
    const bool moved = closest.w != size.w || closest.h != size.h;
    if (exact && moved) {
        return "Fullscreen resolution is unavailable";
    }
    return {};
}

/** Reads whether a show waits for the display. Presenter thread only. */
void note_vsync() {
    g_vsync.store(video_waits(g_win), std::memory_order_release);
}

/** Says whether the window holds the mouse for look input. */
bool mouse_captured() {
    return SDL_GetWindowRelativeMouseMode(g_win);
}

/** Reads the size of the upright picture in pixels: that of the window turned back. */
Size drawable_size() {
    Size size{};
    SDL_GetWindowSizeInPixels(g_win, &size.w, &size.h);
    return turned_size(size, screen_turns());
}

/** Wakes the presenter thread after a list was queued. */
void wake_presenter() {
    g_presenter->wake();
}

/** Ends the presenter thread. The thread object stays, so a late wake finds it. */
void end_presenter() {
    set_gpu_enqueue_hook(nullptr);
    g_presenter->stop();
}

/** Ends the presenter thread with the thread that opened the window. Its thread storage goes before
 *  any static when the process exits, so a graphics driver is still whole. */
struct PresenterEnd {
    PresenterEnd() = default;
    PresenterEnd(const PresenterEnd &) = delete;
    PresenterEnd &operator=(const PresenterEnd &) = delete;
    ~PresenterEnd() {
        end_presenter();
    }
};

/** Ties the presenter thread to the window. SDL drops the properties of a window before it unloads
 *  what drew into it, so the thread has let go of that by then, also when SDL quits. */
void end_with_window() {
    const auto cleanup = [](void *, void *) { end_presenter(); };
    if (!SDL_SetPointerPropertyWithCleanup(SDL_GetWindowProperties(g_win), "dutyfree2000.presenter",
                                           g_presenter, cleanup, nullptr)) {
        throw std::runtime_error(SDL_GetError());
    }
}

/** The SDL presenter: it hands each display to the presenter thread. */
class SdlPresenter final : public Presenter {
  public:
    /** Hands over one display with its overlay. SDL input arrives through the event pump of the
     *  pad layer, so the report carries neutral sticks and no buttons. */
    NativeInput present(const GpuDisplay &display, Presentation placement,
                        const OverlayFrame *overlay) override {
        const uint64_t start = monotonic_ns();
        const Size out = drawable_size();
        const uint32_t refresh_mhz = display_refresh_mhz();
        const bool waits = g_vsync.load(std::memory_order_acquire) && refresh_mhz != 0;
        g_presenter->pace(waits ? cap_period_ns(refresh_mhz) : 0);
        g_presenter->submit(display, out, placement, overlay);
        last_present_ns_ = monotonic_ns() - start;
        NativeInput input;
        input.output = out;
        return input;
    }
    /** Waits on the presenter thread, which knows when its next swap is due. */
    uint64_t await_turn(uint64_t until_ns) override {
        return g_presenter->await_turn(until_ns);
    }
    /** Reads the drawable size of the window, zero before it opens. */
    Size output() const override {
        return window_open() ? drawable_size() : Size{0, 0};
    }
    /** Counts the displays the presenter thread swapped. */
    uint64_t presented() const override {
        return g_presenter->shown();
    }
    /** Reports what handing over the last display cost. */
    uint64_t last_present_ns() const override {
        return last_present_ns_;
    }
    /** Reports the GPU time of the last display the presenter thread showed. */
    std::optional<uint64_t> last_gpu_ns() const override {
        return g_presenter->gpu_ns();
    }

  private:
    uint64_t last_present_ns_ = 0;
};
} // namespace

/** Shows or hides the cursor. */
void cursor(bool visible) {
    visible ? SDL_ShowCursor() : SDL_HideCursor();
}

/** Captures the mouse for look input, or releases it, when the capture is not already so. */
void relative_mouse(bool enabled) {
    if (g_win && mouse_captured() != enabled) {
        SDL_SetWindowRelativeMouseMode(g_win, enabled);
    }
}

/** Starts or stops text input on the window, when it is not already so. */
void text_input(bool enabled) {
    if (g_win == nullptr || SDL_TextInputActive(g_win) == enabled) {
        return;
    }
    if (!(enabled ? SDL_StartTextInput(g_win) : SDL_StopTextInput(g_win))) {
        throw std::runtime_error(SDL_GetError());
    }
}

bool window_open() {
    return g_win != nullptr;
}

/** Creates the window with the title of the game, or gives null when SDL refuses it. */
SDL_Window *create_video_window(Size size, bool opengl) {
    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_TITLE_STRING, kWindowTitle);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, size.w);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, size.h);
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_RESIZABLE_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_OPENGL_BOOLEAN, opengl);
    SDL_Window *window = SDL_CreateWindowWithProperties(props);
    SDL_DestroyProperties(props);
    return window;
}

/** Creates the window, then the thread that owns what draws into it. */
void open_window(Size size) {
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        throw std::runtime_error(SDL_GetError());
    }
    g_win = open_video_window(size);
    g_presenter = std::make_unique<PresenterThread>([] {
                      auto device = make_video_device(g_win);
                      note_vsync();
                      return device;
                  }).release();
    static thread_local const PresenterEnd at_thread_end;
    end_with_window();
    set_gpu_enqueue_hook(wake_presenter);
    cursor(false);
}

/** Reads the window size in screen units. */
Size window_size() {
    Size size{};
    SDL_GetWindowSize(g_win, &size.w, &size.h);
    return size;
}

/** Finds the data folder, which holds the packs and user/: the Windows profile, the portable folder
 *  or XDG_DATA_HOME/dutyfree2000, the same folder that the setup writes to. */
std::filesystem::path preferences() {
#ifdef _WIN32
    // Keep the profile shared with existing installations and the Windows uninstaller.
    const char *local = std::getenv("LOCALAPPDATA");
    if (local && *local)
        return resolve_preferences_dir(executable_dir(),
                                       std::filesystem::path(local) / "DutyFree2000");
#endif
    char *pref = SDL_GetPrefPath("", "dutyfree2000");
    const auto directory = pref ? std::filesystem::path(pref) : std::filesystem::path{};
    SDL_free(pref);
    // The environment read behind the pref path keeps its string in this thread's TLS, which SDL
    // frees only at SDL_Quit, and the boot reads the preferences before SDL starts.
    SDL_CleanupTLS();
    return resolve_preferences_dir(executable_dir(), directory);
}

/** Reads the drawable size, the fullscreen mode and VSync from the live window. */
Display display() {
    const Size size = drawable_size();
    int mode = 0;
    if (SDL_GetWindowFlags(g_win) & SDL_WINDOW_FULLSCREEN) {
        mode =
            SDL_GetWindowFullscreenMode(g_win) ? kModeFullscreenExclusive : kModeFullscreenDesktop;
    }
    return {size, mode, g_vsync.load(std::memory_order_acquire)};
}

/** See the header: the current mode of the display that holds the window. */
uint32_t display_refresh_mhz() {
    if (!g_win) {
        return 0;
    }
    const SDL_DisplayMode *mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(g_win));
    if (!mode || mode->refresh_rate <= 0.0F) {
        return 0;
    }
    return static_cast<uint32_t>(
        std::lround(mode->refresh_rate * float(MOTECH_MILLIHERTZ_PER_HERTZ)));
}

/** See the header: the fullscreen modes of the display that holds the window. */
std::vector<MoTechDisplayMode> display_modes() {
    std::vector<MoTechDisplayMode> modes;
    if (!g_win) {
        return modes;
    }
    int count = 0;
    const std::unique_ptr<SDL_DisplayMode *, decltype(&SDL_free)> listed(
        SDL_GetFullscreenDisplayModes(SDL_GetDisplayForWindow(g_win), &count), SDL_free);
    for (int i = 0; listed && i < count; ++i) {
        modes.push_back(listed_mode(*listed.get()[i]));
    }
    return modes;
}

/** Turns VSync on or off on the thread that draws. */
bool set_vsync(bool enabled) {
    bool done = false;
    g_presenter->call([&] {
        done = video_set_wait(g_win, enabled);
        note_vsync();
    });
    return done;
}

/** Applies a size and fullscreen mode, windowed first so the resize takes. The window keeps its
 *  shape at every turn of the picture, which is turned inside it. */
std::string set_mode(Size size, int display_mode, bool exact) {
    if (!shimmy_video_fullscreen(g_win, false, nullptr) ||
        !shimmy_video_resize(g_win, size.w, size.h)) {
        return "Cannot change display mode";
    }
    SDL_DisplayMode closest{};
    if (display_mode == kModeFullscreenExclusive) {
        if (auto error = closest_mode(size, exact, closest); !error.empty()) {
            return error;
        }
    }
    const bool exclusive = display_mode == kModeFullscreenExclusive;
    const MoTechDisplayMode wanted = listed_mode(closest);
    if (display_mode && !shimmy_video_fullscreen(g_win, true, exclusive ? &wanted : nullptr)) {
        return "Cannot change display mode";
    }
    return {};
}

/** Remembers the window state so restore_display can undo a mode change. */
void save_display() {
    DisplaySnapshot saved{};
    saved.fullscreen = static_cast<Uint32>(display().mode);
    if (auto mode = SDL_GetWindowFullscreenMode(g_win)) {
        saved.mode = *mode;
    }
    SDL_GetWindowPosition(g_win, &saved.x, &saved.y);
    SDL_GetWindowSize(g_win, &saved.width, &saved.height);
    saved.vsync = display().vsync;
    g_prior_display = saved;
}

/** Puts the window back to the remembered state and reports what it could not restore. */
void restore_display() {
    if (!g_prior_display) {
        return;
    }
    const auto &saved = *g_prior_display;
    if (!shimmy_video_fullscreen(g_win, false, nullptr)) {
        dfs_write_text(stderr, "Cannot restore windowed mode\n");
    }
    SDL_SetWindowPosition(g_win, saved.x, saved.y);
    SDL_SetWindowSize(g_win, saved.width, saved.height);
    const bool exclusive = saved.fullscreen == kModeFullscreenExclusive;
    const MoTechDisplayMode prior = listed_mode(saved.mode);
    if (!shimmy_video_fullscreen(g_win, saved.fullscreen != 0, exclusive ? &prior : nullptr) ||
        !set_vsync(saved.vsync)) {
        dfs_write_text(stderr, "Cannot restore display settings\n");
    }
    g_prior_display.reset();
}

/** Returns the SDL presenter, or the one a test installed. Fails fast before the window opens. */
Presenter &presenter() {
    if (auto *replacement = replacement_presenter()) {
        return *replacement;
    }
    if (!window_open() || !g_presenter) {
        throw std::logic_error("The display is not open");
    }
    static SdlPresenter instance;
    return instance;
}
} // namespace dfs::sys
