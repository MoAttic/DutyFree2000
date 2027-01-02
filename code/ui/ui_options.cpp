// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui_options.h"
#include "client/snd_public.h"
#include "sys/sys_display_modes.h"
#include "sys/sys_public.h"
#include "sys/sys_time.h"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>

/** Largest value of a whole number setting. */
static constexpr int kMaxInt = std::numeric_limits<int>::max();
/** Largest count of fields or captures a diagnostics row may ask for. */
static constexpr int kMaxFields = 1000000;
/** The step of the Render Scale row, and the largest percent of whole steps that a number holds. */
static constexpr int kRenderScaleStep = 25;
static constexpr int kRenderScaleLast = kMaxInt - kMaxInt % kRenderScaleStep;
/** Turns a menu index that is never negative into an array subscript. */
static constexpr size_t ix(int index) {
    return static_cast<size_t>(index);
}
/** How many players the assignment rows cover: every seat of the options. */
static int player_count(const TsOptions &options) {
    return static_cast<int>(options.devices.size());
}
/** How many bindable actions the action row cycles through. */
static constexpr int kActionCount = static_cast<int>(kBindableActions);
/** The rumble strength the identify row uses to show which device is which. */
static constexpr int kIdentifyRumblePercent = 100;
/** The message when a vibration test has no device to run on. */
static constexpr const char *kNoVibration = "Vibration is unavailable";
/** Why a player assignment cannot change during a match. */
static constexpr const char *kMainMenuOnly = "Change this from the main menu";
/** The seconds a corpse lies by default. */
static constexpr int kCorpseFadeDefault = 600;
/** The number an endless setting keeps room for beside its arrows. */
static constexpr int kWideNumber = 9999;
/** A full slider, in percent. */
static constexpr int kFull = 100;
/** The limits of the two gyro scales that MoTech takes, in percent, and the step of the first. */
static constexpr int kGyroSensitivityMin = static_cast<int>(MOTECH_GYRO_SENSITIVITY_MIN * kFull);
static constexpr int kGyroSensitivityMax = static_cast<int>(MOTECH_GYRO_SENSITIVITY_MAX * kFull);
static constexpr int kGyroSensitivityStep = 25;
static constexpr int kGyroVerticalMin = static_cast<int>(MOTECH_GYRO_VERTICAL_MIN * kFull);
static constexpr int kGyroVerticalMax = static_cast<int>(MOTECH_GYRO_VERTICAL_MAX * kFull);
/** How many modes and spaces the Gyro page names, which is every one of MoTech. */
static constexpr int kGyroModes = 5, kGyroSpaces = 2;
static_assert(MOTECH_GYRO_MODE_COUNT == kGyroModes && MOTECH_GYRO_SPACE_COUNT == kGyroSpaces);
/** The value a setting shows while the program picks for itself. */
static constexpr const char *kAutoText = "Auto";
/** The Screen Orientation of a device that has saved none. */
static int default_orientation() {
#ifdef __ANDROID__
    return static_cast<int>(motech_orientation_default(MOTECH_ORIENTATION_ANDROID));
#else
    return static_cast<int>(motech_orientation_default(MOTECH_ORIENTATION_PC));
#endif
}

/** The Screen Orientation choices in the words and order of MoTech. */
static std::vector<const char *> orientation_labels() {
    std::vector<const char *> labels;
    for (uint32_t value = 0; value < MOTECH_ORIENTATION_COUNT; ++value) {
        labels.push_back(motech_orientation_label(static_cast<MoTechOrientation>(value)));
    }
    return labels;
}

/** See the header: the MoTech choices of the monitor as setting values. */
std::vector<int> frame_limit_stops(const MonitorModes &monitor, int base_version) {
    const uint32_t console = base_version == kPalBaseVersion ? kPalConsoleHz : kNtscConsoleHz;
    std::vector<MoTechFrameLimit> choices(monitor.modes.size() + MOTECH_DISPLAY_MODE_LIMITS_EXTRA);
    size_t count = 0;
    const MoTechDisplayMonitor detected{monitor.modes.data(), monitor.modes.size(),
                                        monitor.current_mhz, console};
    if (motech_display_mode_frame_limits(&detected, choices.data(), choices.size(), &count) !=
        MOTECH_OK) {
        throw std::logic_error("Cannot list the Frame Limit choices");
    }
    std::vector<int> stops;
    for (size_t at = 0; at < count; ++at) {
        stops.push_back(frame_limit_value(choices[at]));
    }
    return stops;
}

/** See the header: Auto and each size of the monitor that a value holds. */
std::vector<int> resolution_stops(const MonitorModes &monitor) {
    std::vector<int> stops{dfs::sys::kResolutionAuto};
    if (monitor.modes.empty()) {
        return stops;
    }
    std::vector<MoTechDisplaySize> sizes(monitor.modes.size());
    size_t count = 0;
    if (motech_display_mode_sizes(monitor.modes.data(), monitor.modes.size(), sizes.data(),
                                  sizes.size(), &count) != MOTECH_OK) {
        throw std::logic_error("Cannot list the sizes of the display");
    }
    for (size_t at = 0; at < count; ++at) {
        const auto [width, height] = sizes[at];
        if (width <= dfs::sys::kResolutionWidthMax && height <= dfs::sys::kResolutionHeightMax) {
            stops.push_back(dfs::sys::resolution_value({int(width), int(height)}));
        }
    }
    return stops;
}

/** See the header: every value between the two ends is a numeric cap. */
MoTechFrameLimit frame_limit_of(int value) {
    if (value == kFrameLimitAuto) {
        return {MOTECH_FRAME_LIMIT_AUTO, 0};
    }
    if (value == kFrameLimitUnlimited) {
        return {MOTECH_FRAME_LIMIT_UNLIMITED, 0};
    }
    return {MOTECH_FRAME_LIMIT_FIXED, static_cast<uint32_t>(value)};
}

/** See the header: the inverse of frame_limit_of. */
int frame_limit_value(MoTechFrameLimit limit) {
    if (limit.kind == MOTECH_FRAME_LIMIT_AUTO) {
        return kFrameLimitAuto;
    }
    return limit.kind == MOTECH_FRAME_LIMIT_UNLIMITED ? kFrameLimitUnlimited
                                                      : static_cast<int>(limit.hz);
}

