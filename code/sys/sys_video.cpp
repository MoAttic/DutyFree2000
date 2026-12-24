// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_display_modes.h"
#include "sys_gpu.h"
#include "sys_overlay.h"
#include "sys_presenter.h"
#include "sys_public.h"
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <shimmy/runtime.h>
#include <stdexcept>
#include <string>
#include <unistd.h>

namespace dfs::sys {
namespace {
/** The fullscreen mode values of the Display Mode option. */
constexpr int kModeFullscreenDesktop = 1;
constexpr int kModeFullscreenExclusive = 2;
/** The context versions of the two profiles the device runs on. */
constexpr int kEsMajor = 3, kEsMinor = 0, kCoreMajor = 3, kCoreMinor = 3;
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
    (void)std::fputs(kProcessorRefusal, stderr);
    (void)std::fputc('\n', stderr);
    if (isatty(fileno(stderr)) == 0) {
        (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, kWindowTitle, kProcessorRefusal,
                                       nullptr);
    }
    std::_Exit(1);
}

SDL_Window *g_win;
SDL_GLContext g_context;
const MoTechGpuApi *g_device;

/** The window state saved before a mode change, so a failed change can be undone. */
struct DisplaySnapshot {
    Uint32 fullscreen;
    SDL_DisplayMode mode;
    int x, y, width, height;
    bool vsync;
};
std::optional<DisplaySnapshot> g_prior_display;

/** Finds the fullscreen mode nearest to size and returns error text when none fits. */
std::string closest_mode(Size size, bool exact, SDL_DisplayMode &closest) {
    const bool found = SDL_GetClosestFullscreenDisplayMode(SDL_GetDisplayForWindow(g_win), size.w,
                                                           size.h, 0, true, &closest);
    if (!found || (exact && (closest.w != size.w || closest.h != size.h))) {
        return "Fullscreen resolution is unavailable";
    }
    return {};
}

/** Creates a window that can hold a context of the profile. */
SDL_Window *create_window(Size size, MoTechGlProfile profile) {
    const bool es = profile == MOTECH_GL_ES_30;
    SDL_GL_ResetAttributes();
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,
                        es ? SDL_GL_CONTEXT_PROFILE_ES : SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, es ? kEsMajor : kCoreMajor);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, es ? kEsMinor : kCoreMinor);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);
    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_TITLE_STRING, kWindowTitle);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, size.w);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, size.h);
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_RESIZABLE_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_OPENGL_BOOLEAN, true);
    SDL_Window *window = SDL_CreateWindowWithProperties(props);
    SDL_DestroyProperties(props);
    return window;
}

/** Opens a window and a context of the profile, leaving both open on success. */
bool open_profile(Size size, MoTechGlProfile profile, std::string &error) {
    g_win = create_window(size, profile);
    if (g_win) {
        g_context = SDL_GL_CreateContext(g_win);
    }
    if (g_win && g_context) {
        return true;
    }
    error += std::string(error.empty() ? "" : "; ") + SDL_GetError();
    if (g_win) {
        SDL_DestroyWindow(g_win);
    }
    g_win = nullptr;
    g_context = nullptr;
    return false;
}

/** Says whether the window holds the mouse for look input. */
bool mouse_captured() {
    return SDL_GetWindowRelativeMouseMode(g_win);
}

/** Reads the drawable size of the window in pixels. */
Size drawable_size() {
    Size size{};
    SDL_GetWindowSizeInPixels(g_win, &size.w, &size.h);
    return size;
}

/** What the device needs from the window: the GL functions, the drawable size and the swap. */
MoTechGlHost window_host(MoTechGlProfile profile) {
    MoTechGlHost host{};
    host.table = MOTECH_TABLE_HEADER(MoTechGlHost);
    host.profile = profile;
    host.load = [](void *, const char *name) { return SDL_GL_GetProcAddress(name); };
    host.output_size = [](void *, int32_t *width, int32_t *height) {
        const Size size = drawable_size();
        *width = size.w;
        *height = size.h;
    };
    host.swap = [](void *) { SDL_GL_SwapWindow(g_win); };
    return host;
}

/** Runs the queued lists when the guest thread waits on the raster thread, so a readback served
 *  on this thread cannot deadlock the queue. */
void service_from_wait() {
    if (g_device) {
        (void)gpu_service(*g_device);
    }
}

