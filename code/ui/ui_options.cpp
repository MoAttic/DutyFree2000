// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui_options.h"
#include "sys/sys_display_modes.h"
#include "sys/sys_public.h"
#include "sys/sys_time.h"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <span>
#include <stdexcept>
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
/** How many players the assignment rows cover. */
static constexpr int kPlayerCount = static_cast<int>(kInputPlayers);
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
/** A full slider, in percent. */
static constexpr int kFull = 100;
/** The value a setting shows while the program picks for itself. */
static constexpr const char *kAutoText = "Auto";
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

/** Lists the settings of the Video page. */
static const std::vector<OptionsField> &video_fields() {
    static const std::vector<OptionsField> rows = {
        CHOICE(Video, display_mode, "Display mode", 0, "Windowed", "Borderless", "Fullscreen"),
        {Page::Video,
         "screen_size",
         "Resolution",
         &TsOptions::resolution,
         dfs::sys::kResolutionAuto,
         dfs::sys::kResolutionAuto,
         std::numeric_limits<int>::max(),
         0,
         {}},
        {Page::Video,
         "render_scale",
         "Render scale",
         &TsOptions::render_scale,
         dfs::sys::kRenderScaleAutomatic,
         dfs::sys::kRenderScaleAutomatic,
         kRenderScaleLast,
         kRenderScaleStep,
         {},
         true},
        {Page::Video,
         MOTECH_CVAR_R_SYNC,
         MOTECH_SYNC_ROW_LABEL,
         &TsOptions::sync,
         MOTECH_SYNC_OFF,
         MOTECH_SYNC_OFF,
         MOTECH_SYNC_COUNT - 1,
         1,
         {motech_sync_mode_label(MOTECH_SYNC_OFF), motech_sync_mode_label(MOTECH_SYNC_VSYNC),
          motech_sync_mode_label(MOTECH_SYNC_VRR)}},
        {Page::Video,
         MOTECH_CVAR_R_FRAMELIMIT,
         MOTECH_FRAME_LIMIT_ROW_LABEL,
         &TsOptions::frame_limit,
         kFrameLimitUnlimited,
         kFrameLimitAuto,
         kFrameLimitUnlimited,
         0,
         {}},
        SLIDER(Video, brightness, "Brightness", 100, 0, 100, 5),
        CHOICE(Video, filter, "Texture filter", 2, "Three Point", "Bilinear", "Nearest"),
        CHOICE(Video, msaa, "MSAA", 0, "Off", "2x", "4x", "8x"),
        RANGE(Video, fov, "Field of view", 0, 0, 110, 5),
        CHOICE(Video, lighting_mode, "Lighting", MOTECH_LIGHT_BACKEND_AUTHENTIC, "Authentic",
               "Baked", "Dynamic"),
        TOGGLE(Video, shadows, "Shadows", 0),
        // The key is not the member name: every settings file holds the old key with Off, which
        // was its default and no choice of the player.
        KEYED_TOGGLE(Video, "widescreen_view", widescreen, "Widescreen", 1),
        CHOICE(Video, hud, "HUD layout", 0, "Corners", "Centre"),
        TOGGLE(Video, fps, "FPS counter", 0),
        TOGGLE(Video, cursor, "Menu cursor", 0),
        SLIDER(Video, hud_safe_zone, "HUD safe zone", 0, 0, int(MOTECH_VIEWPORT_MAX_SAFE_PERCENT),
               1),
        CHOICE(Video, oled_care, "OLED care", MOTECH_OLED_CARE_OFF, "Off", "Gentle", "Strong"),
    };
    return rows;
}

