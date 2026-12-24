// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui_options.h"
#include "client/snd_public.h"
#include "sys/sys_public.h"
#include "sys/sys_time.h"
#include <algorithm>
#include <limits>
#include <span>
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
/** The value a setting shows while the program picks for itself. */
static constexpr const char *kAutoText = "Auto";
#define RANGE(page, name, label, initial, min, max, step)                                          \
    {                                                                                              \
        Page::page, #name, label, &TsOptions::name, initial, min, max, step, {}                    \
    }
#define CHOICE(page, name, label, initial, ...)                                                    \
    {                                                                                              \
        Page::page, #name, label, &TsOptions::name, initial, 0,                                    \
            int(std::initializer_list<const char *>{__VA_ARGS__}.size()) - 1, 1, {                 \
            __VA_ARGS__                                                                            \
        }                                                                                          \
    }
#define TOGGLE(page, name, label, initial) CHOICE(page, name, label, initial, "Off", "On")
#define VOLUME(name, cvar, label)                                                                  \
    {Page::Sound, cvar, label, &TsOptions::name, 100, 0, 100, 5, {}, true}

/** Lists the settings of the Display, Graphics and Interface pages. */
static const std::vector<OptionsField> &video_fields() {
    static const std::vector<OptionsField> rows = {
        CHOICE(Display, display_mode, "Display Mode", 0, "Windowed", "Borderless", "Fullscreen"),
        CHOICE(Display, resolution, "Resolution", 0, kAutoText, "640x480", "1280x720", "1920x1080"),
        {Page::Display,
         "render_scale",
         "Render Scale",
         &TsOptions::render_scale,
         dfs::sys::kRenderScaleAutomatic,
         dfs::sys::kRenderScaleAutomatic,
         kRenderScaleLast,
         kRenderScaleStep,
         {},
         false,
         true},
        TOGGLE(Display, unlock, "Frame Rate Unlock", 0),
        CHOICE(Display, cap_policy, "Frame Cap", 0, kAutoText, "Fixed", "Max"),
        RANGE(Display, cap_hz, "Fixed Cap Hz", 60, 30, dfs::sys::kFixedCapMenuMaxHz, 15),
        TOGGLE(Display, vsync, "VSync", 0),
        RANGE(Graphics, brightness, "Brightness", 100, 0, 100, 5),
        CHOICE(Graphics, filter, "Texture Filter", 2, "Three Point", "Bilinear", "Nearest"),
        CHOICE(Graphics, msaa, "MSAA", 0, "Off", "2x", "4x", "8x"),
        RANGE(Graphics, fov, "Field of View", 0, 0, 110, 5),
        TOGGLE(Graphics, lighting, "Dynamic Lighting", 1),
        TOGGLE(Graphics, widescreen, "Widescreen", 0),
        CHOICE(Interface, hud, "HUD Layout", 0, "Corners", "Centre"),
        TOGGLE(Interface, fps, "FPS Counter", 0),
        TOGGLE(Interface, cursor, "Menu Cursor", 0),
    };
    return rows;
}

/** Lists the settings of the Sound, Assign, Gamepad, Mouse and Keyboard pages. */
static const std::vector<OptionsField> &control_fields() {
    static const std::vector<OptionsField> rows = {
        VOLUME(master, MOTECH_CVAR_S_VOLUME, "Master Volume"),
        VOLUME(music, MOTECH_CVAR_S_MUSICVOLUME, "Music Volume"),
        VOLUME(sfx, kSfxVolumeCvar, "SFX Volume"),
        CHOICE(Assign, automatic, "Assignment", 1, "Manual", "Automatic"),
        RANGE(Gamepad, look_sensitivity, "Look Sensitivity", 100, 25, 200, 5),
        TOGGLE(Gamepad, invert_look, "Invert Look", 0),
        CHOICE(Gamepad, curve, "Look Curve", 0, "Linear", "Precise", "Dynamic"),
        CHOICE(Gamepad, stick_layout, "Stick Layout", 0, "Default", "Southpaw"),
        RANGE(Gamepad, move_deadzone, "Move Dead Zone", 12, 0, 50, 1),
        RANGE(Gamepad, look_deadzone, "Look Dead Zone", 12, 0, 50, 1),
        TOGGLE(Gamepad, rumble, "Rumble", 1),
        RANGE(Gamepad, rumble_power, "Rumble Power", 100, 0, 100, 5),
        RANGE(Mouse, mouse_sensitivity, "Sensitivity", 100, 25, 200, 5),
        TOGGLE(Mouse, invert_y, "Invert Y", 0),
        TOGGLE(Mouse, raw_input, "Raw Input", 1),
        TOGGLE(Mouse, acceleration, "Acceleration", 0),
        RANGE(Mouse, accel_strength, "Accel Strength", 50, 0, 100, 5),
        RANGE(Mouse, smoothing, "Smoothing", 0, 0, 100, 5),
        RANGE(Mouse, vertical_ratio, "Vertical Ratio", 100, 25, 200, 5),
        CHOICE(Keyboard, walk_mode, "Walk Mode", 0, "Hold", "Toggle"),
        CHOICE(Keyboard, weapon_wheel, "Weapon Wheel", 0, "Off", "Hold", "Toggle"),
        TOGGLE(Keyboard, number_keys, "Number Keys", 0),
    };
    return rows;
}

