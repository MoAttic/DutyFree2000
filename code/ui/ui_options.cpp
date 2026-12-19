// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui_options.h"
#include <algorithm>
#include <utility>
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

const std::vector<OptionsField> &options_fields() {
    static const std::vector<OptionsField> fields = {
        CHOICE(Display, display_mode, "Display Mode", 0, "Windowed", "Borderless", "Fullscreen"),
        CHOICE(Display, resolution, "Resolution", 0, "Auto", "640x480", "1280x720", "1920x1080"),
        RANGE(Display, render_scale, "Render Scale", 100, 50, 200, 25),
        TOGGLE(Display, unlock, "Frame Rate Unlock", 0),
        CHOICE(Display, cap_policy, "Frame Cap", 0, "Auto", "Fixed", "Max"),
        RANGE(Display, cap_hz, "Fixed Cap Hz", 60, 30, 240, 15),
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
        RANGE(Sound, master, "Master Volume", 100, 0, 100, 5),
        RANGE(Sound, music, "Music Volume", 100, 0, 100, 5),
        RANGE(Sound, sfx, "SFX Volume", 100, 0, 100, 5),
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
    return fields;
}
#undef TOGGLE
#undef CHOICE
#undef RANGE

const std::array<const char *, 16> &options_actions() {
    static const std::array<const char *, 16> names{
        "Select", "L3", "R3", "Start", "Up",       "Right",  "Down",  "Left",
        "L2",     "R2", "L1", "R1",    "Triangle", "Circle", "Cross", "Square"};
    return names;
}

TsOptions::TsOptions() {
    for (const auto &field : options_fields())
        this->*field.member = field.initial;
    for (auto &scheme : bindings)
        for (auto &action : scheme)
            action[0] = default_binding;
}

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
                                            "APPLY CHANGES?"};
    return names[static_cast<int>(page)];
}

OptionsStyle OptionsMenu::style() const {
    if (context_ == OptionsContext::Main)
        return {0x122036ff, 0x49cdefff, true};
    return {0x161a20e8, 0xe6ad58ff, false};
}

std::string OptionsMenu::title() const {
    if (page() != Page::Root)
        return page_name(page());
    return context_ == OptionsContext::Pause ? "Pause Options" : "Main Options";
}

void OptionsMenu::stage(const TsOptions &options) {
    if (options == store_.effective())
        staged_.reset();
    else
        staged_ = options;
}

void OptionsMenu::leave() {
    confirm_ = false;
    if (dirty())
        path_.push_back({Page::Apply});
    else {
        staged_.reset();
        path_.pop_back();
    }
}

void OptionsMenu::resolve(bool apply) {
    path_.pop_back();
    if (apply && dirty()) {
        error_ = store_.request(*staged_);
        if (!error_.empty())
            return;
    }
    staged_.reset();
    path_.pop_back();
}