/** Lists the settings of the Players, Gamepad, Mouse and Keyboard pages. */
static const std::vector<OptionsField> &control_fields() {
    static const std::vector<OptionsField> rows = {
        CHOICE(Players, automatic, "Assignment", 1, "Manual", "Automatic"),
        SLIDER(Gamepad, look_sensitivity, "Look sensitivity", 100, 25, 200, 5),
        TOGGLE(Gamepad, invert_look, "Invert look", 1),
        TOGGLE(Gamepad, auto_lookahead, "Auto lookahead", 0),
        CHOICE(Gamepad, curve, "Look curve", 0, "Linear", "Precise", "Dynamic"),
        CHOICE(Gamepad, stick_layout, "Stick layout", 0, "Default", "Southpaw"),
        SLIDER(Gamepad, move_deadzone, "Move dead zone", 12, 0, 50, 1),
        SLIDER(Gamepad, look_deadzone, "Look dead zone", 12, 0, 50, 1),
        TOGGLE(Gamepad, rumble, "Rumble", 1),
        SLIDER(Gamepad, rumble_power, "Rumble power", 100, 0, 100, 5),
        SLIDER(Mouse, mouse_sensitivity, "Sensitivity", 100, 25, 200, 5),
        TOGGLE(Mouse, invert_y, "Invert y", 0),
        TOGGLE(Mouse, raw_input, "Raw input", 1),
        TOGGLE(Mouse, acceleration, "Acceleration", 0),
        SLIDER(Mouse, accel_strength, "Accel strength", 50, 0, 100, 5),
        SLIDER(Mouse, smoothing, "Smoothing", 0, 0, 100, 5),
        SLIDER(Mouse, vertical_ratio, "Vertical ratio", 100, 25, 200, 5),
        CHOICE(Keyboard, walk_mode, "Walk mode", 0, "Hold", "Toggle"),
        CHOICE(Keyboard, weapon_wheel, "Weapon wheel", 0, "Off", "Hold", "Toggle"),
        TOGGLE(Keyboard, number_keys, "Number keys", 0),
    };
    return rows;
}

