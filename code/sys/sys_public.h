// SPDX-License-Identifier: GPL-3.0-or-later
/** The public face of the host adapter: clock, files, audio, display geometry and events. */
#pragma once
#ifdef __ANDROID__
struct ANativeWindow;
#endif
#include "sys_clouds.h"
#include "sys_motech.h"
extern "C" {
#include <motech/frame_limit.h>
extern "C" {
#include <motech/orientation.h>
}
}
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace dfs::sys {
/** Reads the host monotonic clock so every wait and frame cap shares one time base, in nanoseconds.
 */
uint64_t monotonic_ns();
/** Runs entry on a thread with a stack of stack_bytes so the guest gets the stack it was built for.
 */
int run(size_t stack_bytes, const std::function<int()> &entry);
/** Tells whether the processor has every instruction the game is built with. On x86 that is SSE4.2
 *  with POPCNT, which the physics engine uses. */
bool processor_ready();
/** The words for a player whose processor cannot run the game. */
inline constexpr const char *kProcessorRefusal =
    "This computer cannot run DutyFree2000. Its processor lacks SSE4.2, which the game needs. "
    "Processors made since about 2011 have it.";
/** Applies the host hints that keep a slow device responsive and returns the hint count applied. */
int apply_low_end_env_hints();
/** How a file read ended, so a missing file is told apart from a broken one. */
enum class Read { ok, missing, error };
/** Loads a whole file into out and leaves out untouched unless the read succeeded. */
Read read_file(const std::filesystem::path &path, std::string &out);
/** Replaces a file so a reader sees the old bytes or the new ones and never a torn mix. */
[[nodiscard]] bool write_atomic(const std::filesystem::path &path, std::string_view bytes);
/** Writes a file in place inside a folder that is already there. False when the host refuses. */
[[nodiscard]] bool write_file(const std::filesystem::path &path, std::string_view bytes);
/** Finds the folder holding the running program, empty when the host does not expose one. */
std::filesystem::path executable_dir();
/** Returns base_dir when the install is portable, so settings travel with it, else empty. */
std::filesystem::path resolve_portable_dir(const std::filesystem::path &base_dir);
/** Picks the settings folder: the portable install when there is one, else the system folder. */
std::filesystem::path resolve_preferences_dir(const std::filesystem::path &exe_dir,
                                              const std::filesystem::path &system_dir);

/** Asks for host audio that pulls stereo 16 bit frames from pull, and false when no device plays it
 *  yet. The request stays until audio_close, so a device that comes later or that the player picks
 *  takes it up. */
[[nodiscard]] bool audio_open(int rate, void (*pull)(int16_t *, size_t));
/** Brings an output back that the system took away, where no event tells of a new one, and answers
 *  whether one plays now. The game calls it at every tick. */
[[nodiscard]] bool audio_poll();
/** Stops host audio and forgets the pull function. Safe to call when audio never opened. */
void audio_close();
/** The output backend of this platform for the MoTech audio options. */
const MoTechAudioOutputApi &audio_output();
/** How the output is open, or how the next open makes it. The device key lives until the next
 *  change. */
MoTechAudioOutputConfig audio_opened();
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
/** The shape of the original 4 by 3 picture, which an aspect scale of one stands for. */
inline constexpr float kBaseAspect = 4.0f / 3.0f;
/** The brightness factor that leaves the picture as it is. */
inline constexpr uint8_t kBrightnessFull = 255;
/** How many stick axes a presenter reports back. */
inline constexpr size_t kNativeStickAxes = 4;
/** The value a stick axis reports at rest, halfway through its byte range. */
inline constexpr int kNativeStickCenter = 128;
/** How many axes one gamepad reports. */
inline constexpr size_t kPadAxisCount = 6;
/** Places the displayed frame in an output, as the largest area centered in it that keeps a shape
 *  the game draws: 4 by 3, or with widescreen no narrower than 16 by 9 and no wider than 32 by 9.
 */
Rect fit_output(Size output, bool widescreen);
/** The part of a screen that one view of a split screen gets, for any number of views. The views
 *  stand in rows and take the shape nearest to the whole screen, so two share it as an upper and a
 *  lower half and four as quarters. Neighbors share an edge. A view past the count gets a place
 * that the last row leaves empty. Throws when there is none and for more views than the screen has
 * room for. */
Rect split_view(Size screen, uint32_t views, uint32_t view);
/** A size turned by quarter turns: an odd turn swaps width and height. */
Size turned_size(Size size, uint32_t turns);
/** Keeps the turn of the picture in force, which the window size and the pointer follow. */
void set_screen_turns(uint32_t turns);
/** The turn set_screen_turns keeps, zero at start. */
uint32_t screen_turns();
/** Tells how much wider than the original 4 by 3 the picture is shown, so the game can widen its
 *  horizontal view and the stretched frame keeps true shapes. One with Widescreen off. */
float view_aspect_scale(Size output, bool widescreen);
/** The Render Scale value that follows the height of the window. */
inline constexpr int kRenderScaleAutomatic = 0;
/** The lowest Render Scale in percent. The device sets the highest, by the largest target it takes.
 */
inline constexpr int kRenderScaleMinPercent = 25;
/** The Render Scale that draws the frame at its own size. */
inline constexpr int kRenderScaleNativePercent = 100;
/** Whether the processor draws the game, as DF_VIDEO of the build says. The automatic Render Scale
 *  is then the frame at its own size, since every pixel costs processor time. */
#ifdef DF_VIDEO_SOFTWARE
inline constexpr bool kSoftwareVideo = true;
#else
inline constexpr bool kSoftwareVideo = false;
#endif
/** The size of a target over its size in GS pixels, as an exact fraction. Every place in a target
 *  comes from the one rule of edge, so two neighbors meet without a gap and without an overlap. */
struct Scale {
    int num = 1, den = 1;
    bool operator==(const Scale &) const = default;
    /** Finds the first target pixel whose center lies at or behind an edge between two GS pixels.
     */
    constexpr int64_t edge(int gs) const {
        return (int64_t{2} * gs * num + den - 1) / (int64_t{2} * den);
    }
    /** Finds the target pixel under the center of a GS pixel. */
    constexpr int64_t center(int gs) const {
        return (int64_t{2} * gs + 1) * num / (int64_t{2} * den);
    }
    /** Finds the GS pixel that owns a target pixel, the one between whose edges it lies. */
    constexpr int64_t owner(int pixel) const {
        return (int64_t{2} * pixel + 1) * den / (int64_t{2} * num);
    }
    /** Says whether a target has more than so many pixels for a GS pixel. */
    constexpr bool above(int times) const {
        return num > int64_t{times} * den;
    }
    /** The scale as a number, for vertices. */
    constexpr float factor() const {
        return static_cast<float>(num) / static_cast<float>(den);
    }
};
/** Turns a percent into a scale. */
constexpr Scale percent_scale(int percent) {
    return {percent, kRenderScaleNativePercent};
}
/** Lowers a scale until the longer side of a size fits a limit in pixels. */
constexpr Scale fit_scale(Scale wanted, Size gs, int limit) {
    const int longest = gs.w > gs.h ? gs.w : gs.h;
    return wanted.edge(longest) <= limit ? wanted : Scale{limit, longest};
}
/** The smoke the host draws over the whole output on the menus. */
enum class Backdrop : uint8_t {
    None,   /**< The picture alone, on black. */
    Behind, /**< The smoke around the 4 by 3 menu picture of the guest, which draws its own. */
    Alone,  /**< The smoke with only the overlay on it, for a menu of the host. */
    Around  /**< The smoke around the whole picture, where it stands as without smoke. */
};
/** How the host puts a frame on screen. Scaling, filtering and brightness happen on the GPU, not in
 *  the pixels. */
struct Presentation {
    bool widescreen = true;               /**< Fit 16 to 32 by 9, or else 4 by 3. */
    bool linear = false;                  /**< Filter the frame instead of sampling. */
    uint8_t brightness = kBrightnessFull; /**< Shader factor, full leaves it as is. */
    bool operator==(const Presentation &) const = default;
    uint32_t crt = 0;       /**< The MoTechCrtMode of the show. */
    uint32_t oled_care = 0; /**< The MoTechOledCareMode of the show. */
    Backdrop backdrop = Backdrop::None;
    CloudPhase clouds_at{};            /**< Where the waves of the smoke stand. */
    const CloudPair *clouds = nullptr; /**< The layers of the disc, or null for made smoke. */
    uint32_t turns = 0;                /**< Quarter turns clockwise of the picture on the glass. */
};
/** What a presenter reports back after each frame: the pad as the game reads it and the window. */
struct NativeInput {
    uint16_t buttons{}; /**< PS2 pad buttons held, one bit each. */
    std::array<int, kNativeStickAxes> axes{
        kNativeStickCenter, kNativeStickCenter, kNativeStickCenter,
        kNativeStickCenter}; /**< Stick axes, centered at rest. */
    Size output{0, 0};       /**< The window in pixels, zero when not known. */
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
/** The window changed its size or asks to be drawn, as after a turn of the phone. The last frame is
 *  shown again at the new size, also while the game hands over none. */
void android_resized();
/** Stores the refresh rate of the display, which the activity reads from the system. */
void android_refresh(uint32_t refresh_mhz);
/** Stores the pad state the next presented frame reports to the game. */
void android_input(NativeInput input);
/** Stores how the activity is asked for an ActivityInfo screen orientation. */
void android_orientation_host(std::function<bool(int)> request);
/** Asks the activity for a screen orientation. False without an activity or when it refuses. */
bool android_request_orientation(int request);
/** Silences host audio while the activity is in the background. */
void audio_suspend();
/** Starts host audio again after audio_suspend. */
void audio_resume();
#endif
/** Finds the folder that holds settings and saves, empty when the host has none. */
std::filesystem::path preferences();
/** The refresh rate of the active display in millihertz, zero when the host does not report one.
 */
uint32_t display_refresh_mhz();
/** The modes of the active display, empty when the host does not list them. */
std::vector<MoTechDisplayMode> display_modes();
/** The window state the options menu reads: size in pixels, fullscreen mode and VSync. */
struct Display {
    Size size;
    int mode;
    bool vsync;
};
#ifdef TS_WITH_SDL
/** Creates the window and its GL context, and fails fast when the host refuses either. */
void open_window(Size size);
/** Says whether the window exists yet. */
bool window_open();
/** Reads the window size in screen units, which can differ from the render output. */
Size window_size();
/** Reads the drawable size, the fullscreen mode and VSync as the window has them now. */
Display display();
/** Remembers the window state so restore_display can undo a mode change. */
void save_display();
/** Puts the window back to the state save_display remembered, if it remembered one. */
void restore_display();
/** Applies a size and fullscreen mode and returns the error text, empty when it worked. */
std::string set_mode(Size size, int mode, bool exact);
/** Turns VSync on or off and returns false when the driver refuses. */
[[nodiscard]] bool set_vsync(bool enabled);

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
    Sensor,
    Timeout,
    /** A finger on a touch screen. The support screen alone takes it, and no other menu does. */
    TouchDown,
    TouchUp,
    TouchCancel,
    /** Typed text, which arrives only while text_input is on. */
    Text
};
/** One event with the fields its type uses and zero in the rest. */
struct Event {
    EventType type{};
    int code{}, value{}, x{}, y{}; /**< A touch holds its finger in code. */
    /** Mouse travel in raw counts, wheel clicks, or a touch as fractions of the window. */
    float dx{}, dy{};
    bool repeat{};
    MoTechSensorEvent reading{}; /**< One reading of a motion sensor. */
    std::string text{};          /**< The UTF-8 text of a Text event. */
};
/** Takes the next event. With wait, an idle menu returns a Timeout event after one guest field so
 *  it redraws on the same cadence as the Android menu. False means the event queue failed. */
[[nodiscard]] bool next_event(Event &event, bool wait);
/** Shows or hides the host mouse cursor. */
void cursor(bool visible);
/** Captures the mouse for look input or releases it. */
void relative_mouse(bool enabled);
/** Starts or stops the Text events of typed characters. Throws when the host refuses. */
void text_input(bool enabled);
/** What the menus show about one connected gamepad. */
struct PadInfo {
    int id;
    MoTechPromptFamily family; /**< Whose button caps the prompts show. */
    std::string name;
};
/** The buttons held and the six axes of one gamepad. */
struct PadState {
    uint32_t buttons;
    std::array<int16_t, kPadAxisCount> axes;
};
/** Counts the gamepads that are open. */
int pad_count();
/** Describes the gamepad at a one based index, empty fields for an index out of range. */
PadInfo pad_info(int index);
/** The number that names the gamepad at a one based index in its motion readings, zero for an index
 *  out of range. */
uint32_t pad_id(int index);
/** Starts or stops the gyro of a gamepad, and its accelerometer when it has one. Answers
 *  MOTECH_ERR_NOT_FOUND without the gamepad and MOTECH_ERR_UNSUPPORTED without a gyro. */
int pad_sensors(uint32_t id, bool enabled);
/** Reads the gamepad at a one based index, all zero for an index out of range. */
PadState pad_state(int index);
/** Rumbles a gamepad for a short pulse and returns false when it cannot. */
bool rumble(int index, uint16_t low, uint16_t high);
#endif
} // namespace dfs::sys
