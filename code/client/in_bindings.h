// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <string>

/** How many players keep a device assignment and a plug state. */
inline constexpr size_t kInputPlayers = 4;
/** How many actions each binding scheme lists. */
inline constexpr size_t kBindableActions = 16;
/** How many stick axes the guest pad has: right x, right y, left x and left y. */
inline constexpr size_t kStickAxisCount = 4;
/** How many default codes one action lists. */
inline constexpr size_t kDefaultCodeSlots = 3;

/** The input settings of the options menu: sensitivities, dead zones, devices and key bindings. */
struct InputOptions {
    int automatic{};
    static constexpr int default_binding = 65535;
    int look_sensitivity{}, invert_look{}, curve{}, stick_layout{}, move_deadzone{},
        look_deadzone{}, rumble{}, rumble_power{};
    int mouse_sensitivity{}, invert_y{}, raw_input{}, acceleration{}, accel_strength{}, smoothing{},
        vertical_ratio{};
    int walk_mode{}, weapon_wheel{}, number_keys{};
    std::array<int, kInputPlayers> devices{-1, -1, -1, -1};
    std::array<bool, kInputPlayers> plugged{true, true, true, true};
    std::array<std::array<std::array<int, 2>, kBindableActions>, 2> bindings{};
    bool operator==(const InputOptions &) const = default;
};

namespace binding {
// Keyboard codes use USB scancodes. Other inputs have disjoint ranges in settings.
constexpr int mouse = 512, wheel_up = 768, wheel_down = 769;
constexpr int pad = 1024, lt = 1280, rt = 1281, trigger_threshold = 10000;
constexpr int walk = 226;
/** The keyboard scancodes the menu and the default bindings name. */
enum Key {
    Enter = 40,
    Esc = 41,
    Backspace = 42,
    Tab = 43,
    Space = 44,
    Right = 79,
    Left = 80,
    Down = 81,
    Up = 82,
    KeypadEnter = 88,
    LeftCtrl = 224,
    LeftShift = 225,
    RightCtrl = 228,
    RightShift = 229
};
/** The gamepad buttons in the order SDL numbers them, offset into the pad code range. */
enum Button { A = pad, B, X, Y, Back, Guide, Start, L3, R3, LB, RB, DUp, DDown, DLeft, DRight };
/** The two keys and the pad axis that drive one stick axis. */
struct StickAxis {
    int negative, positive, source;
};
/** The four stick axes in guest order: right x, right y, left x, left y. */
extern const std::array<StickAxis, kStickAxisCount> sticks;
/** The default codes of one action. Unused slots are zero. */
using Codes = std::array<int, kDefaultCodeSlots>;
/** The default codes of an action for the keyboard scheme zero or the gamepad scheme one. */
const Codes &defaults(unsigned scheme, unsigned action);
/** The label the menu shows for a binding code. */
std::string name(int code);

/** The pad button bits that stand for the two analog triggers in a held mask. */
constexpr int left_trigger = 30, right_trigger = 31;
/** One poll of the host devices for a player: keys, mouse, pad buttons and axes. */
struct Sample {
    std::span<const bool> keys, mouse_buttons;
    std::span<const float, 2> mouse_look;
    bool wheel_up, wheel_down, walk, keyboard_active, gamepad;
    uint32_t held;
    int16_t axes[kStickAxisCount]{};
};
/** Turns a sample into the guest's pad buttons and axes through the player's options. */
void apply(const InputOptions &options, const Sample &sample);
/** Scales a raw axis to minus one through one with the dead zone in percent removed. */
float axis(int16_t raw, int deadzone);
/** Turns relative mouse motion into the smoothed look vector the right stick presents. */
void mouse_motion(const InputOptions &options, const int (&motion)[2], bool use_mouse,
                  float (&look)[2]);
} // namespace binding
