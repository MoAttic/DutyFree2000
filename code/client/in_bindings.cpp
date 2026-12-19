// SPDX-License-Identifier: GPL-3.0-or-later
#include "in_public.h"
#include "sys/sys_public.h"
#include <algorithm>
#include <cmath>

namespace binding {
// SDL uses USB HID keyboard usages even when the keyboard layout changes.
constexpr int letter(char key) {
    return 4 + key - 'A';
}
const std::array<StickAxis, 4> sticks{{{letter('J'), letter('L'), 2},
                                       {letter('I'), letter('K'), 3},
                                       {letter('A'), letter('D'), 0},
                                       {letter('W'), letter('S'), 1}}};

const Codes &defaults(unsigned scheme, unsigned action) {
    // Rows follow options_actions. Gamepad offsets follow SDL_GameControllerButton.
    static constexpr Codes keyboard[] = {{Tab},
                                         {},
                                         {},
                                         {Esc, letter('P')},
                                         {Up},
                                         {Right},
                                         {Down},
                                         {Left},
                                         {wheel_up, letter('Q')},
                                         {wheel_down, letter('E')},
                                         {mouse + 3, LeftShift, RightShift},
                                         {mouse + 1, LeftCtrl, RightCtrl},
                                         {letter('V')},
                                         {letter('C'), Backspace},
                                         {Space, Enter, KeypadEnter},
                                         {letter('R'), letter('F')}};
    static constexpr Codes gamepad[] = {{Back},  {L3},    {R3}, {Start}, {DUp}, {DRight},
                                        {DDown}, {DLeft}, {LB}, {RB},    {lt},  {rt},
                                        {Y},     {B},     {A},  {X}};
    return scheme ? gamepad[action] : keyboard[action];
}

std::string name(int code) {
    static constexpr const char *buttons[] = {
        "A",           "B",    "X",        "Y",        "Back",     "Guide",      "Start",
        "L3",          "R3",   "LB",       "RB",       "D-Pad Up", "D-Pad Down", "D-Pad Left",
        "D-Pad Right", "Misc", "Paddle 1", "Paddle 2", "Paddle 3", "Paddle 4",   "Touchpad"};
    if (code >= pad && code < pad + int(std::size(buttons)))
        return buttons[code - pad];
    if (code >= 4 && code <= 29)
        return std::string(1, char('A' + code - 4));
    switch (code) {
    case 0:
        return "Empty";
    case Enter:
        return "Enter";
    case Esc:
        return "Esc";
    case Backspace:
        return "Backspace";
    case Tab:
        return "Tab";
    case Space:
        return "Space";
    case Right:
        return "Right";
    case Left:
        return "Left";
    case Down:
        return "Down";
    case Up:
        return "Up";
    case KeypadEnter:
        return "KP Enter";
    case LeftCtrl:
        return "LCtrl";
    case LeftShift:
        return "LShift";
    case RightCtrl:
        return "RCtrl";
    case RightShift:
        return "RShift";
    case walk:
        return "LAlt";
    case mouse + 1:
        return "LMB";
    case mouse + 2:
        return "MMB";
    case mouse + 3:
        return "RMB";
    case wheel_up:
        return "Wheel Up";
    case wheel_down:
        return "Wheel Down";
    case lt:
        return "LT";
    case rt:
        return "RT";
    }
    if (code > mouse && code < wheel_up)
        return "Mouse " + std::to_string(code - mouse);
    if (auto key = dfs::sys::key_name(code); !key.empty())
        return key;
    return "Unknown";
}
} // namespace binding

static uint8_t axis_byte(float value) {
    return static_cast<uint8_t>(128 + value * (value < 0 ? 128 : 127));
}

float binding::axis(int16_t raw, int deadzone) {
    float value = raw / (raw < 0 ? 32768.0f : 32767.0f);
    const float cutoff = std::clamp(deadzone, 0, 99) / 100.0f;
    return std::copysign(std::max(0.0f, (std::abs(value) - cutoff) / (1 - cutoff)), value);
}

void binding::mouse_motion(const InputOptions &options, const int (&motion)[2], bool use_mouse,
                           float (&look)[2]) {
    for (int i = 0; i < 2; ++i) {
        float value = use_mouse ? motion[i] * options.mouse_sensitivity / 3200.0f : 0;
        if (options.acceleration)
            value *= 1.0f + std::min(std::abs(value), 1.0f) * options.accel_strength / 100.0f;
        if (i == 1)
            value *= options.vertical_ratio / (options.invert_y ? -100.0f : 100.0f);
        const float smoothing = use_mouse ? options.smoothing / 110.0f : 0;
        look[i] = value * (1 - smoothing) + look[i] * smoothing;
        if (std::abs(look[i]) < 0.005f)
            look[i] = 0;
    }
}

void binding::apply(const InputOptions &options, const Sample &s) {
    const bool keyboard_active = s.keyboard_active;
    auto down = [&](int key) {
        return keyboard_active && key > 0 && size_t(key) < s.keys.size() && s.keys[key];
    };
    auto pressed = [&](int code) {
        if (code <= 0)
            return false;
        if (code < binding::mouse)
            return down(code);
        if (code < binding::wheel_up)
            return keyboard_active && size_t(code - mouse) < s.mouse_buttons.size() &&
                   s.mouse_buttons[code - mouse];
        if (code == binding::wheel_up)
            return keyboard_active && s.wheel_up;
        if (code == binding::wheel_down)
            return keyboard_active && s.wheel_down;
        int button = code - binding::pad;
        if (code == binding::lt)
            button = left_trigger;
        else if (code == binding::rt)
            button = right_trigger;
        else if (button < 0 || button >= left_trigger)
            return false;
        return s.gamepad && (s.held & (1u << button));
    };
    for (unsigned action = 0; action < 16; ++action) {
        bool active = false;
        for (unsigned scheme = 0; scheme < options.bindings.size(); ++scheme) {
            if (scheme ? !s.gamepad : !keyboard_active)
                continue;
            for (int code : options.bindings[scheme][action]) {
                if (code == InputOptions::default_binding) {
                    const auto &inputs = binding::defaults(scheme, action);
                    active |= std::any_of(inputs.begin(), inputs.end(), pressed);
                } else
                    active |= pressed(code);
            }
        }
        pad_host_button(action, active);
    }
    for (int i = 0; i < 4; ++i) {
        const auto &stick = binding::sticks[i];
        float value = down(stick.negative) ? -1 : down(stick.positive) ? 1 : 0;
        if (s.gamepad && value == 0) {
            int source = options.stick_layout ? i : stick.source;
            auto raw = s.axes[source];
            float adjusted = axis(raw, i < 2 ? options.look_deadzone : options.move_deadzone);
            if (i < 2) {
                if (options.curve == 1)
                    adjusted *= std::abs(adjusted);
                if (options.curve == 2)
                    adjusted = std::copysign(std::sqrt(std::abs(adjusted)), adjusted);
                adjusted *= options.look_sensitivity / 100.0f;
            }
            value = adjusted;
        }
        if (i == 1 && options.invert_look)
            value = -value;
        if (keyboard_active) {
            if (i < 2 && s.mouse_look[i] != 0)
                value = s.mouse_look[i];
            if (i >= 2 && (options.walk_mode ? s.walk : down(binding::walk)))
                value *= 0.5f;
        }
        pad_host_axis(i, axis_byte(std::clamp(value, -1.0f, 1.0f)));
    }
}
