// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_display_modes.h"
#include "sys_overlay.h"
#include "sys_presenter.h"
#include "sys_public.h"
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <shimmy/runtime.h>
#include <stdexcept>
#include <unordered_map>

namespace dfs::sys {
namespace {
/** The fullscreen mode values of the Display Mode option. */
constexpr int kModeFullscreenDesktop = 1;
constexpr int kModeFullscreenExclusive = 2;
/** Each pixel of the frame texture takes this many bytes. */
constexpr int kBytesPerPixel = 4;
/** The alpha of an opaque pixel. */
constexpr Uint8 kOpaque = 255;

SDL_Window *g_win;
SDL_Renderer *g_ren;
SDL_Texture *g_tex, *g_scaled;

/** The window state saved before a mode change, so a failed change can be undone. */
struct DisplaySnapshot {
    Uint32 fullscreen;
    SDL_DisplayMode mode;
    int x, y, width, height;
    bool vsync;
};
std::optional<DisplaySnapshot> g_prior_display;

/** Fails fast with the SDL error text when a call reported failure. */
void require(bool result) {
    if (!result) {
        throw std::runtime_error(SDL_GetError());
    }
}

/** Makes sure a texture exists at the size and access, replacing one of another size. */
void texture(SDL_Texture *&tex, SDL_TextureAccess access, Size size) {
    if (tex && tex->w == size.w && tex->h == size.h) {
        return;
    }
    SDL_DestroyTexture(tex);
    tex = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_ABGR8888, access, size.w, size.h);
    if (!tex) {
        throw std::runtime_error(SDL_GetError());
    }
}

/** Converts a pixel rectangle to the float rectangle SDL draws with. */
SDL_FRect native(Rect r) {
    return {float(r.x), float(r.y), float(r.w), float(r.h)};
}

/** Reads the renderer name from video.cfg in the preferences folder, empty to let SDL choose. */
std::string configured_driver() {
    const auto root = preferences().string();
    ShimmyFiles files{root.c_str(), nullptr, nullptr, 0};
    ShimmySetting driver{"renderer", SHIMMY_STRING, {.string = {}}};
    if (auto *file = shimmy_files_open(&files, "video.cfg")) {
        const bool ok = shimmy_config_load(file, &driver, 1);
        (void)std::fclose(file);
        if (!ok) {
            throw std::runtime_error("Invalid video.cfg");
        }
    }
    return driver.value.string;
}

/** Finds the fullscreen mode nearest to size and returns error text when none fits. */
std::string closest_mode(Size size, bool exact, SDL_DisplayMode &closest) {
    const bool found = SDL_GetClosestFullscreenDisplayMode(SDL_GetDisplayForWindow(g_win), size.w,
                                                           size.h, 0, true, &closest);
    if (!found || (exact && (closest.w != size.w || closest.h != size.h))) {
        return "Fullscreen resolution is unavailable";
    }
    return {};
}

/** Fills the output with black when the placed frame leaves borders. */
void clear_borders(Rect dest, int width, int height) {
    // The opaque frame replaces the full output unless there are borders.
    if (!dest.x && !dest.y && dest.w == width && dest.h == height) {
        return;
    }
    SDL_SetRenderDrawColor(g_ren, 0, 0, 0, kOpaque);
    require(SDL_RenderClear(g_ren));
}

/** Draws the uploaded frame through an intermediate target and returns the texture to place. */
SDL_Texture *render_scaled(Size target, SDL_ScaleMode filter) {
    texture(g_scaled, SDL_TEXTUREACCESS_TARGET, target);
    require(SDL_SetRenderTarget(g_ren, g_scaled));
    require(SDL_RenderTexture(g_ren, g_tex, nullptr, nullptr));
    require(SDL_SetRenderTarget(g_ren, nullptr));
    require(SDL_SetTextureScaleMode(g_scaled, filter));
    return g_scaled;
}

/** The SDL end of the overlay: textures are created once per key and cached, and each run is one
 *  RenderGeometry call. */
class SdlOverlayDevice final : public OverlayDevice {
  public:
    /** Destroys every cached texture. */
    ~SdlOverlayDevice() override {
        clear();
    }
    /** Says whether a texture is cached under the key. */
    bool has(uint64_t key) const override {
        return textures_.count(key) != 0;
    }
    /** Creates a blended texture from texels and caches it under the key. */
    bool upload(uint64_t key, Size size, const uint32_t *texels, bool linear) override {
        if (!g_ren || !texels || size.w <= 0 || size.h <= 0) {
            return false;
        }
        SDL_Texture *tex = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_RGBA32,
                                             SDL_TEXTUREACCESS_STATIC, size.w, size.h);
        if (!tex || !SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND) ||
            !SDL_SetTextureScaleMode(tex, linear ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST) ||
            !SDL_UpdateTexture(tex, nullptr, texels, size.w * kBytesPerPixel)) {
            SDL_DestroyTexture(tex);
            return false;
        }
        textures_[key] = tex;
        return true;
    }
    /** Draws the triangles with the texture of the key, or untextured for key 0. */
    void draw(uint64_t key, std::span<const OverlayVertex> vertices) override {
        SDL_Texture *tex = nullptr;
        if (key != 0) {
            auto it = textures_.find(key);
            if (it == textures_.end()) {
                return;
            }
            tex = it->second;
        }
        vertices_.clear();
        for (const auto &v : vertices) {
            vertices_.push_back({{v.x, v.y}, {v.r, v.g, v.b, v.a}, {v.u, v.v}});
        }
        require(
            SDL_RenderGeometry(g_ren, tex, vertices_.data(), int(vertices_.size()), nullptr, 0));
    }
    /** Destroys every cached texture. */
    void clear() {
        for (auto &[key, tex] : textures_) {
            SDL_DestroyTexture(tex);
        }
        textures_.clear();
    }

  private:
    std::unordered_map<uint64_t, SDL_Texture *> textures_;
    std::vector<SDL_Vertex> vertices_;
};