/** Lists the settings of the General, Hardware, Enhanced Interface and Cheats pages. */
static const std::vector<OptionsField> &game_fields() {
    static const std::vector<OptionsField> rows = {
        TOGGLE(General, skip_intro, "Skip Intro", 0),
        CHOICE(General, base_version, "Base Version", 0, "us-2.0", "us-1.1", "eu"),
        CHOICE(General, language, "Language", 0, "English", "French", "German", "Spanish",
               "Italian"),
        CHOICE(General, mod_pack, "Mod Pack", 0, "None"),
        TOGGLE(Hardware, memory_card_1, "Memory Card Slot 1", 1),
        TOGGLE(Hardware, memory_card_2, "Memory Card Slot 2", 0),
        TOGGLE(EnhancedInterface, enhanced_menus, "Enhanced Menus", 0),
        TOGGLE(Cheats, cheats, "Enable Cheats", 0),
        TOGGLE(Cheats, unlocks, "Enable Unlocks", 0),
    };
    return rows;
}

/** Lists the settings of the Diagnostics page. */
static const std::vector<OptionsField> &diagnostics_fields() {
    static const std::vector<OptionsField> rows = {
        TOGGLE(Diagnostics, diag_realtime, "Realtime Clock", 1),
        TOGGLE(Diagnostics, diag_headless, "Headless", 0),
        RANGE(Diagnostics, diag_telemetry_fields, "Telemetry Fields", 0, 0, kMaxFields, 100),
        RANGE(Diagnostics, diag_capture_every, "Capture Every", 60, 0, kMaxFields, 15),
        RANGE(Diagnostics, diag_capture_max, "Capture Max", 40, 0, kMaxFields, 10),
        TOGGLE(Diagnostics, diag_gs_display_log, "GS Display Log", 0),
        TOGGLE(Diagnostics, diag_cd_log, "CD Log", 0),
        TOGGLE(Diagnostics, diag_rpc_log, "RPC Log", 0),
        TOGGLE(Diagnostics, diag_sound_log, "Sound Log", 0),
        TOGGLE(Diagnostics, diag_pad_debug, "Pad Debug", 0),
        TOGGLE(Diagnostics, diag_audio_stats, "Audio Stats", 0),
        TOGGLE(Diagnostics, diag_vu1_interpret_only, "VU1 Interpreter Only", 0),
        RANGE(Diagnostics, diag_checkpoint_limit, "Checkpoint Limit", 0, 0, kMaxInt, 1000000),
        TOGGLE(Diagnostics, diag_native_promote, "Native Promotion", 1),
    };
    return rows;
}
#undef VOLUME
#undef TOGGLE
#undef CHOICE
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
    static constexpr const char *names[] = {"Options",
                                            "Video Options",
                                            "Display",
                                            "Graphics",
                                            "Interface",
                                            "Sound Options",
                                            "Control Options",
                                            "Assign Player Inputs",
                                            "Configure Input Devices",
                                            "Gamepad",
                                            "Mouse",
                                            "Keyboard",
                                            "Game Bindings",
                                            "Game Options",
                                            "General",
                                            "Hardware",
                                            "Enhanced",
                                            "Cheats",
                                            "Enhanced Video",
                                            "Enhanced Interface",
                                            "Diagnostics",
                                            "APPLY CHANGES?"};
    return names[static_cast<int>(page)];
}

