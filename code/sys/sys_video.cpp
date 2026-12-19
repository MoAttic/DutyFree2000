// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_overlay.h"
#include "sys_public.h"
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <shimmy/runtime.h>
#include <stdexcept>
#include <unordered_map>

namespace dfs::sys {
static SDL_Window *g_win;
static SDL_Renderer *g_ren;
static SDL_Texture *g_tex, *g_scaled;
struct DisplaySnapshot {
    Uint32 fullscreen;
    SDL_DisplayMode mode;
    int x, y, width, height;
    bool vsync;
};
static std::optional<DisplaySnapshot> g_prior_display;

void cursor(bool visible) {
    visible ? SDL_ShowCursor() : SDL_HideCursor();
}
void relative_mouse(bool enabled) {
    if (g_win && SDL_GetWindowRelativeMouseMode(g_win) != enabled)
        SDL_SetWindowRelativeMouseMode(g_win, enabled);
}

bool window_open() {
    return g_win != nullptr;
}

void open_window(Size size) {
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD))
        throw std::runtime_error(SDL_GetError());
    g_win = shimmy_video_open("DutyFree2000", size.w, size.h);
    if (!g_win)
        throw std::runtime_error(SDL_GetError());
    // Optional host renderer selection, separate from the game's JSON settings.
    auto root = preferences().string();
    ShimmyFiles files{root.c_str(), nullptr, nullptr, 0};
    ShimmySetting driver{"renderer", SHIMMY_STRING, {.string = {}}};
    if (auto *file = shimmy_files_open(&files, "video.cfg")) {
        bool ok = shimmy_config_load(file, &driver, 1);
        std::fclose(file);
        if (!ok)
            throw std::runtime_error("Invalid video.cfg");
    }
    g_ren = SDL_CreateRenderer(g_win, *driver.value.string ? driver.value.string : nullptr);
    if (!g_ren)
        throw std::runtime_error(SDL_GetError());
    SDL_SetRenderDrawBlendMode(g_ren, SDL_BLENDMODE_BLEND);
    cursor(false);
}

Size window_size() {
    Size size{};
    SDL_GetWindowSize(g_win, &size.w, &size.h);
    return size;
}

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
    return resolve_preferences_dir(executable_dir(), directory);
}

Display display() {
    int w = 0, h = 0;
    SDL_GetRenderOutputSize(g_ren, &w, &h);
    int vsync = 0;
    SDL_GetRenderVSync(g_ren, &vsync);
    int mode = 0;
    if (SDL_GetWindowFlags(g_win) & SDL_WINDOW_FULLSCREEN)
        mode = SDL_GetWindowFullscreenMode(g_win) ? 2 : 1;
    return {{w, h}, mode, vsync != 0};
}

bool supports_targets() {
    return g_ren != nullptr;
}
bool set_vsync(bool enabled) {
    return SDL_SetRenderVSync(g_ren, enabled);
}

std::string set_mode(Size size, int display_mode, bool exact) {
    if (!shimmy_video_fullscreen(g_win, false, nullptr) ||
        !shimmy_video_resize(g_win, size.w, size.h))
        return "Cannot change display mode";
    SDL_DisplayMode closest{};
    if (display_mode == 2 &&
        (!SDL_GetClosestFullscreenDisplayMode(SDL_GetDisplayForWindow(g_win), size.w, size.h, 0,
                                              true, &closest) ||
         (exact && (closest.w != size.w || closest.h != size.h))))
        return "Fullscreen resolution is unavailable";
    if (display_mode &&
        !shimmy_video_fullscreen(g_win, true, display_mode == 2 ? &closest : nullptr))
        return "Cannot change display mode";
    return {};
}

void save_display() {
    DisplaySnapshot saved{};
    saved.fullscreen = display().mode;
    if (auto mode = SDL_GetWindowFullscreenMode(g_win))
        saved.mode = *mode;
    SDL_GetWindowPosition(g_win, &saved.x, &saved.y);
    SDL_GetWindowSize(g_win, &saved.width, &saved.height);
    saved.vsync = display().vsync;
    g_prior_display = saved;
}

void restore_display() {
    if (g_prior_display) {
        const auto &saved = *g_prior_display;
        if (!shimmy_video_fullscreen(g_win, false, nullptr))
            std::fprintf(stderr, "Cannot restore windowed mode\n");
        SDL_SetWindowPosition(g_win, saved.x, saved.y);
        SDL_SetWindowSize(g_win, saved.width, saved.height);
        if (!shimmy_video_fullscreen(g_win, saved.fullscreen != 0,
                                     saved.fullscreen == 2 ? &saved.mode : nullptr) ||
            !set_vsync(saved.vsync))
            std::fprintf(stderr, "Cannot restore display settings\n");
        g_prior_display.reset();
    }
}