#define RANGE(page, name, label, initial, min, max, step)                                          \
    {                                                                                              \
        Page::page, #name, label, &TsOptions::name, initial, min, max, step, {}                    \
    }
#define SLIDER(page, name, label, initial, min, max, step)                                         \
    {Page::page, #name, label, &TsOptions::name, initial, min, max, step, {}, false, true}
#define CHOICE(page, name, label, initial, ...)                                                    \
    {                                                                                              \
        Page::page, #name, label, &TsOptions::name, initial, 0,                                    \
            int(std::initializer_list<const char *>{__VA_ARGS__}.size()) - 1, 1, {                 \
            __VA_ARGS__                                                                            \
        }                                                                                          \
    }
#define TOGGLE(page, name, label, initial) CHOICE(page, name, label, initial, "Off", "On")
/** A toggle saved under a key that is not the name of its member. */
#define KEYED_TOGGLE(page, key, name, label, initial)                                              \
    {Page::page, key, label, &TsOptions::name, initial, 0, 1, 1, {"Off", "On"}}

/** Lists the settings of the Display and Graphics pages. */
static const std::vector<OptionsField> &video_fields() {
    static const std::vector<OptionsField> rows = {
        CHOICE(Display, display_mode, "Display mode", 0, "Windowed", "Borderless", "Fullscreen"),
        {Page::Display,
         "screen_size",
         "Resolution",
         &TsOptions::resolution,
         dfs::sys::kResolutionAuto,
         dfs::sys::kResolutionAuto,
         std::numeric_limits<int>::max(),
         0,
         {}},
        {Page::Display,
         "render_scale",
         "Render scale",
         &TsOptions::render_scale,
         dfs::sys::kRenderScaleAutomatic,
         dfs::sys::kRenderScaleAutomatic,
         kRenderScaleLast,
         kRenderScaleStep,
         {},
         true},
        {Page::Display,
         MOTECH_CVAR_R_SYNC,
         MOTECH_SYNC_ROW_LABEL,
         &TsOptions::sync,
         MOTECH_SYNC_OFF,
         MOTECH_SYNC_OFF,
         MOTECH_SYNC_COUNT - 1,
         1,
         {motech_sync_mode_label(MOTECH_SYNC_OFF), motech_sync_mode_label(MOTECH_SYNC_VSYNC),
          motech_sync_mode_label(MOTECH_SYNC_VRR)}},
        {Page::Display,
         MOTECH_CVAR_R_FRAMELIMIT,
         MOTECH_FRAME_LIMIT_ROW_LABEL,
         &TsOptions::frame_limit,
         kFrameLimitUnlimited,
         kFrameLimitAuto,
         kFrameLimitUnlimited,
         0,
         {}},
        SLIDER(Display, brightness, "Brightness", 100, 0, 100, 5),
        {Page::Display, MOTECH_ORIENTATION_CVAR, MOTECH_ORIENTATION_ROW_LABEL,
         &TsOptions::orientation, default_orientation(), 0, MOTECH_ORIENTATION_COUNT - 1, 1,
         orientation_labels()},
        CHOICE(Graphics, filter, "Texture filter", 2, "Three Point", "Bilinear", "Nearest"),
        CHOICE(Graphics, msaa, "MSAA", 0, "Off", "2x", "4x", "8x"),
        RANGE(Graphics, fov, "Field of view", 0, 0, 110, 5),
        CHOICE(Graphics, lighting_mode, "Lighting", MOTECH_LIGHT_BACKEND_AUTHENTIC, "Authentic",
               "Baked", "Dynamic"),
        TOGGLE(Graphics, shadows, "Shadows", 0),
        // The key is not the member name: every settings file holds the old key with Off, which
        // was its default and no choice of the player.
        KEYED_TOGGLE(Graphics, "widescreen_view", widescreen, "Widescreen", 1),
    };
    return rows;
}

/** Lists the settings of the HUD page. */
static const std::vector<OptionsField> &hud_fields() {
    static const std::vector<OptionsField> rows = {
        CHOICE(Hud, hud, "HUD layout", 0, "Corners", "Centre"),
        TOGGLE(Hud, fps, "FPS counter", 0),
        // The key is not the member name: older files hold a switch under it.
        {Page::Hud,
         "cursor_style",
         "Mouse cursor",
         &TsOptions::cursor,
         0,
         0,
         kCursorNone,
         1,
         {"Variant 1", "Variant 2", "Off"}},
        SLIDER(Hud, hud_safe_zone, "HUD safe zone", 0, 0, int(MOTECH_VIEWPORT_MAX_SAFE_PERCENT), 1),
        CHOICE(Hud, crt, "CRT lines", MOTECH_CRT_OFF, "Off", "On"),
        CHOICE(Hud, oled_care, "OLED care", MOTECH_OLED_CARE_OFF, "Off", "Gentle", "Strong"),
    };
    return rows;
}

/** Lists the settings of the pages of the Controls tab. */
static const std::vector<OptionsField> &control_fields() {
    static const std::vector<OptionsField> rows = {
        CHOICE(Players, automatic, "Assignment", 1, "Manual", "Automatic"),
        SLIDER(Gamepad, look_sensitivity, "Look sensitivity", 100, 25, 200, 5),
        TOGGLE(Gamepad, invert_look, "Invert look", 1),
        TOGGLE(Gamepad, auto_lookahead, "Auto lookahead", 0),
        CHOICE(Sticks, curve, "Look curve", 0, "Linear", "Precise", "Dynamic"),
        CHOICE(Sticks, stick_layout, "Stick layout", 0, "Default", "Southpaw"),
        SLIDER(Sticks, move_deadzone, "Move dead zone", 12, 0, 50, 1),
        SLIDER(Sticks, look_deadzone, "Look dead zone", 12, 0, 50, 1),
        CHOICE(Gyro, gyro_mode, "Gyro aim", MOTECH_GYRO_OFF, "Off", "Always On", "While Aiming",
               "Hold to Enable", "Hold to Pause"),
        SLIDER(Gyro, gyro_sensitivity, "Real world sensitivity", kFull, kGyroSensitivityMin,
               kGyroSensitivityMax, kGyroSensitivityStep),
        SLIDER(Gyro, gyro_vertical_ratio, "Vertical ratio", kFull, kGyroVerticalMin,
               kGyroVerticalMax, 5),
        TOGGLE(Gyro, gyro_invert_x, "Invert x", 0),
        TOGGLE(Gyro, gyro_invert_y, "Invert y", 0),
        CHOICE(Gyro, gyro_space, "Gyro space", MOTECH_GYRO_SPACE_PLAYER, "Player", "Local"),
        TOGGLE(Gamepad, rumble, "Rumble", 1),
        SLIDER(Gamepad, rumble_power, "Rumble power", 100, 0, 100, 5),
        SLIDER(Mouse, mouse_sensitivity, "Sensitivity", 100, 25, 200, 5),
        TOGGLE(Mouse, invert_y, "Invert y", 0),
        TOGGLE(Mouse, raw_input, "Raw input", 1),
        TOGGLE(Motion, acceleration, "Acceleration", 0),
        SLIDER(Motion, accel_strength, "Accel strength", 50, 0, 100, 5),
        SLIDER(Motion, smoothing, "Smoothing", 0, 0, 100, 5),
        SLIDER(Mouse, vertical_ratio, "Vertical ratio", 100, 25, 200, 5),
        CHOICE(Keyboard, walk_mode, "Walk mode", 0, "Hold", "Toggle"),
        CHOICE(Keyboard, weapon_wheel, "Weapon wheel", 0, "Off", "Hold", "Toggle"),
        TOGGLE(Keyboard, number_keys, "Number keys", 0),
    };
    return rows;
}

/** Lists the settings of the pages of the Game and Cheats tabs. */
static const std::vector<OptionsField> &game_fields() {
    static const std::vector<OptionsField> rows = {
        TOGGLE(Edition, skip_intro, "Skip intro", 0),
        CHOICE(Edition, base_version, "Base version", 0, "us-2.0", "us-1.1", "eu"),
        CHOICE(Edition, language, "Language", 0, "English", "French", "German", "Spanish",
               "Italian"),
        CHOICE(Edition, mod_pack, "Mod pack", 0, "None"),
        TOGGLE(Cards, memory_card_1, "Memory card slot 1", 1),
        TOGGLE(Cards, memory_card_2, "Memory card slot 2", 0),
        TOGGLE(Edition, enhanced_menus, "Enhanced menus", 0),
        {Page::Bodies, "g_ragdoll", "Ragdolls", &TsOptions::ragdoll, 1, 0, 1, 1, {"Off", "On"}},
        {Page::Bodies,
         "g_corpsefade",
         "Corpse fade",
         &TsOptions::corpse_fade,
         kCorpseFadeDefault,
         kCorpseNeverFades,
         kCorpseFadeMax,
         0,
         {},
         false,
         false,
         {kCorpseNeverFades, 0, 30, 60, 300, kCorpseFadeDefault, 1800, 3600}},
        TOGGLE(Unlocks, cheats, "Enable cheats", 0),
        TOGGLE(Unlocks, unlocks, "Enable unlocks", 0),
    };
    return rows;
}

/** Lists the settings of the pages of the Developer tab. */
static const std::vector<OptionsField> &diagnostics_fields() {
    static const std::vector<OptionsField> rows = {
        TOGGLE(Runtime, diag_developer, "Developer mode", 0),
        TOGGLE(Runtime, diag_realtime, "Realtime clock", 1),
        TOGGLE(Runtime, diag_headless, "Headless", 0),
        RANGE(Capture, diag_telemetry_fields, "Telemetry fields", 0, 0, kMaxFields, 100),
        RANGE(Capture, diag_capture_every, "Capture every", 60, 0, kMaxFields, 15),
        RANGE(Capture, diag_capture_max, "Capture max", 40, 0, kMaxFields, 10),
        TOGGLE(Logs, diag_gs_display_log, "GS display log", 0),
        TOGGLE(Logs, diag_cd_log, "CD log", 0),
        TOGGLE(Logs, diag_rpc_log, "RPC log", 0),
        TOGGLE(Logs, diag_sound_log, "Sound log", 0),
        TOGGLE(Logs, diag_pad_debug, "Pad debug", 0),
        TOGGLE(Logs, diag_audio_stats, "Audio stats", 0),
        TOGGLE(Runtime, diag_vu1_interpret_only, "VU1 interpreter only", 0),
        RANGE(Runtime, diag_checkpoint_limit, "Checkpoint limit", 0, 0, kMaxInt, 1000000),
        TOGGLE(Runtime, diag_native_promote, "Native promotion", 1),
    };
    return rows;
}
#undef KEYED_TOGGLE
#undef TOGGLE
#undef CHOICE
#undef SLIDER
#undef RANGE

/** Lists every numeric and choice setting once, so the menu and the cvars cannot drift. */
const std::vector<OptionsField> &options_fields() {
    static const std::vector<OptionsField> fields = [] {
        std::vector<OptionsField> all;
        for (const auto *group : {&video_fields(), &hud_fields(), &control_fields(), &game_fields(),
                                  &diagnostics_fields()}) {
            all.insert(all.end(), group->begin(), group->end());
        }
        return all;
    }();
    return fields;
}

/** Lists the text settings that only the console and the settings file can change. */
const std::vector<OptionsText> &options_texts() {
    static const std::vector<OptionsText> texts = {
        {"g_rngSeed", &TsOptions::rng_seed},
        {"diag_capture_dir", &TsOptions::diag_capture_dir},
        {"diag_gs_log", &TsOptions::diag_gs_log},
        {"diag_call_trace", &TsOptions::diag_call_trace},
        {"diag_audio_dump", &TsOptions::diag_audio_dump},
        {"diag_vu1_capture_dir", &TsOptions::diag_vu1_capture_dir},
        {"diag_region", &TsOptions::diag_region},
        {"diag_pad_profile", &TsOptions::diag_pad_profile},
        {"diag_memory_card_dir", &TsOptions::diag_memory_card_dir},
        {"diag_oracle_functions", &TsOptions::diag_oracle_functions},
        {"diag_oracle_record", &TsOptions::diag_oracle_record},
    };
    return texts;
}

/** Copies the developer switches into the shape the kernel and the shims read. */
dfs::sys::Diagnostics diagnostics_of(const TsOptions &options) {
    dfs::sys::Diagnostics out;
    out.realtime = options.diag_realtime != 0;
    out.headless = options.diag_headless != 0;
    out.telemetry_fields = static_cast<uint32_t>(options.diag_telemetry_fields);
    out.capture_dir = options.diag_capture_dir;
    out.capture_every = static_cast<uint32_t>(options.diag_capture_every);
    out.capture_max = static_cast<uint32_t>(options.diag_capture_max);
    out.gs_log = options.diag_gs_log;
    out.call_trace = options.diag_call_trace;
    out.audio_dump = options.diag_audio_dump;
    out.gs_display_log = options.diag_gs_display_log != 0;
    out.cd_log = options.diag_cd_log != 0;
    out.rpc_log = options.diag_rpc_log != 0;
    out.sound_log = options.diag_sound_log != 0;
    out.pad_debug = options.diag_pad_debug != 0;
    out.audio_stats = options.diag_audio_stats != 0;
    out.vu1_interpret_only = options.diag_vu1_interpret_only != 0;
    out.vu1_capture_dir = options.diag_vu1_capture_dir;
    out.region = options.diag_region;
    out.pad_profile = options.diag_pad_profile;
    out.memory_card_dir = options.diag_memory_card_dir;
    out.oracle_functions = options.diag_oracle_functions;
    out.oracle_record = options.diag_oracle_record;
    out.checkpoint_limit = static_cast<uint64_t>(options.diag_checkpoint_limit);
    out.native_promote = options.diag_native_promote != 0;
    return out;
}

/** Names the bindable actions in the order the binding table stores them. */
const std::array<const char *, kBindableActions> &options_actions() {
    static const std::array<const char *, kBindableActions> names = {
        "Select", "L3", "R3", "Start",    "Up",     "Right", "Down",   "Left", "L2",
        "R2",     "L1", "R1", "Triangle", "Circle", "Cross", "Square", "Gyro"};
    return names;
}

/** Starts every setting at the initial value its table row names. */
TsOptions::TsOptions() {
    for (const auto &field : options_fields()) {
        this->*field.member = field.initial;
    }
    for (auto &scheme : bindings) {
        for (auto &action : scheme) {
            action[0] = default_binding;
        }
    }
}

/** Gives the name of a tab, or of a page as its tab lists it, indexed by the page value. */
static const char *page_name(Page page) {
    static constexpr const char *names[] = {
        "VIDEO",        "SOUND",  "CONTROLS", "GAME",         "CHEATS",   "DEVELOPER", "Display",
        "Graphics",     "HUD",    "Volume",   "Output",       "Players",  "Ports",     "Gamepad",
        "Sticks",       "Gyro",   "Mouse",    "Mouse motion", "Keyboard", "Buttons",   "Edition",
        "Memory cards", "Bodies", "Cheats",   "Runtime",      "Capture",  "Logs"};
    static_assert(std::size(names) == static_cast<size_t>(Page::Logs) + 1);
    return names[static_cast<int>(page)];
}

/** Throws when MoTech refuses a call, which is a mistake of this file. */
static void moved(int status) {
    if (status != MOTECH_OK) {
        throw std::logic_error(std::string("A MoTech call of the menu was refused: ") +
                               motech_status_name(status));
    }
}

/** The id of a page on the transition stack. The tabs share the lowest one. */
static constexpr uint32_t stack_id(Page page) {
    return page <= Page::Developer ? 1 : static_cast<uint32_t>(page) + 1;
}

/** Names the tab, which a page of settings keeps above it. */
std::string OptionsMenu::title() const {
    return page_name(path_.front().page);
}

/** Asks what the zoombox on screen asks. */
std::string OptionsMenu::question() const {
    switch (box_) {
    case OptionsBox::Reset:
        return "Reset to PS2 fidelity?";
    case OptionsBox::Picture:
        return "Keep this picture? " + std::to_string(static_cast<int>(std::ceil(countdown_)));
    case OptionsBox::None:
        break;
    }
    return {};
}

/** Appends one row with its label, its value text, its action and its flags. */
void OptionsMenu::add(std::vector<Row> &rows, std::string label, std::string value,
                      std::function<void(int)> action, RowFlags flags) {
    rows.push_back({{std::move(label), std::move(value), flags.enabled, flags.adjustable, -1,
                     flags.enabled ? "" : flags.why},
                    std::move(action)});
}

/** Finds the device a player uses: the chosen one, or the automatic pick in player order. */
int OptionsMenu::assigned_device(const TsOptions &options, int player) const {
    if (!options.automatic) {
        return options.devices[ix(player)];
    }
    if (player == 0 && devices_.size() == 1) {
        return 0;
    }
    return player + 1;
}

/** Names the device at an index of the plugged list, or Unassigned when there is none. */
std::string OptionsMenu::device_name(int device) const {
    return device >= 0 && size_t(device) < devices_.size() ? devices_[ix(device)] : "Unassigned";
}

namespace {
/** The pages of a tab, in menu order. */
std::span<const Page> pages_of(Page tab) {
    using enum Page;
    static constexpr std::array video = {Display, Graphics, Hud};
    static constexpr std::array sound = {Volume, Output};
    static constexpr std::array controls = {Players, Ports,  Gamepad,  Sticks, Gyro,
                                            Mouse,   Motion, Keyboard, Buttons};
    static constexpr std::array game = {Edition, Cards, Bodies};
    static constexpr std::array cheats = {Unlocks};
    static constexpr std::array developer = {Runtime, Page::Capture, Logs};
    static constexpr std::array<std::span<const Page>, 6> tabs = {video, sound,  controls,
                                                                  game,  cheats, developer};
    const auto at = static_cast<size_t>(tab);
    return at < tabs.size() ? tabs[at] : std::span<const Page>{};
}

/** True for an option of the Volume page. The Output page lists the others. */
bool sets_volume(std::string_view id) {
    static constexpr std::array<std::string_view, 5> ids = {
        kMusicSwitchCvar, MOTECH_CVAR_S_MUSICVOLUME, kSoundSwitchCvar, MOTECH_CVAR_S_SFXVOLUME,
        MOTECH_CVAR_S_VOICEVOLUME};
    return std::ranges::find(ids, id) != ids.end();
}
} // namespace

/** Lists the pages of the current tab as rows. */
void OptionsMenu::add_links(std::vector<Row> &rows) {
    for (const Page child : pages_of(page())) {
        add(rows, std::string(page_name(child)) + "...", "", [this, child](int) { enter(child); });
    }
}

/** Says why a table field cannot change now, or nothing when it can. */
const char *OptionsMenu::blocked_reason(const OptionsField &field) const {
    if (field.page == Page::Players && context_ != OptionsContext::Main) {
        return kMainMenuOnly;
    }
    if (field.min == field.max) {
        return "There is nothing else to choose";
    }
    return "";
}

/** The value one press leads to. A bar or an endless setting stops at its ends, others wrap. */
static int pressed_value(const OptionsField &field, int current, int direction) {
    if (!field.stops.empty()) {
        const auto &stops = field.stops;
        if (direction > 0) {
            const auto next = std::upper_bound(stops.begin(), stops.end(), current);
            return next == stops.end() ? stops.front() : *next;
        }
        const auto next = std::lower_bound(stops.begin(), stops.end(), current);
        return next == stops.begin() ? stops.back() : *std::prev(next);
    }
    const int64_t next = int64_t{current} + int64_t{direction} * field.step;
    const bool stops = field.endless || field.slider;
    if (next > field.max) {
        return stops ? field.max : field.min;
    }
    if (next < field.min) {
        return stops ? field.min : field.max;
    }
    return static_cast<int>(next);
}

/** The text a row shows for the value of a field. */
static std::string value_text(const OptionsField &field, int current) {
    if (field.member == &TsOptions::fov && current == 0) {
        return "Original";
    }
    if (field.member == &TsOptions::render_scale && current == dfs::sys::kRenderScaleAutomatic) {
        return kAutoText;
    }
    if (field.member == &TsOptions::frame_limit) {
        char label[MOTECH_FRAME_LIMIT_TEXT_MAX] = {};
        moved(motech_frame_limit_label(frame_limit_of(current), label, sizeof(label)));
        return label;
    }
    if (field.member == &TsOptions::corpse_fade) {
        if (current == kCorpseNeverFades) {
            return "Never";
        }
        return current == 0 ? "Console" : std::to_string(current) + " s";
    }
    if (field.member == &TsOptions::resolution) {
        if (current == dfs::sys::kResolutionAuto) {
            return kAutoText;
        }
        const auto size = dfs::sys::resolution_size(current);
        return std::to_string(size.w) + "x" + std::to_string(size.h);
    }
    if (field.member == &TsOptions::gyro_sensitivity) {
        const std::string part = std::to_string(kFull + current % kFull);
        return std::to_string(current / kFull) + "." + part.substr(1) + "x";
    }
    if (field.choices.empty()) {
        return std::to_string(current);
    }
    return field.choices[ix(std::clamp(current, 0, int(field.choices.size()) - 1))];
}

/** The width of a value in units. */
static float value_width(std::string_view text) {
    return dfs::sys::menu_text_width(dfs::sys::MenuFace::Large, text);
}

/** The longest text a field can show, which keeps the left arrow of its row still. */
static std::string widest_text(const OptionsField &field) {
    std::string widest = value_text(field, field.min);
    const auto consider = [&widest](std::string text) {
        if (value_width(text) > value_width(widest)) {
            widest = std::move(text);
        }
    };
    consider(value_text(field, field.endless ? std::min(field.max, kWideNumber) : field.max));
    for (const char *choice : field.choices) {
        consider(choice);
    }
    for (const int stop : field.stops) {
        consider(value_text(field, stop));
    }
    return widest;
}

/** Appends the row of a table field: its value text and the action that steps the value. */
void OptionsMenu::add_field_row(std::vector<Row> &rows, const OptionsField &table,
                                const TsOptions &options, const MonitorModes &monitor) {
    OptionsField field = table;
    if (field.member == &TsOptions::resolution) {
        field.stops = resolution_stops(monitor);
    } else if (field.member == &TsOptions::frame_limit) {
        field.stops = frame_limit_stops(monitor, options.base_version);
    }
    if (!field.stops.empty()) {
        field.min = field.stops.front();
        field.max = field.stops.back();
    }
    const int current = options.*field.member;
    const char *const why = blocked_reason(field);
    add(rows, field.label, value_text(field, current),
        [this, field](int direction) {
            auto next = store_.effective();
            next.*field.member = pressed_value(field, next.*field.member, direction);
            change(next);
        },
        {*why == '\0', true, why});
    rows.back().widest = widest_text(field);
    if (field.slider) {
        const int span = field.max - field.min;
        rows.back().level = (std::clamp(current, field.min, field.max) - field.min) * kFull / span;
    }
}

/** Appends a row for every table field the current page lists. */
void OptionsMenu::add_field_rows(std::vector<Row> &rows, const TsOptions &options) {
    const MonitorModes monitor = store_.monitor();
    for (const auto &field : options_fields()) {
        if (platform_ == OptionsPlatform::Mobile && field.member == &TsOptions::display_mode) {
            continue;
        }
        if (field.page == page()) {
            add_field_row(rows, field, options, monitor);
        }
    }
}

/** Appends the rows of the audio options table that the current page shows. */
void OptionsMenu::add_audio_rows(std::vector<Row> &rows) {
    for (AudioRow &row : store_.audio().rows()) {
        if (sets_volume(row.id) != (page() == Page::Volume)) {
            continue;
        }
        add(rows, row.label, std::move(row.value),
            [this, id = row.id](int direction) { error_ = store_.change_audio(id, direction); },
            {row.enabled, true, row.why});
        rows.back().level = row.level;
        rows.back().widest = std::move(row.widest);
    }
}

/** True for a page of the Game, Cheats and Developer tabs, which hold no part of the console
 *  picture. */
static constexpr bool outlives_reset(Page page) {
    return page >= Page::Edition;
}

/** Puts every enhanced setting back to the original console fidelity. */
void OptionsMenu::reset_enhanced() {
    TsOptions defaults;
    defaults.render_scale = dfs::sys::kRenderScaleNativePercent;
    const auto &current = store_.effective();
    // A host refuses a whole request over one setting it cannot change while it runs, as Skip
    // intro is, so the reset asks for no change of the game, the cheats or the developer switches.
    for (const auto &field : options_fields()) {
        if (outlives_reset(field.page)) {
            defaults.*field.member = current.*field.member;
        }
    }
    // No host applies MSAA either, so the picture never had the saved value.
    defaults.msaa = current.msaa;
    defaults.devices = current.devices;
    defaults.plugged = current.plugged;
    defaults.automatic = current.automatic;
    defaults.bindings = current.bindings;
    defaults.console_key = current.console_key;
    change(defaults);
    if (auto error = store_.reset_audio(); !error.empty()) {
        error_ = std::move(error);
    }
}

/** Moves a player to the next device of the list and takes it from whoever had it. */
static void give_device(TsOptions &options, int player, int direction, int count) {
    int &device = options.devices[ix(player)];
    device = (std::clamp(device + 1, 0, count) + direction + count + 1) % (count + 1) - 1;
    for (int other = 0; other < player_count(options); ++other) {
        if (other != player && options.devices[ix(other)] == device) {
            options.devices[ix(other)] = -1;
        }
    }
}

/** Appends the rows that assign a device to each player. */
void OptionsMenu::add_player_rows(std::vector<Row> &rows, const TsOptions &options) {
    const bool assignable = context_ == OptionsContext::Main;
    const char *const manual_why = assignable ? "Set Assignment to Manual" : kMainMenuOnly;
    for (int player = 0; player < player_count(options); ++player) {
        add(rows, "Player " + std::to_string(player + 1),
            device_name(assigned_device(options, player)),
            [this, player](int direction) {
                auto next = store_.effective();
                give_device(next, player, direction, static_cast<int>(devices_.size()));
                change(next);
            },
            {assignable && !options.automatic, true, manual_why});
    }
    add(rows, "Reset assignments", "",
        [this](int) {
            auto next = store_.effective();
            next.devices = TsOptions{}.devices;
            next.plugged = TsOptions{}.plugged;
            next.automatic = TsOptions{}.automatic;
            change(next);
        },
        {assignable, false, kMainMenuOnly});
}

/** Appends the rows that plug the pad of each player in and show which device is which. */
void OptionsMenu::add_port_rows(std::vector<Row> &rows, const TsOptions &options) {
    const bool assignable = context_ == OptionsContext::Main;
    for (int player = 0; player < player_count(options); ++player) {
        add(rows, "Player " + std::to_string(player + 1) + " plug",
            options.seat_plugged(ix(player)) ? "On" : "Off",
            [this, player](int) {
                auto next = store_.effective();
                next.plug(ix(player), !next.seat_plugged(ix(player)));
                change(next);
            },
            {assignable, true, kMainMenuOnly});
    }
    const int count = player_count(options);
    player_ = std::min(player_, count - 1); // the settings may have lost the seat
    add(rows, "Identify player", std::to_string(player_ + 1),
        [this, count](int direction) { player_ = (player_ + direction + count) % count; },
        {assignable, true, kMainMenuOnly});
    add(rows, "Identify device", device_name(assigned_device(options, player_)),
        [this, device = assigned_device(options, player_)](int) {
            error_ = vibrate ? vibrate(device, kIdentifyRumblePercent) : kNoVibration;
        },
        {assignable, false, kMainMenuOnly});
}

/** Appends the gamepad rows that are not table fields: the vibration test. */
void OptionsMenu::add_gamepad_rows(std::vector<Row> &rows, const TsOptions &options) {
    add(rows, "Test vibration", "",
        [this, device = assigned_device(options, 0), options](int) {
            error_ = vibrate ? vibrate(device, options.rumble_power) : kNoVibration;
        },
        {options.rumble != 0, false, "Turn Rumble on"});
}

/** Gives the text a binding slot shows. A default slot lists the inputs the game binds by
 *  default. */
static std::string binding_text(int code, int scheme, int action) {
    std::string value;
    if (code == TsOptions::default_binding) {
        for (int input :
             binding::defaults(static_cast<unsigned>(scheme), static_cast<unsigned>(action))) {
            if (!input) {
                continue;
            }
            if (!value.empty()) {
                value += ", ";
            }
            value += binding::name(input);
        }
    } else {
        value = binding::name(code);
    }
    return value.empty() ? "Empty" : value;
}

/** Lists the four keys of one movement or look group, in the order up, left, down, right. */
static std::string stick_keys(int horizontal) {
    const auto &x = binding::sticks[ix(horizontal)], &y = binding::sticks[ix(horizontal + 1)];
    return binding::name(y.negative) + binding::name(x.negative) + binding::name(y.positive) +
           binding::name(x.positive);
}

/** Appends the rows that name the inputs a player cannot bind. */
void OptionsMenu::add_fixed_rows(std::vector<Row> &rows, const TsOptions &options) {
    if (page() == Page::Sticks) {
        constexpr RowFlags fixed{false, false, "Stick layout sets this"};
        const bool swapped = options.stick_layout != 0;
        add(rows, "Move", swapped ? "Right Stick" : "Left Stick", {}, fixed);
        add(rows, "Look", swapped ? "Left Stick" : "Right Stick", {}, fixed);
        return;
    }
    constexpr RowFlags fixed{false, false, "This input is fixed"};
    add(rows, "Move", stick_keys(2), {}, fixed);
    add(rows, "Look", "Mouse or " + stick_keys(0), {}, fixed);
    add(rows, "Walk", binding::name(binding::walk), {}, fixed);
}

/** Appends the rows that pick a scheme, action and slot and then change or clear its binding. */
void OptionsMenu::add_binding_rows(std::vector<Row> &rows, const TsOptions &options) {
    add(rows, "Scheme", scheme_ == 0 ? "Keyboard" : "Gamepad",
        [this](int) { scheme_ = 1 - scheme_; }, {true, true});
    add(rows, "Action", options_actions()[ix(action_)],
        [this](int direction) { action_ = (action_ + direction + kActionCount) % kActionCount; },
        {true, true});
    add(rows, "Slot", std::to_string(slot_ + 1), [this](int) { slot_ = 1 - slot_; }, {true, true});
    const auto value =
        binding_text(options.bindings[ix(scheme_)][ix(action_)][ix(slot_)], scheme_, action_);
    add(rows, "Change binding", capture_ && !console_capture_ ? "Press an input" : value,
        [this](int) {
            capture_ = true;
            console_capture_ = false;
        });
    add(rows, "Clear binding", "", [this](int) { bind(0); });
    add(rows, "Reset bindings", "", [this](int) {
        auto next = store_.effective();
        next.bindings[ix(scheme_)] = TsOptions{}.bindings[ix(scheme_)];
        if (scheme_ == 0) {
            next.console_key = TsOptions{}.console_key;
        }
        change(next);
    });
    add_console_rows(rows, options);
}

/** Appends the rows that change or clear the key of the console. */
void OptionsMenu::add_console_rows(std::vector<Row> &rows, const TsOptions &options) {
    const std::string value =
        options.console_key == 0 ? "Empty" : binding::name(options.console_key);
    add(rows, "Console key", capture_ && console_capture_ ? "Press a key" : value, [this](int) {
        capture_ = true;
        console_capture_ = true;
    });
    add(rows, "Clear console key", "", [this](int) { bind_console(0); });
}

/** Builds the rows of the current page from the options in force. */
std::vector<OptionsMenu::Row> OptionsMenu::build_rows() {
    const TsOptions options = store_.effective();
    std::vector<Row> rows;
    add_links(rows);
    add_field_rows(rows, options);
    const Page at = page();
    if (at == Page::Volume || at == Page::Output) {
        add_audio_rows(rows);
    } else if (at == Page::Graphics) {
        add(rows, "Reset to PS2 fidelity...", "", [this](int) { ask(OptionsBox::Reset); });
    } else if (at == Page::Players) {
        add_player_rows(rows, options);
    } else if (at == Page::Ports) {
        add_port_rows(rows, options);
    } else if (at == Page::Gamepad) {
        add_gamepad_rows(rows, options);
    } else if (at == Page::Sticks || at == Page::Keyboard) {
        add_fixed_rows(rows, options);
    } else if (at == Page::Buttons) {
        add_binding_rows(rows, options);
    }
    return rows;
}

/** Builds the rows of the page for the pointer layer and the renderer. */
std::vector<OptionsRow> OptionsMenu::page_rows() {
    auto entries = build_rows();
    return {entries.begin(), entries.end()};
}

/** Gives the answers while a zoombox is up, else the rows of the page. */
std::vector<OptionsRow> OptionsMenu::rows() {
    if (boxed()) {
        return {{"No", ""}, {"Yes", ""}};
    }
    return page_rows();
}

/** Says why the last change was refused, else why the row in focus is locked, else the whole value
 *  of a row that has no room for it. */
std::string OptionsMenu::help() {
    if (!error_.empty()) {
        return error_;
    }
    const auto rows = page_rows();
    const size_t at = path_.back().selection;
    if (at >= rows.size() || !rows[at].why.empty()) {
        return at < rows.size() ? rows[at].why : std::string();
    }
    return value_width(rows[at].value) > menu_value_room(rows[at]) ? rows[at].value : std::string();
}

/** Applies options at once. A refusal keeps the old value and shows why. A new display mode or
 *  resolution asks to be kept. */
void OptionsMenu::change(const TsOptions &next) {
    const TsOptions before = store_.effective();
    if (next == before) {
        return;
    }
    error_ = store_.request(next);
    const TsOptions &now = store_.effective();
    if (now.display_mode != before.display_mode || now.resolution != before.resolution) {
        prior_mode_ = before.display_mode;
        prior_resolution_ = before.resolution;
        countdown_ = kPictureSeconds;
        ask(OptionsBox::Picture);
    }
}

/** Puts back the picture that was on screen before the one that was not kept. */
void OptionsMenu::restore_picture() {
    TsOptions back = store_.effective();
    back.display_mode = prior_mode_;
    back.resolution = prior_resolution_;
    error_ = store_.request(back);
}

/** Opens a zoombox with the focus on No. */
void OptionsMenu::ask(OptionsBox box) {
    box_ = box;
    answer_ = 0;
    moved(motech_ui_page_init(&zoom_, kOptionsBoxSeconds, kOptionsPageSeconds));
    motech_ui_page_open(&zoom_);
}

/** Plays a sound of the game when a player is there to give one. */
void OptionsMenu::sound(MenuCue cue) const {
    if (play) {
        play(cue);
    }
}

/** Closes the zoombox and does what its answer means. Every answer closes it. */
void OptionsMenu::answer(bool yes) {
    const OptionsBox box = std::exchange(box_, OptionsBox::None);
    motech_ui_page_close(&zoom_);
    if (box == OptionsBox::Reset && yes) {
        reset_enhanced();
    } else if (box == OptionsBox::Picture && !yes) {
        restore_picture();
    }
}

/** Stores an input in the selected binding slot. */
void OptionsMenu::bind(int code) {
    auto next = store_.effective();
    next.bindings[ix(scheme_)][ix(action_)][ix(slot_)] = code;
    change(next);
}

/** Stores the key of the console, zero for none. A mouse button is refused. */
void OptionsMenu::bind_console(int code) {
    if (code >= binding::mouse) {
        error_ = "Only a keyboard key opens the console";
        return;
    }
    auto next = store_.effective();
    next.console_key = code;
    change(next);
}

/** Stores the pressed input in the selected binding slot while a capture is waiting. */
void OptionsMenu::capture(int code) {
    if (!capture_) {
        return;
    }
    capture_ = false;
    if (std::exchange(console_capture_, false)) {
        bind_console(code);
    } else {
        bind(code);
    }
    sound(error_.empty() ? MenuCue::Change : MenuCue::Back);
}

/** Turns a key or pad button into the menu key it stands for. */
OptionsKey options_action(int key) {
    using enum OptionsKey;
    static constexpr auto keys =
        std::to_array<std::pair<int, OptionsKey>>({{binding::Up, Up},
                                                   {binding::Down, Down},
                                                   {binding::Left, Left},
                                                   {binding::Right, Right},
                                                   {binding::KeypadEnter, Confirm},
                                                   {binding::Enter, Confirm},
                                                   {binding::Space, Confirm},
                                                   {binding::Esc, Back},
                                                   {binding::DUp, Up},
                                                   {binding::DDown, Down},
                                                   {binding::DLeft, Left},
                                                   {binding::DRight, Right},
                                                   {binding::A, Confirm},
                                                   {binding::B, Back},
                                                   {binding::Y, Back}});
    const auto found = std::ranges::find(keys, key, &std::pair<int, OptionsKey>::first);
    return found == keys.end() ? None : found->second;
}

/** Puts a page on top of the transition stack. A page still on its way out turns back. */
void OptionsMenu::push_page(Page next) {
    if (stack_.count == MOTECH_UI_STACK_MAX) {
        // Only pages on their way out can fill the stack, so this lets them leave.
        moved(motech_ui_stack_advance(&stack_, kOptionsPageSeconds));
    }
    moved(motech_ui_stack_push(&stack_, stack_id(next), kOptionsPageSeconds, kOptionsPageSeconds));
}

/** Goes to a child page, which enters over its parent. */
void OptionsMenu::enter(Page child) {
    path_.push_back({child});
    push_page(child);
}

/** Goes back to the tab, which shows as its page leaves. */
void OptionsMenu::leave() {
    moved(motech_ui_stack_pop(&stack_));
    path_.pop_back();
}

/** Flips to the next tab that is there, past either end. */
void OptionsMenu::flip(int direction) {
    constexpr int count = static_cast<int>(Page::Developer) + 1;
    const int shown = store_.effective().diag_developer != 0 ? count : count - 1;
    const int at = std::min(static_cast<int>(page()), shown - 1);
    path_ = {{static_cast<Page>((at + direction + shown) % shown)}};
    motech_ui_transition_start(&flip_, 0.0f, 1.0f, static_cast<float>(kOptionsPageSeconds));
    sound(MenuCue::Move);
}

/** Opens the menu at its first tab, unless it is open or the context is unavailable. */
void OptionsMenu::open(OptionsContext context) {
    if (open_ || context == OptionsContext::Unavailable) {
        return;
    }
    open_ = true;
    context_ = context;
    path_ = {{Page::Video}};
    motech_ui_transition_start(&flip_, 1.0f, 1.0f, 0.0f);
    zoom_ = {};
    clock_ = 0.0;
    error_.clear();
    push_page(Page::Video);
}

/** Closes the menu, whose pages then exit. A picture that was never answered is not kept. */
void OptionsMenu::close() {
    if (box_ == OptionsBox::Picture) {
        answer(false);
    }
    box_ = OptionsBox::None;
    zoom_ = {};
    open_ = false;
    capture_ = false;
    motech_ui_stack_close(&stack_);
}

/** Moves the transitions on and lets an unanswered picture time out. */
void OptionsMenu::advance(double seconds) {
    if (!visible() || !(seconds > 0.0)) {
        return;
    }
    clock_ += seconds;
    moved(motech_ui_stack_advance(&stack_, seconds));
    moved(motech_ui_page_advance(&zoom_, seconds));
    motech_ui_transition_advance(&flip_, seconds);
    if (box_ == OptionsBox::Picture) {
        countdown_ -= seconds;
        if (countdown_ <= 0.0) {
            answer(false);
        }
    }
}

/** Reads how much of the page in focus is shown: its own progress less what still covers it, and
 * for a tab how far it has flipped in. */
float OptionsMenu::shown() const {
    const float flipped = path_.size() == 1 ? motech_ui_transition_value(&flip_) : 1.0f;
    for (size_t at = 0; at < stack_.count; ++at) {
        if (stack_.entries[at].id == stack_id(page())) {
            return flipped * motech_ui_page_value(&stack_.entries[at].page) *
                   (1.0f - motech_ui_stack_cover(&stack_, at));
        }
    }
    return 0.0f;
}

/** Reads how far the menu has opened. */
float OptionsMenu::opened() const {
    for (size_t at = 0; at < stack_.count; ++at) {
        if (stack_.entries[at].id == stack_id(Page::Video)) {
            return motech_ui_page_value(&stack_.entries[at].page);
        }
    }
    return 0.0f;
}

/** Steps back out of a wait for an input, a zoombox, a page or the menu itself. The game plays its
 * own sound for a menu that closes, when it has the control back. */
void OptionsMenu::step_back() {
    if (capture_) {
        capture_ = false;
        sound(MenuCue::Back);
    } else if (boxed()) {
        answer(false);
        sound(MenuCue::Move);
    } else if (path_.size() > 1) {
        leave();
        sound(MenuCue::Back);
    } else {
        close();
    }
}

/** Moves the focus to another row. */
void OptionsMenu::select(size_t row) {
    if (row == selected()) {
        return;
    }
    (boxed() ? answer_ : path_.back().selection) = row;
    sound(MenuCue::Move);
}

/** Runs the action of the row in focus and plays what came of it. A locked row and a refused change
 *  sound like going back, as in the game. A question opens in silence. */
void OptionsMenu::activate(OptionsKey key, const Row &entry) {
    if (key != OptionsKey::Confirm && !entry.adjustable) {
        return;
    }
    if (!entry.enabled) {
        sound(MenuCue::Back);
        return;
    }
    entry.action(key == OptionsKey::Left ? -1 : 1);
    if (!error_.empty()) {
        sound(MenuCue::Back);
    } else if (entry.adjustable) {
        sound(MenuCue::Change);
    } else if (!boxed()) {
        sound(MenuCue::Move);
    }
}

namespace {
/** Moves a selection one row up or down and wraps it around the count of rows. */
size_t stepped_selection(size_t selection, OptionsKey key, size_t count) {
    const size_t before = count - 1;
    return (selection + (key == OptionsKey::Up ? before : 1)) % count;
}
} // namespace

/** Applies one menu key to the selected row, the page path or the zoombox. */
void OptionsMenu::step(OptionsKey key) {
    if (!open_ || key == OptionsKey::None) {
        return;
    }
    error_.clear();
    if (key == OptionsKey::Back) {
        step_back();
    } else if (!capture_) {
        step_rows(key);
    }
}

/** Applies a key other than Back to the tab or to the rows. */
void OptionsMenu::step_rows(OptionsKey key) {
    const bool across = key == OptionsKey::Left || key == OptionsKey::Right;
    if (across && part() == MenuPart::Tab) {
        flip(key == OptionsKey::Left ? -1 : 1);
        return;
    }
    const size_t count = rows().size();
    const size_t at = std::min(selected(), count - 1);
    if (key == OptionsKey::Up || key == OptionsKey::Down) {
        select(stepped_selection(at, key, count));
    } else if (!boxed()) {
        activate(key, build_rows()[at]);
    } else if (key == OptionsKey::Confirm) {
        answer(at == 1);
        sound(MenuCue::Move);
    }
}

/** Moves the selection to a row the pointer hovers. */
void OptionsMenu::focus(size_t row) {
    if (!capture_ && row != selected() && row < rows().size()) {
        select(row);
    }
}