/** Picks the full screen blue panel for the main menu and the dark overlay for the pause menu. */
OptionsStyle OptionsMenu::style() const {
    static constexpr OptionsStyle main_style = {0x122036ff, 0x49cdefff, true};
    static constexpr OptionsStyle pause_style = {0x161a20e8, 0xe6ad58ff, false};
    return context_ == OptionsContext::Main ? main_style : pause_style;
}

/** Names the current page, with the context on the root page. */
std::string OptionsMenu::title() const {
    if (page() != Page::Root) {
        return page_name(page());
    }
    return context_ == OptionsContext::Pause ? "Pause Options" : "Main Options";
}

/** Keeps an edited copy until the player confirms it, and drops it when it equals the store. */
void OptionsMenu::stage(const TsOptions &options) {
    if (options == store_.effective()) {
        staged_.reset();
    } else {
        staged_ = options;
    }
}

/** Goes up one page, or asks to apply first when edits are staged. */
void OptionsMenu::leave() {
    confirm_ = false;
    if (dirty()) {
        path_.push_back({Page::Apply});
    } else {
        staged_.reset();
        path_.pop_back();
    }
}

/** Closes the apply dialog and sends the staged edits to the store when the player said yes. */
void OptionsMenu::resolve(bool apply) {
    path_.pop_back();
    if (apply && staged_ && dirty()) {
        error_ = store_.request(*staged_);
        if (!error_.empty()) {
            return;
        }
    }
    staged_.reset();
    path_.pop_back();
}

/** Appends one row with its label, its value text, its action and its flags. */
void OptionsMenu::add(std::vector<Row> &rows, std::string label, std::string value,
                      std::function<void(int)> action, RowFlags flags) {
    rows.push_back(
        {{std::move(label), std::move(value), flags.enabled, flags.adjustable}, std::move(action)});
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
constexpr std::array<Page, 6> kRootChildren = {Page::Video, Page::Sound,    Page::Control,
                                               Page::Game,  Page::Enhanced, Page::Cheats};
constexpr std::array<Page, 3> kVideoChildren = {Page::Display, Page::Graphics, Page::Interface};
constexpr std::array<Page, 3> kControlChildren = {Page::Assign, Page::Configure, Page::Bindings};
constexpr std::array<Page, 3> kConfigureChildren = {Page::Gamepad, Page::Mouse, Page::Keyboard};
constexpr std::array<Page, 3> kGameChildren = {Page::General, Page::Hardware, Page::Diagnostics};
constexpr std::array<Page, 2> kEnhancedChildren = {Page::EnhancedVideo, Page::EnhancedInterface};
constexpr std::array<PageChildren, 6> kPageTree = {{{Page::Root, kRootChildren},
                                                    {Page::Video, kVideoChildren},
                                                    {Page::Control, kControlChildren},
                                                    {Page::Configure, kConfigureChildren},
                                                    {Page::Game, kGameChildren},
                                                    {Page::Enhanced, kEnhancedChildren}}};
} // namespace

/** Lists the child pages of the current page as rows, and the quit row on the main root page. */
void OptionsMenu::add_navigation(std::vector<Row> &rows) {
    for (const PageChildren &node : kPageTree) {
        if (node.parent != page()) {
            continue;
        }
        for (Page child : node.children) {
            add(rows, page_name(child), "", [this, child](int) { path_.push_back({child}); });
        }
    }
    if (page() == Page::Root && context_ == OptionsContext::Main) {
        add(rows, "QUIT GAME", confirm_ ? "Confirm again" : "", [this](int) {
            quit_ = confirm_;
            confirm_ = !confirm_;
        });
    }
}

/** Tells whether a field row answers input on the current page and under the other settings. */
bool OptionsMenu::field_enabled(const OptionsField &field, const TsOptions &options) const {
    const bool assignable = context_ == OptionsContext::Main;
    return (page() != Page::Assign || assignable) && field.min != field.max &&
           (field.member != &TsOptions::cap_hz || options.cap_policy == 1);
}

/** Appends the row of a table field: its value text and the action that steps the value. */
void OptionsMenu::add_field_row(std::vector<Row> &rows, const OptionsField &field,
                                const TsOptions &options) {
    const int current = options.*field.member;
    auto value = field.choices.empty() ? std::to_string(current)
                                       : field.choices[static_cast<size_t>(std::clamp(
                                             current, 0, int(field.choices.size()) - 1))];
    if (field.member == &TsOptions::fov && current == 0) {
        value = "Original";
    }
    if (field.member == &TsOptions::render_scale && current == dfs::sys::kRenderScaleAutomatic) {
        value = kAutoText;
    }
    add(rows, field.label, value,
        [this, field = &field](int direction) {
            auto next = staged();
            int &number = next.*field->member;
            const int64_t stepped = int64_t{number} + int64_t{direction} * field->step;
            if (stepped > field->max) {
                number = field->endless ? field->max : field->min;
            } else if (stepped < field->min) {
                number = field->endless ? field->min : field->max;
            } else {
                number = static_cast<int>(stepped);
            }
            stage(next);
        },
        {field_enabled(field, options), true});
}

