// SPDX-License-Identifier: GPL-3.0-or-later
/** The public face of the host adapter: clock, files, audio, display geometry and events. */
#pragma once
#ifdef __ANDROID__
struct ANativeWindow;
#endif
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace dfs::sys {
/** Reads the host monotonic clock so every wait and frame cap shares one time base, in nanoseconds.
 */
uint64_t monotonic_ns();
/** Runs entry on a thread with a stack of stack_bytes so the guest gets the stack it was built for.
 */
int run(size_t stack_bytes, const std::function<int()> &entry);
/** Applies the host hints that keep a slow device responsive and returns the hint count applied. */
int apply_low_end_env_hints();
/** How a file read ended, so a missing file is told apart from a broken one. */
enum class Read { ok, missing, error };
/** Loads a whole file into out and leaves out untouched unless the read succeeded. */
Read read_file(const std::filesystem::path &path, std::string &out);
/** Replaces a file so a reader sees the old bytes or the new ones and never a torn mix. */
[[nodiscard]] bool write_atomic(const std::filesystem::path &path, std::string_view bytes);
/** Finds the folder holding the running program, empty when the host does not expose one. */
std::filesystem::path executable_dir();
/** Returns base_dir when the install is portable, so settings travel with it, else empty. */
std::filesystem::path resolve_portable_dir(const std::filesystem::path &base_dir);
/** Picks the settings folder: the portable install when there is one, else the system folder. */
std::filesystem::path resolve_preferences_dir(const std::filesystem::path &exe_dir,
                                              const std::filesystem::path &system_dir);

/** Starts host audio that pulls stereo 16 bit frames from pull, and false when no device opens. */
[[nodiscard]] bool audio_open(int rate, void (*pull)(int16_t *, size_t));
/** Stops host audio and forgets the pull function. Safe to call when audio never opened. */
void audio_close();
/** Names a keyboard scan code for the menus, empty for a code that has no name. */
std::string key_name(int code);

/** A width and height in pixels. */
struct Size {
    int w, h;
};
/** A rectangle in pixels from the top left corner. */
struct Rect {
    int x, y, w, h;
};
struct OverlayFrame;
/** Places the displayed frame in an output: the whole output, or the largest 16 by 9 area centered
 *  in it. */
inline Rect fit_output(Size output, bool widescreen) {
    const int width = output.w > 0 ? output.w : 0, height = output.h > 0 ? output.h : 0;
    Rect dest{0, 0, width, height};
    if (widescreen) {
        // Narrower than 16 by 9 letterboxes to 16 by 9. Wider fills the output up to 32 by 9, then
        // pillarboxes.
        dest.w = width < height * 32 / 9 ? width : height * 32 / 9;
        dest.h = height < width * 9 / 16 ? height : width * 9 / 16;
        dest.x = (width - dest.w) / 2;
        dest.y = (height - dest.h) / 2;
    }
    return dest;
}
/** Tells how much wider than the original 4 by 3 the picture is shown, so the game can widen its
 *  horizontal view and the stretched frame keeps true shapes. One with Widescreen off. */
inline float view_aspect_scale(Size output, bool widescreen) {
    const Rect dest = fit_output(output, widescreen);
    if (!widescreen || dest.w <= 0 || dest.h <= 0) {
        return 1.0f;
    }
    const float scale = float(dest.w) * 3.0f / (float(dest.h) * 4.0f);
    return scale > 1.0f ? scale : 1.0f;
}
/** The lowest and highest Render Scale in percent. */
inline constexpr int kRenderScaleMinPercent = 50;
inline constexpr int kRenderScaleMaxPercent = 200;
/** The Render Scale that draws the frame at its own size. */
inline constexpr int kRenderScaleNativePercent = 100;
/** Sizes the intermediate target for a Render Scale, with a zero size meaning no target is needed.
 */
inline Size scaled_target(Size source, int percent) {
    if (percent == kRenderScaleNativePercent) {
        return {0, 0};
    }
    const int scale = percent < kRenderScaleMinPercent   ? kRenderScaleMinPercent
                      : percent > kRenderScaleMaxPercent ? kRenderScaleMaxPercent
                                                         : percent;
    const int w = source.w * scale / kRenderScaleNativePercent;
    const int h = source.h * scale / kRenderScaleNativePercent;
    return {w > 1 ? w : 1, h > 1 ? h : 1};
}
/** How the host puts a frame on screen. Scaling, filtering and brightness happen on the GPU, not in
 *  the pixels. */
struct Presentation {
    bool widescreen = false;                      /**< Fit the frame to a 16 by 9 area. */
    bool linear = false;                          /**< Filter the frame instead of sampling. */
    uint8_t brightness = 255;                     /**< Shader factor, 255 leaves it as is. */
    int render_scale = kRenderScaleNativePercent; /**< Intermediate target size in percent. */
    bool operator==(const Presentation &) const = default;
};
/** What a presenter reports back after each frame: the pad as the game reads it and the window. */
struct NativeInput {
    uint16_t buttons{};                          /**< PS2 pad buttons held, one bit each. */
    std::array<int, 4> axes{128, 128, 128, 128}; /**< Stick axes, 128 is centered. */
    Size output{0, 0};                           /**< The window in pixels, zero when not known. */
};
#ifdef __ANDROID__
/** Gives the host the folder that holds settings, since the activity knows it and the process does
 *  not. */
void android_preferences(std::filesystem::path directory);
/** Pauses or resumes presenting when the activity loses or regains the screen. */
void android_paused(bool paused);
/** Blocks while the activity is paused and returns the nanoseconds spent paused since the last
 * call. */
uint64_t android_wait_resumed();
/** Hands the host the window to draw into, or null when the window is gone. */
void android_surface(ANativeWindow *window);
/** Stores the pad state the next presented frame reports to the game. */
void android_input(NativeInput input);
/** Silences host audio while the activity is in the background. */
void audio_suspend();
/** Starts host audio again after audio_suspend. */
void audio_resume();
#endif
/** Finds the folder that holds settings and saves, empty when the host has none. */
std::filesystem::path preferences();
/** The window state the options menu reads: size in pixels, fullscreen mode and VSync. */
struct Display {
    Size size;
    int mode;
    bool vsync;
};
/** The kinds of gamepad the button prompts tell apart. */
enum class PadType { Unknown, Xbox, Switch, PS4, PS5, PS3 };
/** Says whether the host shows button labels in prompts, which every host here does. */
inline bool button_labels() {
    return true;
}
#ifdef TS_WITH_SDL
/** Draws the native UI overlay over the displayed frame on the GPU, quads in the design space of
 * the frame placed over the whole output. Textures upload once per key and stay cached. False when
 * no GPU device is open, and then no pixels are touched. */
bool draw_overlay(const OverlayFrame &frame);
/** Creates the window and its renderer, and fails fast when the host refuses either. */
void open_window(Size size);
/** Says whether the window exists yet. */
bool window_open();
/** Reads the window size in screen units, which can differ from the render output. */
Size window_size();
/** Reads the render output size, the fullscreen mode and VSync as the window has them now. */
Display display();
/** Says whether the renderer can draw to an intermediate target for Render Scale. */
bool supports_targets();
/** Remembers the window state so restore_display can undo a mode change. */
void save_display();
/** Puts the window back to the state save_display remembered, if it remembered one. */
void restore_display();
/** Applies a size and fullscreen mode and returns the error text, empty when it worked. */
std::string set_mode(Size size, int mode, bool exact);
/** Turns VSync on or off and returns false when the renderer refuses. */
[[nodiscard]] bool set_vsync(bool enabled);
/** Copies a finished frame into the streaming texture, growing it when the size changed. */
void upload(const uint32_t *pixels, Size size);
/** Draws the uploaded frame into dest, through a scaled target when target has an area. */
void draw_frame(Rect dest, Size target, bool linear, uint8_t brightness);
/** Shows what was drawn since the last present. */
void present();

/** The window and device events the menus and the pad layer consume. */
enum class EventType {
    Other,
    Quit,
    Focus,
    Blur,
    Leave,
    Resize,
    KeyDown,
    KeyUp,
    Motion,
    MouseDown,
    MouseUp,
    Wheel,
    Devices,
    Remap,
    Button,
    Axis,
    Timeout
};
/** One event with the fields its type uses and zero in the rest. */
struct Event {
    EventType type{};
    int code{}, value{}, x{}, y{}, dx{}, dy{};
    bool repeat{};
};
/** Takes the next event. With wait, an idle menu returns a Timeout event after one guest field so
 *  it redraws on the same cadence as the Android menu. False means the event queue failed. */
[[nodiscard]] bool next_event(Event &event, bool wait);
/** Shows or hides the host mouse cursor. */
void cursor(bool visible);
/** Captures the mouse for look input or releases it. */
void relative_mouse(bool enabled);
/** What the menus show about one connected gamepad. */
struct PadInfo {
    int id;
    PadType type;
    std::string guid, name;
};
/** The buttons held and the six axes of one gamepad. */
struct PadState {
    uint32_t buttons;
    std::array<int16_t, 6> axes;
};
/** Counts the gamepads that are open. */
int pad_count();
/** Describes the gamepad at a one based index, empty fields for an index out of range. */
PadInfo pad_info(int index);
/** Reads the gamepad at a one based index, all zero for an index out of range. */
PadState pad_state(int index);
/** Rumbles a gamepad for a short pulse and returns false when it cannot. */
bool rumble(int index, uint16_t low, uint16_t high);
#endif
} // namespace dfs::sys