std::vector<OptionsMenu::Row> OptionsMenu::build_rows() {
    const auto options = staged();
    std::vector<Row> rows;
    auto add = [&](std::string label, std::string value, std::function<void(int)> action,
                   bool enabled = true, bool adjustable = false) {
        rows.push_back(
            {{std::move(label), std::move(value), enabled, adjustable}, std::move(action)});
    };
    auto pages = [&](std::initializer_list<Page> children) {
        for (Page child : children)
            add(page_name(child), "", [this, child](int) { path_.push_back({child}); });
    };
    const bool assignable = context_ == OptionsContext::Main;
    switch (page()) {
    case Page::Root:
        pages({Page::Video, Page::Sound, Page::Control, Page::Game, Page::Enhanced, Page::Cheats});
        if (assignable)
            add("QUIT GAME", confirm_ ? "Confirm again" : "", [this](int) {
                quit_ = confirm_;
                confirm_ = !confirm_;
            });
        break;
    case Page::Video:
        pages({Page::Display, Page::Graphics, Page::Interface});
        break;
    case Page::Control:
        pages({Page::Assign, Page::Configure, Page::Bindings});
        break;
    case Page::Configure:
        pages({Page::Gamepad, Page::Mouse, Page::Keyboard});
        break;
    case Page::Game:
        pages({Page::General, Page::Hardware});
        break;
    case Page::Enhanced:
        pages({Page::EnhancedVideo, Page::EnhancedInterface});
        break;
    case Page::Apply:
        add("YES", "", [this](int) { resolve(true); });
        add("NO", "", [this](int) { resolve(false); });
        return rows;
    default:
        break;
    }

    auto field_row = [&](const OptionsField &field) {
        const int current = options.*field.member;
        auto value = field.choices.empty() ? std::to_string(current)
                                           : field.choices[static_cast<size_t>(std::clamp(
                                                 current, 0, int(field.choices.size()) - 1))];
        if (field.member == &TsOptions::fov && current == 0)
            value = "Original";
        add(
            field.label, value,
            [this, field = &field](int direction) {
                auto next = staged();
                int &number = next.*field->member;
                number += direction * field->step;
                if (number > field->max)
                    number = field->min;
                if (number < field->min)
                    number = field->max;
                stage(next);
            },
            (page() != Page::Assign || assignable) && field.min != field.max &&
                (field.member != &TsOptions::cap_hz || options.cap_policy == 1),
            true);
    };
    for (const auto &field : options_fields()) {
        if (platform_ == OptionsPlatform::Mobile && field.member == &TsOptions::display_mode)
            continue;
        // Enhanced Video and Enhanced Interface also list the options that live on other pages.
        const auto member = field.member;
        const bool enhanced_video =
            page() == Page::EnhancedVideo &&
            (member == &TsOptions::widescreen || member == &TsOptions::fov ||
             member == &TsOptions::unlock || member == &TsOptions::render_scale);
        const bool enhanced_interface =
            page() == Page::EnhancedInterface && member == &TsOptions::fps;
        if (field.page == page() || enhanced_video || enhanced_interface)
            field_row(field);
    }

    if (page() == Page::Enhanced)
        add("Reset to PS2 Fidelity", confirm_ ? "Confirm again" : "", [this](int) {
            if (confirm_) {
                TsOptions defaults;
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
    const auto assigned = [&](int player) {
        if (!options.automatic)
            return options.devices[player];
        if (player == 0 && devices_.size() == 1)
            return 0;
        return player + 1;
    };
    const auto device_name = [&](int device) -> std::string {
        return device >= 0 && size_t(device) < devices_.size() ? devices_[device] : "Unassigned";
    };
    if (page() == Page::Assign) {
        for (int player = 0; player < 4; ++player) {
            const std::string number = std::to_string(player + 1);
            add(
                "Player " + number, device_name(assigned(player)),
                [this, player](int direction) {
                    auto next = staged();
                    int &device = next.devices[player];
                    int count = static_cast<int>(devices_.size());
                    device =
                        (std::clamp(device + 1, 0, count) + direction + count + 1) % (count + 1) -
                        1;
                    for (int other = 0; other < 4; ++other)
                        if (other != player && next.devices[other] == device)
                            next.devices[other] = -1;
                    stage(next);
                },
                assignable && !options.automatic, true);
            add(
                "Player " + number + " Plug", options.plugged[player] ? "On" : "Off",
                [this, player](int) {
                    auto next = staged();
                    next.plugged[player] = !next.plugged[player];
                    stage(next);
                },
                assignable, true);
        }
        add(
            "Identify Player", std::to_string(player_ + 1),
            [this](int direction) { player_ = (player_ + direction + 4) % 4; }, assignable, true);
        add(
            "Identify Device", device_name(assigned(player_)),
            [this, device = assigned(player_)](int) {
                error_ = vibrate ? vibrate(device, 100) : "Vibration is unavailable";
            },
            assignable);
        add(
            "Reset Assignments", "",
            [this](int) {
                auto next = staged();
                next.devices = TsOptions{}.devices;
                next.plugged = TsOptions{}.plugged;
                next.automatic = TsOptions{}.automatic;
                stage(next);
            },
            assignable);
    }
    if (page() == Page::Gamepad)
        add(
            "Test Vibration", "",
            [this, device = assigned(0), options](int) {
                error_ =
                    vibrate ? vibrate(device, options.rumble_power) : "Vibration is unavailable";
            },
            options.rumble);
    if (page() == Page::Bindings) {
        add(
            "Scheme", scheme_ == 0 ? "Keyboard and Mouse" : "Gamepad",
            [this](int) { scheme_ = 1 - scheme_; }, true, true);
        add(
            "Action", options_actions()[action_],
            [this](int direction) { action_ = (action_ + direction + 16) % 16; }, true, true);
        add("Slot", std::to_string(slot_ + 1), [this](int) { slot_ = 1 - slot_; }, true, true);
        int code = options.bindings[scheme_][action_][slot_];
        std::string value;
        if (code == TsOptions::default_binding) {
            for (int input : binding::defaults(scheme_, action_)) {
                if (!input)
                    continue;
                if (!value.empty())
                    value += ", ";
                value += binding::name(input);
            }
        } else
            value = binding::name(code);
        if (value.empty())
            value = "Empty";
        add("Change Binding", capture_ ? "Press an input" : value,
            [this](int) { capture_ = true; });
        add("Clear Binding", "", [this](int) {
            capture_ = true;
            capture(0);
        });
        add("Reset Bindings", "", [this](int) {
            auto next = staged();
            next.bindings[scheme_] = TsOptions{}.bindings[scheme_];
            stage(next);
        });
        if (scheme_ == 0) {
            auto keys = [](int horizontal) {
                const auto &x = binding::sticks[horizontal], &y = binding::sticks[horizontal + 1];
                return binding::name(y.negative) + binding::name(x.negative) +
                       binding::name(y.positive) + binding::name(x.positive);
            };
            add("Move", keys(2), {}, false);
            add("Look", "Mouse or " + keys(0), {}, false);
            add("Walk", binding::name(binding::walk), {}, false);
        } else {
            add("Move", options.stick_layout ? "Right Stick" : "Left Stick", {}, false);
            add("Look", options.stick_layout ? "Left Stick" : "Right Stick", {}, false);
        }
    }
    if (page() != Page::Root)
        add(dirty() ? "Go Back*" : "Go Back", "", [this](int) { leave(); });
    return rows;
}

std::vector<OptionsRow> OptionsMenu::rows() {
    auto entries = build_rows();
    return {entries.begin(), entries.end()};
}

void OptionsMenu::capture(int code) {
    if (!capture_)
        return;
    capture_ = false;
    auto next = staged();
    next.bindings[scheme_][action_][slot_] = code;
    stage(next);
}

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

void OptionsMenu::open(OptionsContext context) {
    if (open_ || context == OptionsContext::Unavailable)
        return;
    open_ = true;
    context_ = context;
    path_ = {{Page::Root}};
    staged_.reset();
}

void OptionsMenu::close() {
    open_ = false;
    staged_.reset();
    capture_ = confirm_ = false;
}

void OptionsMenu::step(OptionsKey key) {
    if (!open_ || key == OptionsKey::None)
        return;
    error_.clear();
    if (capture_) {
        if (key == OptionsKey::Back)
            capture_ = false;
        return;
    }
    if (key == OptionsKey::Back) {
        if (confirm_)
            confirm_ = false;
        else if (page() == Page::Apply)
            path_.pop_back();
        else if (path_.size() > 1)
            leave();
        else
            close();
        return;
    }
    if (confirm_ && (key == OptionsKey::Left || key == OptionsKey::Right)) {
        confirm_ = false;
        return;
    }
    auto entries = build_rows();
    if (entries.empty())
        return;
    auto &selection = path_.back().selection;
    if (selection >= entries.size())
        selection = entries.size() - 1;
    if (key == OptionsKey::Up || key == OptionsKey::Down) {
        selection =
            (selection + entries.size() + (key == OptionsKey::Up ? -1 : 1)) % entries.size();
        confirm_ = false;
    } else if (entries[selection].enabled) {
        if (key != OptionsKey::Confirm)
            confirm_ = false;
        if (key == OptionsKey::Confirm || !entries[selection].value.empty())
            entries[selection].action(key == OptionsKey::Left ? -1 : 1);
        if (open_ && !path_.empty()) {
            const auto after = build_rows();
            if (!after.empty() && path_.back().selection >= after.size())
                path_.back().selection = after.size() - 1;
        }
    }
}

void OptionsMenu::focus(size_t row) {
    if (!capture_ && row < build_rows().size() && row != selected()) {
        path_.back().selection = row;
        confirm_ = false;
    }
}

bool OptionsMenu::take_quit() {
    return std::exchange(quit_, false);
}
