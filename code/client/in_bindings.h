// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <string>

struct InputOptions {
    int automatic;
    static constexpr int default_binding = 65535;
    int look_sensitivity, invert_look, curve, stick_layout, move_deadzone, look_deadzone, rumble,
        rumble_power;
    int mouse_sensitivity, invert_y, raw_input, acceleration, accel_strength, smoothing,
        vertical_ratio;
    int walk_mode, weapon_wheel, number_keys;
    std::array<int, 4> devices{-1, -1, -1, -1};
    std::array<bool, 4> plugged{true, true, true, true};
    std::array<std::array<std::array<int, 2>, 16>, 2> bindings{};
    bool operator==(const InputOptions &) const = default;
};

namespace binding {
// Keyboard codes use USB scancodes. Other inputs have disjoint ranges in settings.
constexpr int mouse = 512, wheel_up = 768, wheel_down = 769;
constexpr int pad = 1024, lt = 1280, rt = 1281, trigger_threshold = 10000;
constexpr int walk = 226;
enum Key {
    Enter = 40,
    Esc,
    Backspace,
    Tab,
    Space,
    Right = 79,
    Left,
    Down,
    Up,
    KeypadEnter = 88,
    LeftCtrl = 224,
    LeftShift,
    RightCtrl = 228,
    RightShift
};
enum Button { A = pad, B, X, Y, Back, Guide, Start, L3, R3, LB, RB, DUp, DDown, DLeft, DRight };
struct StickAxis {
    int negative, positive, source;
};
extern const std::array<StickAxis, 4> sticks;
using Codes = std::array<int, 3>;
const Codes &defaults(unsigned scheme, unsigned action);
std::string name(int code);

constexpr int left_trigger = 30, right_trigger = 31;
struct Sample {
    std::span<const bool> keys, mouse_buttons;
    std::span<const float, 2> mouse_look;
    bool wheel_up, wheel_down, walk, keyboard_active, gamepad;
    uint32_t held;
    int16_t axes[4]{};
};
void apply(const InputOptions &options, const Sample &sample);
float axis(int16_t raw, int deadzone);
void mouse_motion(const InputOptions &options, const int (&motion)[2], bool use_mouse,
                  float (&look)[2]);
} // namespace binding