/** The SDL presenter: it replays the queued lists, shows the display and swaps. */
class SdlPresenter final : public Presenter {
  public:
    /** Replays the lists and draws one display with its overlay. SDL input arrives through the
     *  event pump of the pad layer, so the report carries neutral sticks and no buttons. */
    NativeInput present(const GpuDisplay &display, Presentation placement,
                        const OverlayFrame *overlay) override {
        const uint64_t start = monotonic_ns();
        (void)gpu_service(*g_device);
        const Size out = drawable_size();
        gpu_show(*g_device, display, out, placement, overlay);
        last_present_ns_ = monotonic_ns() - start;
        NativeInput input;
        input.output = out;
        return input;
    }
    /** Reads the drawable size of the window, zero before it opens. */
    Size output() const override {
        return window_open() ? drawable_size() : Size{0, 0};
    }
    /** Reports what the last present cost. */
    uint64_t last_present_ns() const override {
        return last_present_ns_;
    }
    /** Reports the GPU time of the last finished present. */
    std::optional<uint64_t> last_gpu_ns() const override {
        return g_device ? gpu_time(*g_device) : std::nullopt;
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

bool window_open() {
    return g_win != nullptr;
}

/** Creates the window and the GL context, then the device that draws into it. */
void open_window(Size size) {
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        throw std::runtime_error(SDL_GetError());
    }
    std::string error;
    MoTechGlProfile profile = MOTECH_GL_ES_30;
    if (!open_profile(size, profile, error)) {
        profile = MOTECH_GL_CORE_33;
        if (!open_profile(size, profile, error)) {
            throw std::runtime_error("No OpenGL ES 3.0 or OpenGL 3.3 context: " + error);
        }
    }
    // Kept for the life of the process: SDL tears the context down after static destructors would
    // run.
    static MoTechGpuGl *const device = create_gl_device(window_host(profile)).release();
    g_device = motech_gpu_gl_api(device);
    gpu_note_limits(*g_device);
    set_gpu_wait_hook(service_from_wait);
    cursor(false);
}

/** Reads the window size in screen units. */
Size window_size() {
    Size size{};
    SDL_GetWindowSize(g_win, &size.w, &size.h);
    return size;
}

/** Finds the folder for settings: the Windows profile, the portable folder or the SDL pref path. */
std::filesystem::path preferences() {
#ifdef _WIN32
    // Keep the profile shared with existing installations and the Windows uninstaller.
    const char *local = std::getenv("LOCALAPPDATA");
    if (local && *local)
        return resolve_preferences_dir(executable_dir(),
                                       std::filesystem::path(local) / "DutyFree2000");
#endif
    char *pref = SDL_GetPrefPath("TimeSplitters", "Recomp");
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
    int interval = 0;
    SDL_GL_GetSwapInterval(&interval);
    int mode = 0;
    if (SDL_GetWindowFlags(g_win) & SDL_WINDOW_FULLSCREEN) {
        mode =
            SDL_GetWindowFullscreenMode(g_win) ? kModeFullscreenExclusive : kModeFullscreenDesktop;
    }
    return {size, mode, interval != 0};
}

/** Turns VSync on or off. */
bool set_vsync(bool enabled) {
    return SDL_GL_SetSwapInterval(enabled ? 1 : 0);
}

/** Applies a size and fullscreen mode, windowed first so the resize takes. */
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
    if (display_mode && !shimmy_video_fullscreen(g_win, true, exclusive ? &closest : nullptr)) {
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
        (void)std::fprintf(stderr, "Cannot restore windowed mode\n");
    }
    SDL_SetWindowPosition(g_win, saved.x, saved.y);
    SDL_SetWindowSize(g_win, saved.width, saved.height);
    const bool exclusive = saved.fullscreen == kModeFullscreenExclusive;
    if (!shimmy_video_fullscreen(g_win, saved.fullscreen != 0, exclusive ? &saved.mode : nullptr) ||
        !set_vsync(saved.vsync)) {
        (void)std::fprintf(stderr, "Cannot restore display settings\n");
    }
    g_prior_display.reset();
}

/** Returns the SDL presenter, or the one a test installed. Fails fast before the window opens. */
Presenter &presenter() {
    if (auto *replacement = replacement_presenter()) {
        return *replacement;
    }
    if (!window_open() || !g_device) {
        throw std::logic_error("The display is not open");
    }
    static SdlPresenter instance;
    return instance;
}
} // namespace dfs::sys
