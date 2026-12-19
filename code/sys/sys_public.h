// SPDX-License-Identifier: GPL-3.0-or-later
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
uint64_t monotonic_ns();
int run(size_t stack_bytes, const std::function<int()> &entry);
int apply_low_end_env_hints();
enum class Read { ok, missing, error };
Read read_file(const std::filesystem::path &path, std::string &out);
bool write_atomic(const std::filesystem::path &path, std::string_view bytes);
std::filesystem::path executable_dir();
std::filesystem::path resolve_portable_dir(const std::filesystem::path &base_dir);
std::filesystem::path resolve_preferences_dir(const std::filesystem::path &exe_dir,
                                              const std::filesystem::path &system_dir);

bool audio_open(int rate, void (*pull)(int16_t *, size_t));
void audio_close();
std::string key_name(int code);

struct Size {
    int w, h;
};
struct Rect {
    int x, y, w, h;
};
struct OverlayFrame;
// Where the displayed frame goes in an output: the whole output, or the largest 16 by 9 area
// centered in it.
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
// How much wider than the original 4 by 3 the picture is shown: one with Widescreen off, otherwise
// the aspect of the placed area over 4 by 3. The game widens its horizontal view by this much, so
// the stretched frame keeps true shapes.
inline float view_aspect_scale(Size output, bool widescreen) {
    const Rect dest = fit_output(output, widescreen);
    if (!widescreen || dest.w <= 0 || dest.h <= 0)
        return 1.0f;
    const float scale = float(dest.w) * 3.0f / (float(dest.h) * 4.0f);
    return scale > 1.0f ? scale : 1.0f;
}
// How the host puts a frame on screen. Scaling, filtering and brightness happen on the GPU, not in
// the pixels.
struct Presentation {
    bool widescreen = false;
    bool linear = false;
    uint8_t brightness = 255;
    bool operator==(const Presentation &) const = default;
};
#ifdef __ANDROID__
struct NativeInput {
    uint16_t buttons{};
    std::array<int, 4> axes{128, 128, 128, 128};
    Size output{0, 0}; // the window in pixels, zero when not known yet
};
// Hands the frame to the presenter thread, which uploads it as a GLES texture. A menu or counter
// overlay goes with it as native quads, drawn by the presenter over the placed frame with cached GL
// textures. Returns the latest input.
NativeInput native_frame(const uint32_t *pixels, Size size, Presentation presentation,
                         const OverlayFrame *overlay = nullptr);
std::filesystem::path preferences();
void audio_suspend();
void audio_resume();
void android_paused(bool paused);
uint64_t android_wait_resumed();
void android_preferences(std::filesystem::path directory);
void android_surface(ANativeWindow *window);
void android_input(NativeInput input);
#endif
struct Display {
    Size size;
    int mode;
    bool vsync;
};
enum class PadType { Unknown, Xbox, Switch, PS4, PS5, PS3 };
inline bool button_labels() {
    return true;
}
#ifdef TS_WITH_SDL
// Draws the native UI overlay over the displayed frame on the GPU, quads in the design space of the
// frame placed over the whole output. Textures upload once per key and stay cached. False when no
// GPU device is open, and then no pixels are touched.
bool draw_overlay(const OverlayFrame &frame);
void open_window(Size size);
bool window_open();
Size window_size();
Display display();
std::filesystem::path preferences();
bool supports_targets();
void save_display();
void restore_display();
std::string set_mode(Size size, int mode, bool exact);
bool set_vsync(bool enabled);
void upload(const uint32_t *pixels, Size size);
void draw_frame(Rect dest, Size target, bool linear, uint8_t brightness);
void present();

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
struct Event {
    EventType type{};
    int code{}, value{}, x{}, y{}, dx{}, dy{};
    bool repeat{};
};
// With wait, an idle menu returns a Timeout event after one guest field (sys_time) so it redraws on
// the same cadence as the Android menu. False means the event queue failed.
bool next_event(Event &event, bool wait);
void cursor(bool visible);
void relative_mouse(bool enabled);
struct PadInfo {
    int id;
    PadType type;
    std::string guid, name;
};
struct PadState {
    uint32_t buttons;
    std::array<int16_t, 6> axes;
};
int pad_count();
PadInfo pad_info(int index);
PadState pad_state(int index);
bool rumble(int index, uint16_t low, uint16_t high);
#endif
} // namespace dfs::sys
