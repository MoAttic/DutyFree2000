// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_public.h"
#include <SDL.h>
#include <cstdio>
#include <optional>
#include <stdexcept>

namespace dfs::sys {
static SDL_Window *g_win;
static SDL_Renderer *g_ren;
static SDL_Texture *g_tex, *g_scaled;
static SDL_Texture *g_prompt_atlas;
static SDL_Texture *g_font_atlas;
struct DisplaySnapshot {
    Uint32 fullscreen;
    SDL_DisplayMode mode;
    int x, y, width, height;
    bool vsync;
};
static std::optional<DisplaySnapshot> g_prior_display;

bool window_open() { return g_win != nullptr; }

void open_window(Size size) {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0)
        throw std::runtime_error(SDL_GetError());
    g_win = SDL_CreateWindow("TimeSplitters recomp", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
                             size.w, size.h, SDL_WINDOW_RESIZABLE);
    if (g_win) g_ren = SDL_CreateRenderer(g_win, -1, 0);
    if (!g_ren) throw std::runtime_error(SDL_GetError());
    SDL_SetRenderDrawBlendMode(g_ren, SDL_BLENDMODE_BLEND);
    cursor(false);
}

Size window_size() {
    Size size{};
    SDL_GetWindowSize(g_win, &size.w, &size.h);
    return size;
}

std::filesystem::path preferences() {
    char *pref = SDL_GetPrefPath("TimeSplitters", "Recomp");
    const auto directory = pref ? std::filesystem::path(pref) : std::filesystem::path{};
    SDL_free(pref);
    return resolve_preferences_dir(executable_dir(), directory);
}

Display display() {
    int w = 0, h = 0;
    SDL_GetRendererOutputSize(g_ren, &w, &h);
    SDL_RendererInfo renderer{};
    SDL_GetRendererInfo(g_ren, &renderer);
    const auto flags = SDL_GetWindowFlags(g_win);
    const int mode = (flags & SDL_WINDOW_FULLSCREEN_DESKTOP) == SDL_WINDOW_FULLSCREEN_DESKTOP ? 1 :
        (flags & SDL_WINDOW_FULLSCREEN) ? 2 : 0;
    return {{w, h}, mode, bool(renderer.flags & SDL_RENDERER_PRESENTVSYNC)};
}

bool supports_targets() { return SDL_RenderTargetSupported(g_ren); }
bool set_vsync(bool enabled) { return SDL_RenderSetVSync(g_ren, enabled) == 0; }

std::string set_mode(Size size, int display_mode, bool exact) {
    const auto [width, height] = size;
    if (SDL_SetWindowFullscreen(g_win, 0) != 0) return "Cannot change display mode";
    SDL_SetWindowSize(g_win, width, height);
    if (display_mode == 2) {
        const int display = SDL_GetWindowDisplayIndex(g_win);
        SDL_DisplayMode requested{}, closest{};
        requested.w = width;
        requested.h = height;
        if (!SDL_GetClosestDisplayMode(display, &requested, &closest) ||
            (exact && (closest.w != width || closest.h != height)) ||
            SDL_SetWindowDisplayMode(g_win, &closest) != 0)
            return "Fullscreen resolution is unavailable";
    }
    const Uint32 mode = display_mode == 2 ? SDL_WINDOW_FULLSCREEN :
        display_mode == 1 ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0;
    if (SDL_SetWindowFullscreen(g_win, mode) != 0) return "Cannot change display mode";
    return {};
}

void save_display() {
    DisplaySnapshot saved{};
    saved.fullscreen = SDL_GetWindowFlags(g_win) & SDL_WINDOW_FULLSCREEN_DESKTOP;
    SDL_GetWindowDisplayMode(g_win, &saved.mode);
    SDL_GetWindowPosition(g_win, &saved.x, &saved.y);
    SDL_GetWindowSize(g_win, &saved.width, &saved.height);
    saved.vsync = display().vsync;
    g_prior_display = saved;
}

void restore_display() {
    if (g_prior_display) {
        const auto &saved = *g_prior_display;
        if (SDL_SetWindowFullscreen(g_win, 0) != 0)
            std::fprintf(stderr, "Cannot restore windowed mode\n");
        SDL_SetWindowPosition(g_win, saved.x, saved.y);
        SDL_SetWindowSize(g_win, saved.width, saved.height);
        if (SDL_SetWindowDisplayMode(g_win, &saved.mode) != 0 ||
            SDL_SetWindowFullscreen(g_win, saved.fullscreen) != 0 ||
            SDL_RenderSetVSync(g_ren, saved.vsync) != 0)
            std::fprintf(stderr, "Cannot restore display settings\n");
        g_prior_display.reset();
    }
}

static void require(int result) {
    if (result < 0) throw std::runtime_error(SDL_GetError());
}

