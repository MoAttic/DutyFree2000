// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_display_modes.h"
#include "sys_gpu.h"
#include "sys_overlay.h"
#include "sys_presenter.h"
#include "sys_public.h"
#include "sys_report.h"
#include "sys_time.h"
#include <SDL3/SDL_opengl.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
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
    dfs_write_text(stderr, "%s", kProcessorRefusal);
    dfs_write_text(stderr, "\n");
    if (isatty(fileno(stderr)) == 0) {
        (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, kWindowTitle, kProcessorRefusal,
                                       nullptr);
    }
    std::_Exit(1);
}

SDL_Window *g_win;
SDL_GLContext g_context;
/** The thread that owns the context. It is never freed, so a late enqueue finds it intact. */
PresenterThread *g_presenter;
/** Whether the swap of the context waits for the display, as the presenter thread last read it. */
std::atomic<bool> g_vsync{false};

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
    if (!found) {
        return "Fullscreen resolution is unavailable";
    }
    const bool moved = closest.w != size.w || closest.h != size.h;
    if (exact && moved) {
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

/** Reads the swap interval of the current context. Presenter thread only. */
void note_vsync() {
    int interval = 0;
    SDL_GL_GetSwapInterval(&interval);
    g_vsync.store(interval != 0, std::memory_order_release);
}

/** Reads what the current context is and writes the startup line. Presenter thread only. */
void log_context(MoTechGlProfile profile, const MoTechGpuApi &device) {
    const auto get_string =
        reinterpret_cast<decltype(&glGetString)>(SDL_GL_GetProcAddress("glGetString"));
    const auto read = [get_string](GLenum name) {
        return reinterpret_cast<const char *>(get_string(name));
    };
    const GlContextReport report{profile, read(GL_VERSION), read(GL_RENDERER), read(GL_VENDOR),
                                 gpu_timer_available(device)};
    dfs_write_text(stderr, "%s", gl_context_line(report).c_str());
}

/** The GL device of the window. It holds the context current on the presenter thread. The window
 *  itself belongs to the guest thread, which reads the drawable size and hands it over with every
 *  frame. */
class GlPresentDevice final : public PresentDevice {
  public:
    /** Takes the context over and creates the device in it. */
    explicit GlPresentDevice(MoTechGlProfile profile) {
        if (!SDL_GL_MakeCurrent(g_win, g_context)) {
            throw std::runtime_error(std::string("Cannot take the GL context: ") + SDL_GetError());
        }
        MoTechGlHost host{};
        host.table = MOTECH_TABLE_HEADER(MoTechGlHost);
        host.self = this;
        host.profile = profile;
        host.load = [](void *, const char *name) { return SDL_GL_GetProcAddress(name); };
        host.output_size = [](void *self, int32_t *width, int32_t *height) {
            const Size size = static_cast<const GlPresentDevice *>(self)->output_;
            *width = size.w;
            *height = size.h;
        };
        host.swap = [](void *) { SDL_GL_SwapWindow(g_win); };
        gl_ = create_gl_device(host);
        finish_ = reinterpret_cast<decltype(&glFinish)>(SDL_GL_GetProcAddress("glFinish"));
        if (!finish_) {
            throw std::runtime_error("The GL context has no glFinish");
        }
        log_context(profile, *motech_gpu_gl_api(gl_.get()));
        note_vsync();
    }
    GlPresentDevice(const GlPresentDevice &) = delete;
    GlPresentDevice &operator=(const GlPresentDevice &) = delete;
    /** Destroys the device while its context is current, then lets the context go. */
    ~GlPresentDevice() override {
        gl_.reset();
        (void)SDL_GL_MakeCurrent(g_win, nullptr);
    }
    /** The table of the GL device. */
    const MoTechGpuApi &api() override {
        return *motech_gpu_gl_api(gl_.get());
    }
    /** Shows and swaps in an output of the size the frame came with. */
    void show(const GpuDisplay &display, Size output, Presentation placement,
              const OverlayFrame *overlay) override {
        output_ = output;
        gpu_show(api(), display, output, placement, overlay, &backdrop_);
    }
    /** Waits for the GPU, which keeps the driver from queuing swaps ahead of the screen. */
    void finish() override {
        finish_();
    }

  private:
    Size output_{0, 0};
    GlDevice gl_;
    decltype(&glFinish) finish_ = nullptr;
};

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
 *  any static when the process exits, so the graphics driver is still whole. */
struct PresenterEnd {
    PresenterEnd() = default;
    PresenterEnd(const PresenterEnd &) = delete;
    PresenterEnd &operator=(const PresenterEnd &) = delete;
    ~PresenterEnd() {
        end_presenter();
    }
};

/** Ties the presenter thread to the window. SDL drops the properties of a window before it unloads
 *  GL, so the thread has let go of the context by then, also when SDL quits. */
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
        g_presenter->submit(display, out, placement, overlay);
        last_present_ns_ = monotonic_ns() - start;
        NativeInput input;
        input.output = out;
        return input;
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

/** See the header: the profile asked for, then the words of the driver. */
std::string gl_context_line(const GlContextReport &report) {
    const auto quoted = [](const char *text) {
        return text ? '"' + std::string(text) + '"' : std::string("unknown");
    };
    const char *asked = report.profile == MOTECH_GL_ES_30 ? "OpenGL ES 3.0" : "OpenGL 3.3 core";
    return std::string("video: asked=\"") + asked + "\" version=" + quoted(report.version) +
           " renderer=" + quoted(report.renderer) + " vendor=" + quoted(report.vendor) +
           " gpu_timer=" + (report.gpu_timer ? "available" : "unavailable") + "\n";
}

/** A device without a timer says so before its first show. */
bool gpu_timer_available(const MoTechGpuApi &device) {
    uint64_t ns = 0;
    return device.gpu_time(device.self, &ns) != MOTECH_ERR_UNSUPPORTED;
}

/** Tries desktop OpenGL, then OpenGL ES. */
std::optional<MoTechGlProfile>
open_desktop_profile(const std::function<bool(MoTechGlProfile)> &open) {
    for (const MoTechGlProfile profile : {MOTECH_GL_CORE_33, MOTECH_GL_ES_30}) {
        if (open(profile)) {
            return profile;
        }
    }
    return std::nullopt;
}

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

/** Creates the window and the GL context, then the thread that owns the context and its device. */
void open_window(Size size) {
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        throw std::runtime_error(SDL_GetError());
    }
    std::string error;
    const auto opened = open_desktop_profile(
        [&](MoTechGlProfile tried) { return open_profile(size, tried, error); });
    if (!opened) {
        throw std::runtime_error("No OpenGL 3.3 or OpenGL ES 3.0 context: " + error);
    }
    const MoTechGlProfile profile = *opened;
    // A context is current on one thread at a time, so this one lets it go for the presenter.
    if (!SDL_GL_MakeCurrent(g_win, nullptr)) {
        throw std::runtime_error(std::string("Cannot release the GL context: ") + SDL_GetError());
    }
    g_presenter = std::make_unique<PresenterThread>([profile] {
                      return std::make_unique<GlPresentDevice>(profile);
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
        const SDL_DisplayMode &mode = *listed.get()[i];
        const auto mhz = std::lround(mode.refresh_rate * float(MOTECH_MILLIHERTZ_PER_HERTZ));
        modes.push_back({static_cast<uint32_t>(mode.w), static_cast<uint32_t>(mode.h),
                         static_cast<uint32_t>(std::max(mhz, 0L))});
    }
    return modes;
}

/** Turns VSync on or off on the thread that holds the context. */
bool set_vsync(bool enabled) {
    bool done = false;
    g_presenter->call([&] {
        done = SDL_GL_SetSwapInterval(enabled ? 1 : 0);
        note_vsync();
    });
    return done;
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
        dfs_write_text(stderr, "Cannot restore windowed mode\n");
    }
    SDL_SetWindowPosition(g_win, saved.x, saved.y);
    SDL_SetWindowSize(g_win, saved.width, saved.height);
    const bool exclusive = saved.fullscreen == kModeFullscreenExclusive;
    if (!shimmy_video_fullscreen(g_win, saved.fullscreen != 0, exclusive ? &saved.mode : nullptr) ||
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