static void require(bool result) {
    if (!result)
        throw std::runtime_error(SDL_GetError());
}

static void texture(SDL_Texture *&tex, SDL_TextureAccess access, Size size) {
    if (tex && tex->w == size.w && tex->h == size.h)
        return;
    SDL_DestroyTexture(tex);
    tex = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_ABGR8888, access, size.w, size.h);
    if (!tex)
        throw std::runtime_error(SDL_GetError());
}

void upload(const uint32_t *pixels, Size size) {
    texture(g_tex, SDL_TEXTUREACCESS_STREAMING, size);
    require(SDL_UpdateTexture(g_tex, nullptr, pixels, size.w * 4));
}

static SDL_FRect native(Rect r) {
    return {float(r.x), float(r.y), float(r.w), float(r.h)};
}

void draw_frame(Rect dest, Size target, bool linear, uint8_t brightness) {
    if (!g_ren || !g_tex)
        return;
    int width = 0, height = 0;
    require(SDL_GetRenderOutputSize(g_ren, &width, &height));
    if (width <= 0 || height <= 0)
        return;
    // The opaque frame replaces the full output unless there are borders.
    if (dest.x || dest.y || dest.w != width || dest.h != height) {
        SDL_SetRenderDrawColor(g_ren, 0, 0, 0, 255);
        require(SDL_RenderClear(g_ren));
    }
    auto filter = linear ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST;
    require(SDL_SetTextureScaleMode(g_tex, filter));
    require(SDL_SetTextureColorMod(g_tex, brightness, brightness, brightness));
    SDL_Texture *frame = g_tex;
    if (target.w && target.h) {
        texture(g_scaled, SDL_TEXTUREACCESS_TARGET, target);
        require(SDL_SetRenderTarget(g_ren, g_scaled));
        require(SDL_RenderTexture(g_ren, g_tex, nullptr, nullptr));
        require(SDL_SetRenderTarget(g_ren, nullptr));
        require(SDL_SetTextureScaleMode(g_scaled, filter));
        frame = g_scaled;
    }
    auto rect = native(dest);
    require(SDL_RenderTexture(g_ren, frame, nullptr, &rect));
}

namespace {
// The SDL end of the overlay: textures are created once per key and cached, and each run is one
// RenderGeometry call.
class SdlOverlayDevice final : public OverlayDevice {
  public:
    ~SdlOverlayDevice() override {
        clear();
    }
    bool has(uint64_t key) const override {
        return textures_.count(key) != 0;
    }
    bool upload(uint64_t key, Size size, const uint32_t *texels, bool linear) override {
        if (!g_ren || !texels || size.w <= 0 || size.h <= 0)
            return false;
        SDL_Texture *tex = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_RGBA32,
                                             SDL_TEXTUREACCESS_STATIC, size.w, size.h);
        if (!tex || !SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND) ||
            !SDL_SetTextureScaleMode(tex, linear ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST) ||
            !SDL_UpdateTexture(tex, nullptr, texels, size.w * 4)) {
            SDL_DestroyTexture(tex);
            return false;
        }
        textures_[key] = tex;
        return true;
    }
    void draw(uint64_t key, std::span<const OverlayVertex> vertices) override {
        SDL_Texture *tex = nullptr;
        if (key != 0) {
            auto it = textures_.find(key);
            if (it == textures_.end())
                return;
            tex = it->second;
        }
        vertices_.clear();
        for (const auto &v : vertices)
            vertices_.push_back({{v.x, v.y}, {v.r, v.g, v.b, v.a}, {v.u, v.v}});
        require(
            SDL_RenderGeometry(g_ren, tex, vertices_.data(), int(vertices_.size()), nullptr, 0));
    }
    void clear() {
        for (auto &[key, tex] : textures_)
            SDL_DestroyTexture(tex);
        textures_.clear();
    }

  private:
    std::unordered_map<uint64_t, SDL_Texture *> textures_;
    std::vector<SDL_Vertex> vertices_;
};
} // namespace

bool draw_overlay(const OverlayFrame &frame) {
    if (!g_ren)
        return false;
    int width = 0, height = 0;
    if (!SDL_GetRenderOutputSize(g_ren, &width, &height) || width <= 0 || height <= 0)
        return false;
    // Kept for the life of the process: SDL tears the renderer down after static destructors would
    // run.
    static auto *device = new SdlOverlayDevice;
    OverlayPainter{*device}.draw(frame, {0, 0, width, height});
    return true;
}

void present() {
    if (g_ren)
        SDL_RenderPresent(g_ren);
}
} // namespace dfs::sys