/** Tells whether a field shows on a page. Enhanced Video and Enhanced Interface also list the
 *  options that live on other pages. */
static bool listed_on(Page current, const OptionsField &field) {
    const auto member = field.member;
    const bool enhanced_video =
        current == Page::EnhancedVideo &&
        (member == &TsOptions::widescreen || member == &TsOptions::fov ||
         member == &TsOptions::unlock || member == &TsOptions::render_scale);
    const bool enhanced_interface = current == Page::EnhancedInterface && member == &TsOptions::fps;
    return field.page == current || enhanced_video || enhanced_interface;
}

/** Appends a row for every table field the current page lists. */
void OptionsMenu::add_field_rows(std::vector<Row> &rows, const TsOptions &options) {
    for (const auto &field : options_fields()) {
        if (platform_ == OptionsPlatform::Mobile && field.member == &TsOptions::display_mode) {
            continue;
        }
        if (listed_on(page(), field)) {
            add_field_row(rows, field, options);
        }
    }
}

/** Appends the row that resets every enhanced setting to the original console fidelity. */
void OptionsMenu::add_enhanced_reset(std::vector<Row> &rows) {
    add(rows, "Reset to PS2 Fidelity", confirm_ ? "Confirm again" : "", [this](int) {
        if (confirm_) {
            TsOptions defaults;
            defaults.render_scale = dfs::sys::kRenderScaleNativePercent;
            const auto current = staged();
            defaults.base_version = current.base_version;
            defaults.memory_card_1 = current.memory_card_1;
            defaults.memory_card_2 = current.memory_card_2;
            defaults.devices = current.devices;
            defaults.plugged = current.plugged;
            defaults.automatic = current.automatic;
            defaults.bindings = current.bindings;
            stage(defaults);
        }
        confirm_ = !confirm_;
    });
}

/** Appends the rows that assign a device and a plug state to each player. */
void OptionsMenu::add_assign_rows(std::vector<Row> &rows, const TsOptions &options) {
    const bool assignable = context_ == OptionsContext::Main;
    for (int player = 0; player < kPlayerCount; ++player) {
        const std::string number = std::to_string(player + 1);
        add(rows, "Player " + number, device_name(assigned_device(options, player)),
            [this, player](int direction) {
                auto next = staged();
                int &device = next.devices[ix(player)];
                int count = static_cast<int>(devices_.size());
                device =
                    (std::clamp(device + 1, 0, count) + direction + count + 1) % (count + 1) - 1;
                for (int other = 0; other < kPlayerCount; ++other) {
                    if (other != player && next.devices[ix(other)] == device) {
                        next.devices[ix(other)] = -1;
                    }
                }
                stage(next);
            },
            {assignable && !options.automatic, true});
        add(rows, "Player " + number + " Plug", options.plugged[ix(player)] ? "On" : "Off",
            [this, player](int) {
                auto next = staged();
                next.plugged[ix(player)] = !next.plugged[ix(player)];
                stage(next);
            },
            {assignable, true});
    }
    add(rows, "Identify Player", std::to_string(player_ + 1),
        [this](int direction) { player_ = (player_ + direction + kPlayerCount) % kPlayerCount; },
        {assignable, true});
    add(
        rows, "Identify Device", device_name(assigned_device(options, player_)),
        [this, device = assigned_device(options, player_)](int) {
            error_ = vibrate ? vibrate(device, kIdentifyRumblePercent) : kNoVibration;
        },
        assignable);
    add(
        rows, "Reset Assignments", "",
        [this](int) {
            auto next = staged();
            next.devices = TsOptions{}.devices;
            next.plugged = TsOptions{}.plugged;
            next.automatic = TsOptions{}.automatic;
            stage(next);
        },
        assignable);
}