/** Lists the settings of the Game and Cheats pages. */
static const std::vector<OptionsField> &game_fields() {
    static const std::vector<OptionsField> rows = {
        TOGGLE(Game, skip_intro, "Skip intro", 0),
        CHOICE(Game, base_version, "Base version", 0, "us-2.0", "us-1.1", "eu"),
        CHOICE(Game, language, "Language", 0, "English", "French", "German", "Spanish", "Italian"),
        CHOICE(Game, mod_pack, "Mod pack", 0, "None"),
        TOGGLE(Game, memory_card_1, "Memory card slot 1", 1),
        TOGGLE(Game, memory_card_2, "Memory card slot 2", 0),
        TOGGLE(Game, enhanced_menus, "Enhanced menus", 0),
        {Page::Game, "g_ragdoll", "Ragdolls", &TsOptions::ragdoll, 1, 0, 1, 1, {"Off", "On"}},
        {Page::Game,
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
        TOGGLE(Cheats, cheats, "Enable cheats", 0),
        TOGGLE(Cheats, unlocks, "Enable unlocks", 0),
    };
    return rows;
}

/** Lists the settings of the Developer page. */
static const std::vector<OptionsField> &diagnostics_fields() {
    static const std::vector<OptionsField> rows = {
        TOGGLE(Developer, diag_developer, "Developer mode", 0),
        TOGGLE(Developer, diag_realtime, "Realtime clock", 1),
        TOGGLE(Developer, diag_headless, "Headless", 0),
        RANGE(Developer, diag_telemetry_fields, "Telemetry fields", 0, 0, kMaxFields, 100),
        RANGE(Developer, diag_capture_every, "Capture every", 60, 0, kMaxFields, 15),
        RANGE(Developer, diag_capture_max, "Capture max", 40, 0, kMaxFields, 10),
        TOGGLE(Developer, diag_gs_display_log, "GS display log", 0),
        TOGGLE(Developer, diag_cd_log, "CD log", 0),
        TOGGLE(Developer, diag_rpc_log, "RPC log", 0),
        TOGGLE(Developer, diag_sound_log, "Sound log", 0),
        TOGGLE(Developer, diag_pad_debug, "Pad debug", 0),
        TOGGLE(Developer, diag_audio_stats, "Audio stats", 0),
        TOGGLE(Developer, diag_vu1_interpret_only, "VU1 interpreter only", 0),
        RANGE(Developer, diag_checkpoint_limit, "Checkpoint limit", 0, 0, kMaxInt, 1000000),
        TOGGLE(Developer, diag_native_promote, "Native promotion", 1),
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
        for (const auto *group :
             {&video_fields(), &control_fields(), &game_fields(), &diagnostics_fields()}) {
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
    out.checkpoint_limit = static_cast<uint64_t>(options.diag_checkpoint_limit);
    out.native_promote = options.diag_native_promote != 0;
    return out;
}

/** Names the bindable actions in the order the binding table stores them. */
const std::array<const char *, kBindableActions> &options_actions() {
    static const std::array<const char *, kBindableActions> names = {
        "Select", "L3", "R3", "Start", "Up",       "Right",  "Down",  "Left",
        "L2",     "R2", "L1", "R1",    "Triangle", "Circle", "Cross", "Square"};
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

/** Gives the title a page shows, indexed by the page value. */
static const char *page_name(Page page) {
    static constexpr const char *names[] = {"Options", "Video",   "Sound",  "Controls",
                                            "Players", "Gamepad", "Mouse",  "Keyboard",
                                            "Buttons", "Game",    "Cheats", "Developer"};
    return names[static_cast<int>(page)];
}

/** Throws when MoTech refuses a call, which is a mistake of this file. */
static void moved(int status) {
    if (status != MOTECH_OK) {
        throw std::logic_error(std::string("A MoTech call of the menu was refused: ") +
                               motech_status_name(status));
    }
}

/** The id of a page on the transition stack. */
static constexpr uint32_t stack_id(Page page) {
    return static_cast<uint32_t>(page) + 1;
}

/** Names the current page. Main menu and pause give the same names. */
std::string OptionsMenu::title() const {
    return page_name(page());
}

/** Asks what the zoombox on screen asks. */
std::string OptionsMenu::question() const {
    switch (box_) {
    case OptionsBox::Quit:
        return "Quit game?";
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
/** The pages a parent page lists as rows, in menu order. */
struct PageChildren {
    Page parent;
    std::span<const Page> children;
};
constexpr std::array<Page, 6> kRootChildren = {Page::Video, Page::Sound,  Page::Controls,
                                               Page::Game,  Page::Cheats, Page::Developer};
constexpr std::array<Page, 5> kControlChildren = {Page::Players, Page::Gamepad, Page::Mouse,
                                                  Page::Keyboard, Page::Buttons};
constexpr std::array<PageChildren, 2> kPageTree = {
    {{Page::Root, kRootChildren}, {Page::Controls, kControlChildren}}};
} // namespace

/** Lists the child pages of the current page as rows, and the quit row on the root page. */
void OptionsMenu::add_navigation(std::vector<Row> &rows) {
    for (const PageChildren &node : kPageTree) {
        if (node.parent != page()) {
            continue;
        }
        for (Page child : node.children) {
            if (child == Page::Developer && !store_.effective().diag_developer) {
                continue;
            }
            add(rows, std::string(page_name(child)) + "...", "",
                [this, child](int) { enter(child); });
        }
    }
    if (page() == Page::Root) {
        add(rows, "Quit game", "", [this](int) { ask(OptionsBox::Quit); });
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
    if (field.choices.empty()) {
        return std::to_string(current);
    }
    return field.choices[ix(std::clamp(current, 0, int(field.choices.size()) - 1))];
}

/** The longest text a field can show, which keeps the left arrow of its row still. */
static std::string widest_text(const OptionsField &field) {
    std::string widest = value_text(field, field.min);
    const auto consider = [&widest](std::string text) {
        if (menu_text_width(text) > menu_text_width(widest)) {
            widest = std::move(text);
        }
    };
    consider(value_text(field, field.max));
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

/** Appends the rows of the audio options table. */
void OptionsMenu::add_audio_rows(std::vector<Row> &rows) {
    for (AudioRow &row : store_.audio().rows()) {
        add(rows, row.label, std::move(row.value),
            [this, id = row.id](int direction) { error_ = store_.change_audio(id, direction); },
            {row.enabled, true, row.why});
        rows.back().level = row.level;
        rows.back().widest = std::move(row.widest);
    }
}

/** Puts every enhanced setting back to the original console fidelity. */
void OptionsMenu::reset_enhanced() {
    TsOptions defaults;
    defaults.render_scale = dfs::sys::kRenderScaleNativePercent;
    const auto &current = store_.effective();
    defaults.base_version = current.base_version;
    defaults.memory_card_1 = current.memory_card_1;
    defaults.memory_card_2 = current.memory_card_2;
    defaults.devices = current.devices;
    defaults.plugged = current.plugged;
    defaults.automatic = current.automatic;
    defaults.bindings = current.bindings;
    defaults.diag_developer = current.diag_developer;
    // The bodies are a choice of the game and no part of the picture, so they stay as they are.
    defaults.ragdoll = current.ragdoll;
    defaults.corpse_fade = current.corpse_fade;
    change(defaults);
    if (auto error = store_.reset_audio(); !error.empty()) {
        error_ = std::move(error);
    }
}

/** Moves a player to the next device of the list and takes it from whoever had it. */
static void give_device(TsOptions &options, int player, int direction, int count) {
    int &device = options.devices[ix(player)];
    device = (std::clamp(device + 1, 0, count) + direction + count + 1) % (count + 1) - 1;
    for (int other = 0; other < kPlayerCount; ++other) {
        if (other != player && options.devices[ix(other)] == device) {
            options.devices[ix(other)] = -1;
        }
    }
}

/** Appends the rows that assign a device and a plug state to each player. */
void OptionsMenu::add_assign_rows(std::vector<Row> &rows, const TsOptions &options) {
    const bool assignable = context_ == OptionsContext::Main;
    const char *const manual_why = assignable ? "Set Assignment to Manual" : kMainMenuOnly;
    for (int player = 0; player < kPlayerCount; ++player) {
        const std::string number = std::to_string(player + 1);
        add(rows, "Player " + number, device_name(assigned_device(options, player)),
            [this, player](int direction) {
                auto next = store_.effective();
                give_device(next, player, direction, static_cast<int>(devices_.size()));
                change(next);
            },
            {assignable && !options.automatic, true, manual_why});
        add(rows, "Player " + number + " plug", options.plugged[ix(player)] ? "On" : "Off",
            [this, player](int) {
                auto next = store_.effective();
                next.plugged[ix(player)] = !next.plugged[ix(player)];
                change(next);
            },
            {assignable, true, kMainMenuOnly});
    }
    add(rows, "Identify player", std::to_string(player_ + 1),
        [this](int direction) { player_ = (player_ + direction + kPlayerCount) % kPlayerCount; },
        {assignable, true, kMainMenuOnly});
    add(rows, "Identify device", device_name(assigned_device(options, player_)),
        [this, device = assigned_device(options, player_)](int) {
            error_ = vibrate ? vibrate(device, kIdentifyRumblePercent) : kNoVibration;
        },
        {assignable, false, kMainMenuOnly});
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

/** Appends the rows that pick a scheme, action and slot and then change or clear its binding. */
void OptionsMenu::add_binding_rows(std::vector<Row> &rows, const TsOptions &options) {
    add(rows, "Scheme", scheme_ == 0 ? "Keyboard and Mouse" : "Gamepad",
        [this](int) { scheme_ = 1 - scheme_; }, {true, true});
    add(rows, "Action", options_actions()[ix(action_)],
        [this](int direction) { action_ = (action_ + direction + kActionCount) % kActionCount; },
        {true, true});
    add(rows, "Slot", std::to_string(slot_ + 1), [this](int) { slot_ = 1 - slot_; }, {true, true});
    const auto value =
        binding_text(options.bindings[ix(scheme_)][ix(action_)][ix(slot_)], scheme_, action_);
    add(rows, "Change binding", capture_ ? "Press an input" : value,
        [this](int) { capture_ = true; });
    add(rows, "Clear binding", "", [this](int) {
        capture_ = true;
        capture(0);
    });
    add(rows, "Reset bindings", "", [this](int) {
        auto next = store_.effective();
        next.bindings[ix(scheme_)] = TsOptions{}.bindings[ix(scheme_)];
        change(next);
    });
    if (scheme_ == 0) {
        add(rows, "Move", stick_keys(2), {}, false);
        add(rows, "Look", "Mouse or " + stick_keys(0), {}, false);
        add(rows, "Walk", binding::name(binding::walk), {}, false);
    } else {
        add(rows, "Move", options.stick_layout ? "Right Stick" : "Left Stick", {}, false);
        add(rows, "Look", options.stick_layout ? "Left Stick" : "Right Stick", {}, false);
    }
}

/** Builds the rows of the current page from the options in force. */
std::vector<OptionsMenu::Row> OptionsMenu::build_rows() {
    const TsOptions options = store_.effective();
    std::vector<Row> rows;
    add_navigation(rows);
    add_field_rows(rows, options);
    if (page() == Page::Sound) {
        add_audio_rows(rows);
    }
    if (page() == Page::Video) {
        add(rows, "Reset to PS2 fidelity...", "", [this](int) { ask(OptionsBox::Reset); });
    }
    if (page() == Page::Players) {
        add_assign_rows(rows, options);
    }
    if (page() == Page::Gamepad) {
        add_gamepad_rows(rows, options);
    }
    if (page() == Page::Buttons) {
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

/** Says why the last change was refused, else why the row in focus is disabled. */
std::string OptionsMenu::help() {
    if (!error_.empty()) {
        return error_;
    }
    const auto rows = page_rows();
    const size_t at = path_.back().selection;
    return at < rows.size() ? rows[at].why : std::string();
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

/** Closes the zoombox and does what its answer means. Every answer closes it. */
void OptionsMenu::answer(bool yes) {
    const OptionsBox box = std::exchange(box_, OptionsBox::None);
    motech_ui_page_close(&zoom_);
    if (box == OptionsBox::Quit) {
        quit_ = yes;
    } else if (box == OptionsBox::Reset && yes) {
        reset_enhanced();
    } else if (box == OptionsBox::Picture && !yes) {
        restore_picture();
    }
}

/** Stores the pressed input in the selected binding slot while a capture is waiting. */
void OptionsMenu::capture(int code) {
    if (!capture_) {
        return;
    }
    capture_ = false;
    auto next = store_.effective();
    next.bindings[ix(scheme_)][ix(action_)][ix(slot_)] = code;
    change(next);
}

/** Turns a key or pad button into the menu key it stands for. */
OptionsKey options_action(int key) {
    switch (key) {
    case binding::Up:
        return OptionsKey::Up;
    case binding::Down:
        return OptionsKey::Down;
    case binding::Left:
        return OptionsKey::Left;
    case binding::Right:
        return OptionsKey::Right;
    case binding::KeypadEnter:
    case binding::Enter:
    case binding::Space:
        return OptionsKey::Confirm;
    case binding::Esc:
        return OptionsKey::Back;
    case binding::DUp:
        return OptionsKey::Up;
    case binding::DDown:
        return OptionsKey::Down;
    case binding::DLeft:
        return OptionsKey::Left;
    case binding::DRight:
        return OptionsKey::Right;
    case binding::A:
        return OptionsKey::Confirm;
    case binding::B:
        return OptionsKey::Back;
    default:
        return OptionsKey::None;
    }
}

/** Puts a page on top of the transition stack. A page still on its way out turns back. */
void OptionsMenu::push_page(Page next) {
    if (stack_.count == MOTECH_UI_STACK_MAX) {
        // Only pages on their way out can fill the stack, so this lets them leave.
        moved(motech_ui_stack_advance(&stack_, kOptionsPageSeconds));
    }
    moved(motech_ui_stack_push(&stack_, stack_id(next), kOptionsPageSeconds, kOptionsPageSeconds));
    motech_ui_transition_start(&band_, 0.0f, 0.0f, 0.0f);
}

/** Goes to a child page, which enters over its parent. */
void OptionsMenu::enter(Page child) {
    path_.push_back({child});
    push_page(child);
}

/** Goes back to the parent page, which shows as its child leaves. */
void OptionsMenu::leave() {
    moved(motech_ui_stack_pop(&stack_));
    path_.pop_back();
    const auto row = static_cast<float>(path_.back().selection);
    motech_ui_transition_start(&band_, row, row, 0.0f);
}

/** Opens the menu at its root page, unless it is open or the context is unavailable. */
void OptionsMenu::open(OptionsContext context) {
    if (open_ || context == OptionsContext::Unavailable) {
        return;
    }
    open_ = true;
    context_ = context;
    path_ = {{Page::Root}};
    zoom_ = {};
    clock_ = 0.0;
    error_.clear();
    push_page(Page::Root);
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
    motech_ui_transition_advance(&band_, seconds);
    if (box_ == OptionsBox::Picture) {
        countdown_ -= seconds;
        if (countdown_ <= 0.0) {
            answer(false);
        }
    }
}

/** Reads how much of the page in focus is shown: its own progress less what still covers it. */
float OptionsMenu::shown() const {
    for (size_t at = 0; at < stack_.count; ++at) {
        if (stack_.entries[at].id == stack_id(page())) {
            return motech_ui_page_value(&stack_.entries[at].page) *
                   (1.0f - motech_ui_stack_cover(&stack_, at));
        }
    }
    return 0.0f;
}

/** Reads how far the menu has opened. */
float OptionsMenu::opened() const {
    for (size_t at = 0; at < stack_.count; ++at) {
        if (stack_.entries[at].id == stack_id(Page::Root)) {
            return motech_ui_page_value(&stack_.entries[at].page);
        }
    }
    return 0.0f;
}

/** Steps back out of a zoombox, a sub page or the menu itself. */
void OptionsMenu::step_back() {
    if (boxed()) {
        answer(false);
    } else if (path_.size() > 1) {
        leave();
    } else {
        close();
    }
}

/** Moves the focus to a row and sends the focus band after it. */
void OptionsMenu::select(size_t row) {
    if (boxed()) {
        answer_ = row;
        return;
    }
    motech_ui_transition_start(&band_, band(), static_cast<float>(row),
                               static_cast<float>(kOptionsPageSeconds));
    path_.back().selection = row;
}

/** Runs the action of the selected row and keeps the selection inside the rebuilt rows. */
void OptionsMenu::activate(OptionsKey key, const Row &entry) {
    if (key == OptionsKey::Confirm || entry.adjustable) {
        entry.action(key == OptionsKey::Left ? -1 : 1);
    }
    if (!open_) {
        return;
    }
    const auto after = build_rows();
    if (!after.empty() && path_.back().selection >= after.size()) {
        path_.back().selection = after.size() - 1;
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
    if (capture_) {
        capture_ = key != OptionsKey::Back;
        return;
    }
    if (key == OptionsKey::Back) {
        step_back();
        return;
    }
    const size_t count = rows().size();
    if (count == 0) {
        return;
    }
    const size_t at = std::min(selected(), count - 1);
    if (key == OptionsKey::Up || key == OptionsKey::Down) {
        select(stepped_selection(at, key, count));
    } else if (boxed()) {
        if (key == OptionsKey::Confirm) {
            answer(at == 1);
        }
    } else if (const auto entries = build_rows(); entries[at].enabled) {
        activate(key, entries[at]);
    }
}

/** Moves the selection to a row the pointer hovers. */
void OptionsMenu::focus(size_t row) {
    if (!capture_ && row != selected() && row < rows().size()) {
        select(row);
    }
}

/** Reports once that the player confirmed quitting the game. */
bool OptionsMenu::take_quit() {
    return std::exchange(quit_, false);
}
