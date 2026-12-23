// SPDX-License-Identifier: GPL-3.0-or-later
// Key and pad bindings: the defaults, their menu names and the turn from host input to guest pad.
#include "in_public.h"
#include "sys/sys_public.h"
#include <algorithm>
#include <cmath>
#include <utility>

namespace binding {
namespace {
constexpr unsigned kActionCount = 16;
constexpr int kStickCount = 4;
constexpr int kLookSticks = 2;
constexpr int kKeyLetterBase = 4;
constexpr int kKeyLetterLast = 29;
constexpr float kPercent = 100.0f;
constexpr float kWalkScale = 0.5f;
constexpr float kAxisNegativeRange = 32768.0f;
constexpr float kAxisPositiveRange = 32767.0f;
constexpr float kLookDeadband = 0.005f;
constexpr float kMouseCounts = 3200.0f;
constexpr float kSmoothingDivisor = 110.0f;
constexpr float kByteCenter = 128.0f;
constexpr float kBytePositiveRange = 127.0f;
constexpr int kDeadzoneMax = 99;
constexpr int kCurveSquare = 1;
constexpr int kCurveRoot = 2;

/** A binding code and the label the menu shows for it. */
struct CodeLabel {
    int code;
    const char *label;
};

/** The labels of the codes that have a fixed name. */
constexpr std::array<CodeLabel, 23> kCodeLabels = {{{0, "Empty"},
                                                    {Enter, "Enter"},
                                                    {Esc, "Esc"},
                                                    {Backspace, "Backspace"},
                                                    {Tab, "Tab"},
                                                    {Space, "Space"},
                                                    {Right, "Right"},
                                                    {Left, "Left"},
                                                    {Down, "Down"},
                                                    {Up, "Up"},
                                                    {KeypadEnter, "KP Enter"},
                                                    {LeftCtrl, "LCtrl"},
                                                    {LeftShift, "LShift"},
                                                    {RightCtrl, "RCtrl"},
                                                    {RightShift, "RShift"},
                                                    {walk, "LAlt"},
                                                    {mouse + 1, "LMB"},
                                                    {mouse + 2, "MMB"},
                                                    {mouse + 3, "RMB"},
                                                    {wheel_up, "Wheel Up"},
                                                    {wheel_down, "Wheel Down"},
                                                    {lt, "LT"},
                                                    {rt, "RT"}}};

/** The USB scancode of a letter key. SDL uses HID usages even when the keyboard layout changes. */
constexpr int letter(char key) noexcept {
    return kKeyLetterBase + key - 'A';
}

/** Scales a stick position in byte units from a float in minus one through one. */
uint8_t axis_byte(float value) {
    return static_cast<uint8_t>(kByteCenter +
                                value * (value < 0 ? kByteCenter : kBytePositiveRange));
}

/** Reads a polled sample as the pressed state of keys, mouse buttons and pad buttons. */
class Probe {
  public:
    /** Wraps a sample for the lifetime of one apply call. */
    explicit Probe(const Sample &sample) : s_(sample) {}

    /** True while the keyboard is the active device and a scancode is held. */
    bool down(int key) const {
        return s_.keyboard_active && key > 0 && size_t(key) < s_.keys.size() &&
               s_.keys[static_cast<size_t>(key)];
    }

    /** True while the input a binding code names is held, whatever device it is on. */
    bool pressed(int code) const {
        if (code <= 0) {
            return false;
        }
        if (code < mouse) {
            return down(code);
        }
        if (code < wheel_up) {
            const auto button = static_cast<size_t>(code - mouse);
            return s_.keyboard_active && button < s_.mouse_buttons.size() &&
                   s_.mouse_buttons[button];
        }
        if (code == wheel_up) {
            return s_.keyboard_active && s_.wheel_up;
        }
        if (code == wheel_down) {
            return s_.keyboard_active && s_.wheel_down;
        }
        return pad_pressed(code);
    }

  private:
    /** True while the pad button or trigger of a pad range code is held. */
    bool pad_pressed(int code) const {
        int button = code - pad;
        if (code == lt) {
            button = left_trigger;
        } else if (code == rt) {
            button = right_trigger;
        } else if (button < 0 || button >= left_trigger) {
            return false;
        }
        return s_.gamepad && (s_.held & (1u << button)) != 0u;
    }

