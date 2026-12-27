// SPDX-License-Identifier: GPL-3.0-or-later
// The window of the game data intake: the system file dialog, a progress bar and a message box.
#include "intake.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <atomic>
#include <stdexcept>

namespace dfs::intake {
namespace {

constexpr const char *kTitle = "DutyFree2000";
/** The left edge, the width, the height and the top of the progress bar, and the text top. */
constexpr float kBarLeft = 24, kBarWidth = 432, kBarHeight = 20, kBarTop = 60, kTextTop = 32;
/** The progress window holds the bar with the same margin on both sides. */
constexpr int kWidth = static_cast<int>(kBarWidth + 2 * kBarLeft);
constexpr int kHeight = static_cast<int>(kBarTop + 3 * kBarHeight);
/** The percent of a finished extraction. */
constexpr int kDonePercent = 100;
/** The colors of the progress window: behind everything, the filled bar and the frame. */
constexpr uint32_t kBackgroundRgb = 0x101014;
constexpr uint32_t kAccentRgb = 0x2563eb;
constexpr uint32_t kFrameRgb = 0xffffff;
/** Where red and green sit in a 0xRRGGBB color, in bits. */
constexpr int kRedShiftBits = 16;
constexpr int kGreenShiftBits = 8;
/** How long one wait for an event of the file dialog lasts, in milliseconds. */
constexpr int kWaitMs = 100;

/** The progress window, open from the first report of an extraction to its end. */
SDL_Window *g_window;
SDL_Renderer *g_renderer;

/** What the file dialog answered. The callback may run on another thread. */
struct Picked {
    std::atomic<bool> done{false};
    std::optional<std::filesystem::path> path;
    std::string error;
};

/** Records the answer of the file dialog. */
void SDLCALL on_picked(void *userdata, const char *const *files, int) {
    auto &picked = *static_cast<Picked *>(userdata);
    if (!files) {
        picked.error = SDL_GetError();
    } else if (*files) {
        picked.path = std::filesystem::path(reinterpret_cast<const char8_t *>(*files));
    }
    picked.done = true;
}

/** Starts the video system of SDL, or throws. */
void start_video() {
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        throw std::runtime_error(std::string("Cannot open a window: ") + SDL_GetError());
    }
}

/** Opens the progress window, or throws. */
void open_progress() {
    start_video();
    if (!SDL_CreateWindowAndRenderer(kTitle, kWidth, kHeight, 0, &g_window, &g_renderer)) {
        const std::string reason = SDL_GetError();
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        throw std::runtime_error("Cannot open a window: " + reason);
    }
}

/** False when the player asked to close the progress window. */
bool still_open() {
    bool open = true;
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        open =
            open && event.type != SDL_EVENT_QUIT && event.type != SDL_EVENT_WINDOW_CLOSE_REQUESTED;
    }
    return open;
}

/** Sets the color the renderer draws with. */
void use_color(uint32_t rgb) {
    SDL_SetRenderDrawColor(g_renderer, static_cast<Uint8>(rgb >> kRedShiftBits),
                           static_cast<Uint8>(rgb >> kGreenShiftBits), static_cast<Uint8>(rgb),
                           SDL_ALPHA_OPAQUE);
}
} // namespace

/** Asks the player for a disc image. Empty when they cancel. Throws when no window opens. */
std::optional<std::filesystem::path> pick_disc() {
    static constexpr SDL_DialogFileFilter kFilter{"TimeSplitters disc image", "chd;iso;bin"};
    start_video();
    Picked picked;
    SDL_ShowOpenFileDialog(on_picked, &picked, nullptr, &kFilter, 1, nullptr, false);
    while (!picked.done) {
        SDL_WaitEventTimeout(nullptr, kWaitMs);
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    if (!picked.error.empty()) {
        throw std::runtime_error("Cannot open the file dialog: " + picked.error);
    }
    return picked.path;
}

/** Shows how far the extraction is. False when the player closed the window. */
bool show_progress(int percent, const std::string &step) {
    if (!g_window) {
        open_progress();
    }
    if (!still_open()) {
        return false;
    }
    const float share = static_cast<float>(std::clamp(percent, 0, kDonePercent)) / kDonePercent;
    const SDL_FRect frame{kBarLeft, kBarTop, kBarWidth, kBarHeight};
    const SDL_FRect fill{kBarLeft, kBarTop, kBarWidth * share, kBarHeight};
    use_color(kBackgroundRgb);
    SDL_RenderClear(g_renderer);
    use_color(kAccentRgb);
    SDL_RenderFillRect(g_renderer, &fill);
    use_color(kFrameRgb);
    SDL_RenderRect(g_renderer, &frame);
    SDL_RenderDebugText(g_renderer, kBarLeft, kTextTop, step.c_str());
    SDL_RenderPresent(g_renderer);
    return true;
}

/** Closes the progress window. */
void close_progress() {
    if (!g_window) {
        return;
    }
    SDL_DestroyRenderer(g_renderer);
    SDL_DestroyWindow(g_window);
    g_renderer = nullptr;
    g_window = nullptr;
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

/** Tells the player why the last step failed. */
void show_error(const std::string &message) {
    (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, kTitle, message.c_str(), nullptr);
}

} // namespace dfs::intake