static void texture(SDL_Texture *&tex, int access, Size size) {
    int w, h;
    if (tex && SDL_QueryTexture(tex, nullptr, nullptr, &w, &h) == 0 && w == size.w && h == size.h)
        return;
    SDL_DestroyTexture(tex);
    tex = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_ABGR8888, access, size.w, size.h);
    if (!tex) throw std::runtime_error(SDL_GetError());
}

void upload(const uint32_t *pixels, Size size) {
    texture(g_tex, SDL_TEXTUREACCESS_STREAMING, size);
    require(SDL_UpdateTexture(g_tex, nullptr, pixels, size.w * 4));
}

static SDL_Rect native(Rect r) { return {r.x, r.y, r.w, r.h}; }

void draw_frame(Rect dest, Size target, bool linear, uint8_t brightness) {
    int width, height;
    require(SDL_GetRendererOutputSize(g_ren, &width, &height));
    // The opaque frame replaces the full output unless there are borders.
    if (dest.x || dest.y || dest.w != width || dest.h != height) {
        SDL_SetRenderDrawColor(g_ren, 0, 0, 0, 255);
        require(SDL_RenderClear(g_ren));
    }
    auto filter = linear ? SDL_ScaleModeLinear : SDL_ScaleModeNearest;
    require(SDL_SetTextureScaleMode(g_tex, filter));
    require(SDL_SetTextureColorMod(g_tex, brightness, brightness, brightness));
    SDL_Texture *frame = g_tex;
    if (target.w && target.h) {
        texture(g_scaled, SDL_TEXTUREACCESS_TARGET, target);
        require(SDL_SetRenderTarget(g_ren, g_scaled));
        require(SDL_RenderCopy(g_ren, g_tex, nullptr, nullptr));
        require(SDL_SetRenderTarget(g_ren, nullptr));
        require(SDL_SetTextureScaleMode(g_scaled, filter));
        frame = g_scaled;
    }
    auto rect = native(dest);
    require(SDL_RenderCopy(g_ren, frame, nullptr, &rect));
}

void fill(Rect rect, uint32_t rgba) {
    auto r = native(rect);
    SDL_SetRenderDrawColor(g_ren, rgba >> 24, rgba >> 16, rgba >> 8, rgba);
    require(SDL_RenderFillRect(g_ren, &r));
}

void clip(const Rect *rect) {
    SDL_Rect r{};
    if (rect) r = native(*rect);
    require(SDL_RenderSetClipRect(g_ren, rect ? &r : nullptr));
}

bool atlas_ready() { return g_prompt_atlas != nullptr; }

bool upload_atlas(const void *pixels, Size size) {
    auto &atlas = g_prompt_atlas;
    atlas = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, size.w, size.h);
    if (!atlas || SDL_SetTextureBlendMode(atlas, SDL_BLENDMODE_BLEND) != 0 ||
        SDL_SetTextureScaleMode(atlas, SDL_ScaleModeNearest) != 0 ||
        SDL_UpdateTexture(atlas, nullptr, pixels, size.w * 4) != 0) {
        SDL_DestroyTexture(atlas);
        atlas = nullptr;
        return false;
    }
    return true;
}

void draw_icon(Rect source, Rect dest) {
    auto from = native(source), to = native(dest);
    require(SDL_RenderCopy(g_ren, g_prompt_atlas, &from, &to));
}

bool font_ready() { return g_font_atlas != nullptr; }

bool upload_font(const void *pixels, Size size) {
    if (g_font_atlas) {
        SDL_DestroyTexture(g_font_atlas);
        g_font_atlas = nullptr;
    }
    auto &atlas = g_font_atlas;
    atlas = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, size.w, size.h);
    if (!atlas || SDL_SetTextureBlendMode(atlas, SDL_BLENDMODE_BLEND) != 0 ||
        SDL_SetTextureScaleMode(atlas, SDL_ScaleModeLinear) != 0 ||
        SDL_UpdateTexture(atlas, nullptr, pixels, size.w * 4) != 0) {
        SDL_DestroyTexture(atlas);
        atlas = nullptr;
        return false;
    }
    return true;
}

void draw_glyph(Rect source, Rect dest, uint32_t rgba) {
    if (!g_font_atlas) return;
    auto from = native(source), to = native(dest);
    SDL_SetTextureColorMod(g_font_atlas, uint8_t(rgba >> 24), uint8_t((rgba >> 16) & 255u), uint8_t((rgba >> 8) & 255u));
    SDL_SetTextureAlphaMod(g_font_atlas, uint8_t(rgba & 255u));
    require(SDL_RenderCopy(g_ren, g_font_atlas, &from, &to));
}

bool button_labels() { return SDL_GetHintBoolean(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, SDL_TRUE); }
void present() { SDL_RenderPresent(g_ren); }
}