/** The SDL presenter: it uploads the frame, places it, draws the overlay and presents. */
class SdlPresenter final : public Presenter {
  public:
    /** Draws one frame with its overlay and reports the output. SDL input arrives through the
     *  event pump of the pad layer, so the report carries neutral sticks and no buttons. */
    NativeInput present(std::span<const uint32_t> pixels, Size size, Presentation placement,
                        const OverlayFrame *overlay) override {
        const uint64_t start = monotonic_ns();
        upload(pixels.data(), size);
        const Size out = display().size;
        draw_frame(fit_output(out, placement.widescreen),
                   scaled_target(size, placement.render_scale), placement.linear,
                   placement.brightness);
        if (overlay && !overlay->empty()) {
            (void)draw_overlay(*overlay);
        }
        dfs::sys::present();
        last_present_ns_ = monotonic_ns() - start;
        NativeInput input;
        input.output = out;
        return input;
    }
    /** Reads the render output of the window, zero before it opens. */
    Size output() const override {
        return window_open() ? display().size : Size{0, 0};
    }
    /** Reports what the last present cost. */
    uint64_t last_present_ns() const override {
        return last_present_ns_;
    }

  private:
    uint64_t last_present_ns_ = 0;
};
} // namespace

/** Shows or hides the cursor. */
void cursor(bool visible) {
    visible ? SDL_ShowCursor() : SDL_HideCursor();
}

/** Captures the mouse for look input, or releases it. */
void relative_mouse(bool enabled) {
    if (g_win && SDL_GetWindowRelativeMouseMode(g_win) != enabled) {
        SDL_SetWindowRelativeMouseMode(g_win, enabled);
    }
}

/** Says whether the window exists. */
bool window_open() {
    return g_win != nullptr;
}

/** Creates the window and the renderer and hides the cursor. */
void open_window(Size size) {
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        throw std::runtime_error(SDL_GetError());
    }
    g_win = shimmy_video_open("DutyFree2000", size.w, size.h);
    if (!g_win) {
        throw std::runtime_error(SDL_GetError());
    }
    // Optional host renderer selection, separate from the game's JSON settings.
    const std::string driver = configured_driver();
    g_ren = SDL_CreateRenderer(g_win, driver.empty() ? nullptr : driver.c_str());
    if (!g_ren) {
        throw std::runtime_error(SDL_GetError());
    }
    SDL_SetRenderDrawBlendMode(g_ren, SDL_BLENDMODE_BLEND);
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

/** Reads the render output, the fullscreen mode and VSync from the live window. */
Display display() {
    int w = 0, h = 0;
    SDL_GetRenderOutputSize(g_ren, &w, &h);
    int vsync = 0;
    SDL_GetRenderVSync(g_ren, &vsync);
    int mode = 0;
    if (SDL_GetWindowFlags(g_win) & SDL_WINDOW_FULLSCREEN) {
        mode =
            SDL_GetWindowFullscreenMode(g_win) ? kModeFullscreenExclusive : kModeFullscreenDesktop;
    }
    return {{w, h}, mode, vsync != 0};
}

/** Says whether a renderer exists to draw intermediate targets. */
bool supports_targets() {
    return g_ren != nullptr;
}

/** Turns VSync on or off. */
bool set_vsync(bool enabled) {
    return SDL_SetRenderVSync(g_ren, enabled);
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

/** Copies a finished frame into the streaming texture. */
void upload(const uint32_t *pixels, Size size) {
    texture(g_tex, SDL_TEXTUREACCESS_STREAMING, size);
    require(SDL_UpdateTexture(g_tex, nullptr, pixels, size.w * kBytesPerPixel));
}

/** Draws the uploaded frame into dest with the filter and brightness, scaled through a target when
 *  one is asked for. */
void draw_frame(Rect dest, Size target, bool linear, uint8_t brightness) {
    if (!g_ren || !g_tex) {
        return;
    }
    int width = 0, height = 0;
    require(SDL_GetRenderOutputSize(g_ren, &width, &height));
    if (width <= 0 || height <= 0) {
        return;
    }
    clear_borders(dest, width, height);
    const auto filter = linear ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST;
    require(SDL_SetTextureScaleMode(g_tex, filter));
    require(SDL_SetTextureColorMod(g_tex, brightness, brightness, brightness));
    SDL_Texture *frame = target.w && target.h ? render_scaled(target, filter) : g_tex;
    const auto rect = native(dest);
    require(SDL_RenderTexture(g_ren, frame, nullptr, &rect));
}

/** Draws the overlay over the whole output, and false when there is no renderer to draw with. */
bool draw_overlay(const OverlayFrame &frame) {
    if (!g_ren) {
        return false;
    }
    int width = 0, height = 0;
    if (!SDL_GetRenderOutputSize(g_ren, &width, &height) || width <= 0 || height <= 0) {
        return false;
    }
    // Kept for the life of the process: SDL tears the renderer down after static destructors would
    // run.
    static auto *device = new SdlOverlayDevice;
    OverlayPainter{*device}.draw(frame, {0, 0, width, height});
    return true;
}

/** Shows what was drawn. */
void present() {
    if (g_ren) {
        SDL_RenderPresent(g_ren);
    }
}

/** Returns the SDL presenter, or the one a test installed. Fails fast before the window opens. */
Presenter &presenter() {
    if (auto *replacement = replacement_presenter()) {
        return *replacement;
    }
    if (!window_open()) {
        throw std::logic_error("The display is not open");
    }
    static SdlPresenter instance;
    return instance;
}
} // namespace dfs::sys