/** Appends the gamepad rows that are not table fields: the vibration test. */
void OptionsMenu::add_gamepad_rows(std::vector<Row> &rows, const TsOptions &options) {
    add(
        rows, "Test Vibration", "",
        [this, device = assigned_device(options, 0), options](int) {
            error_ = vibrate ? vibrate(device, options.rumble_power) : kNoVibration;
        },
        options.rumble);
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
    add(rows, "Change Binding", capture_ ? "Press an input" : value,
        [this](int) { capture_ = true; });
    add(rows, "Clear Binding", "", [this](int) {
        capture_ = true;
        capture(0);
    });
    add(rows, "Reset Bindings", "", [this](int) {
        auto next = staged();
        next.bindings[ix(scheme_)] = TsOptions{}.bindings[ix(scheme_)];
        stage(next);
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

/** Builds the rows of the current page from the staged options. */
std::vector<OptionsMenu::Row> OptionsMenu::build_rows() {
    const auto options = staged();
    std::vector<Row> rows;
    if (page() == Page::Apply) {
        add(rows, "YES", "", [this](int) { resolve(true); });
        add(rows, "NO", "", [this](int) { resolve(false); });
        return rows;
    }
    add_navigation(rows);
    add_field_rows(rows, options);
    if (page() == Page::Enhanced) {
        add_enhanced_reset(rows);
    }
    if (page() == Page::Assign) {
        add_assign_rows(rows, options);
    }
    if (page() == Page::Gamepad) {
        add_gamepad_rows(rows, options);
    }
    if (page() == Page::Bindings) {
        add_binding_rows(rows, options);
    }
    if (page() != Page::Root) {
        add(rows, dirty() ? "Go Back*" : "Go Back", "", [this](int) { leave(); });
    }
    return rows;
}

/** Builds the rows of the current page for the pointer layer to draw. */
std::vector<OptionsRow> OptionsMenu::rows() {
    auto entries = build_rows();
    return {entries.begin(), entries.end()};
}

/** Stores the pressed input in the selected binding slot while a capture is waiting. */
void OptionsMenu::capture(int code) {
    if (!capture_) {
        return;
    }
    capture_ = false;
    auto next = staged();
    next.bindings[ix(scheme_)][ix(action_)][ix(slot_)] = code;
    stage(next);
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

/** Opens the menu at its root page, unless it is open or the context is unavailable. */
void OptionsMenu::open(OptionsContext context) {
    if (open_ || context == OptionsContext::Unavailable) {
        return;
    }
    open_ = true;
    context_ = context;
    path_ = {{Page::Root}};
    staged_.reset();
}

/** Closes the menu and drops any staged edit and pending confirmation. */
void OptionsMenu::close() {
    open_ = false;
    staged_.reset();
    capture_ = confirm_ = false;
}

/** Steps back out of a confirmation, the apply page, a sub page or the menu itself. */
void OptionsMenu::step_back() {
    if (confirm_) {
        confirm_ = false;
    } else if (page() == Page::Apply) {
        path_.pop_back();
    } else if (path_.size() > 1) {
        leave();
    } else {
        close();
    }
}

/** Runs the action of the selected row and keeps the selection inside the rebuilt rows. */
void OptionsMenu::activate(OptionsKey key, const Row &entry) {
    if (key != OptionsKey::Confirm) {
        confirm_ = false;
    }
    if (key == OptionsKey::Confirm || !entry.value.empty()) {
        entry.action(key == OptionsKey::Left ? -1 : 1);
    }
    if (!open_ || path_.empty()) {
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

/** Applies one menu key to the selected row, the page path or the pending confirmation. */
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
    if (confirm_ && (key == OptionsKey::Left || key == OptionsKey::Right)) {
        confirm_ = false;
        return;
    }
    const auto entries = build_rows();
    if (entries.empty()) {
        return;
    }
    auto &selection = path_.back().selection;
    selection = std::min(selection, entries.size() - 1);
    if (key == OptionsKey::Up || key == OptionsKey::Down) {
        selection = stepped_selection(selection, key, entries.size());
        confirm_ = false;
    } else if (entries[selection].enabled) {
        activate(key, entries[selection]);
    }
}

/** Moves the selection to a row the pointer hovers. */
void OptionsMenu::focus(size_t row) {
    if (!capture_ && row < build_rows().size() && row != selected()) {
        path_.back().selection = row;
        confirm_ = false;
    }
}

/** Reports once that the player confirmed quitting the game. */
bool OptionsMenu::take_quit() {
    return std::exchange(quit_, false);
}