    const Sample &s_;
};

/** True while any binding of an action, or its default when it keeps the default, is held. */
bool action_active(const InputOptions &options, const Sample &s, const Probe &probe,
                   unsigned action) {
    bool active = false;
    for (unsigned scheme = 0; scheme < options.bindings.size(); ++scheme) {
        if (scheme != 0 ? !s.gamepad : !s.keyboard_active) {
            continue;
        }
        for (const int code : options.bindings[scheme][action]) {
            if (code == InputOptions::default_binding) {
                const Codes &inputs = defaults(scheme, action);
                active |= std::any_of(inputs.begin(), inputs.end(),
                                      [&probe](int c) { return probe.pressed(c); });
            } else {
                active |= probe.pressed(code);
            }
        }
    }
    return active;
}

/** Applies the response curve and sensitivity of the look sticks to an adjusted stick value. */
float shape_look(const InputOptions &options, float adjusted) {
    if (options.curve == kCurveSquare) {
        adjusted *= std::abs(adjusted);
    }
    if (options.curve == kCurveRoot) {
        adjusted = std::copysign(std::sqrt(std::abs(adjusted)), adjusted);
    }
    return adjusted * (static_cast<float>(options.look_sensitivity) / kPercent);
}

/** The value of a stick axis from the gamepad, with its dead zone and look shaping. */
float gamepad_stick(const InputOptions &options, const Sample &s, int stick_index) {
    const StickAxis &stick = sticks[static_cast<size_t>(stick_index)];
    const int source = options.stick_layout != 0 ? stick_index : stick.source;
    const bool look = stick_index < kLookSticks;
    const float adjusted =
        axis(s.axes[source], look ? options.look_deadzone : options.move_deadzone);
    return look ? shape_look(options, adjusted) : adjusted;
}

/** The value of one stick axis for a sample: keys first, then the pad, then the mouse and walk. */
float stick_value(const InputOptions &options, const Sample &s, const Probe &probe,
                  int stick_index) {
    const StickAxis &stick = sticks[static_cast<size_t>(stick_index)];
    float value = probe.down(stick.negative) ? -1.0f : probe.down(stick.positive) ? 1.0f : 0.0f;
    if (s.gamepad && value == 0.0f) {
        value = gamepad_stick(options, s, stick_index);
    }
    if (stick_index == 1 && options.invert_look != 0) {
        value = -value;
    }
    if (!s.keyboard_active) {
        return value;
    }
    if (stick_index < kLookSticks && s.mouse_look[static_cast<size_t>(stick_index)] != 0.0f) {
        value = s.mouse_look[static_cast<size_t>(stick_index)];
    }
    if (stick_index >= kLookSticks && (options.walk_mode != 0 ? s.walk : probe.down(walk))) {
        value *= kWalkScale;
    }
    return value;
}
} // namespace

/** The right x, right y, left x and left y sticks with their keys and pad sources. */
const std::array<StickAxis, kStickAxisCount> sticks = {{{letter('J'), letter('L'), 2},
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
    return scheme != 0 ? gamepad[action] : keyboard[action];
}

std::string name(int code) {
    static constexpr std::array<const char *, 21> buttons = {
        "A",           "B",    "X",        "Y",        "Back",     "Guide",      "Start",
        "L3",          "R3",   "LB",       "RB",       "D-Pad Up", "D-Pad Down", "D-Pad Left",
        "D-Pad Right", "Misc", "Paddle 1", "Paddle 2", "Paddle 3", "Paddle 4",   "Touchpad"};
    if (code >= pad && code < pad + static_cast<int>(buttons.size())) {
        return buttons[static_cast<size_t>(code - pad)];
    }
    if (code >= kKeyLetterBase && code <= kKeyLetterLast) {
        return std::string(1, static_cast<char>('A' + code - kKeyLetterBase));
    }
    for (const CodeLabel &entry : kCodeLabels) {
        if (entry.code == code) {
            return entry.label;
        }
    }
    if (code > mouse && code < wheel_up) {
        return "Mouse " + std::to_string(code - mouse);
    }
    if (auto key = dfs::sys::key_name(code); !key.empty()) {
        return key;
    }
    return "Unknown";
}

float axis(int16_t raw, int deadzone) {
    const float value =
        static_cast<float>(raw) / (raw < 0 ? kAxisNegativeRange : kAxisPositiveRange);
    const float cutoff = static_cast<float>(std::clamp(deadzone, 0, kDeadzoneMax)) / kPercent;
    return std::copysign(std::max(0.0f, (std::abs(value) - cutoff) / (1 - cutoff)), value);
}

void mouse_motion(const InputOptions &options, const int (&motion)[2], bool use_mouse,
                  float (&look)[2]) {
    for (size_t i = 0; i < 2; ++i) {
        float value = use_mouse
                          ? static_cast<float>(motion[i] * options.mouse_sensitivity) / kMouseCounts
                          : 0.0f;
        if (options.acceleration != 0) {
            value *= 1.0f + std::min(std::abs(value), 1.0f) *
                                static_cast<float>(options.accel_strength) / kPercent;
        }
        if (i == 1) {
            value *= static_cast<float>(options.vertical_ratio) /
                     (options.invert_y != 0 ? -kPercent : kPercent);
        }
        const float smoothing =
            use_mouse ? static_cast<float>(options.smoothing) / kSmoothingDivisor : 0.0f;
        look[i] = value * (1 - smoothing) + look[i] * smoothing;
        if (std::abs(look[i]) < kLookDeadband) {
            look[i] = 0;
        }
    }
}

void apply(const InputOptions &options, const Sample &s) {
    const Probe probe(s);
    for (unsigned action = 0; action < kActionCount; ++action) {
        pad_host_button(action, action_active(options, s, probe, action));
    }
    for (int i = 0; i < kStickCount; ++i) {
        const float value = std::clamp(stick_value(options, s, probe, i), -1.0f, 1.0f);
        pad_host_axis(static_cast<unsigned>(i), axis_byte(value));
    }
}
} // namespace binding
