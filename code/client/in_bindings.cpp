// SPDX-License-Identifier: GPL-3.0-or-later
// Key and pad bindings: the defaults, their menu names and the MoTech input map of each guest pad.
#include "in_public.h"
#include "snd_public.h"
#include "sys/sys_public.h"
#include "sys/sys_time.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace binding {
namespace {
constexpr int kKeyLetterBase = 4;
constexpr int kKeyLetterLast = 29;
constexpr float kPercent = 100.0f;
constexpr float kWalkScale = 0.5f;
constexpr float kAxisRange = 32767.0f;
constexpr double kDegreesPerCount = 0.022;
/** The right stick of the guest. The travel it ignores sits just under the least push the guest
 * is known to heed. The curve, the turn speed and the flick carry are not measured on the disc. */
constexpr int kStickSteps = 127;
constexpr double kStickDeadZone = 37.0 / kStickSteps;
constexpr double kStickOuterCap = 1.0;
constexpr double kStickCurve = 1.0;
constexpr double kTurnDegreesPerSecond = 180.0;
constexpr double kFlickCarryDegrees = 18.0;
constexpr float kSmoothingDivisor = 110.0f;
constexpr float kByteCenter = 128.0f;
constexpr float kBytePositiveRange = 127.0f;
constexpr int kKeyDigitBase = 30;
constexpr int kKeyDigitZero = 39;
constexpr int kKeyFunctionBase = 58;
constexpr int kFunctionKeys = 12;
constexpr unsigned kGamepadShift = 8;
/** The accumulator button of the walk key, after the buttons of the guest pad. */
constexpr unsigned kWalkButton = kBindableActions;
/** The codes MoTech gives the first function key and the arrows, and the first code past its own.
 */
constexpr uint32_t kCodeF1 = 0x121, kCodeUp = 0x111, kCodeDown = 0x112, kCodeLeft = 0x113,
                   kCodeRight = 0x114, kCodeUnnamed = 0x200;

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
    value = std::clamp(value, -1.0f, 1.0f);
    return static_cast<uint8_t>(kByteCenter +
                                value * (value < 0 ? kByteCenter : kBytePositiveRange));
}

/** A scancode and the MoTech code of a key that is no letter, digit or function key. */
struct KeyCode {
    int scancode;
    uint32_t code;
};

/** The keys that a MoTech console bind can name beside letters, digits and function keys. */
constexpr std::array<KeyCode, 21> kKeyCodes = {
    {{Enter, '\r'}, {Esc, 27},  {Backspace, '\b'},   {Tab, '\t'},       {Space, ' '},
     {45, '-'},     {46, '='},  {47, '['},           {48, ']'},         {49, '\\'},
     {51, ';'},     {52, '\''}, {53, '`'},           {54, ','},         {55, '.'},
     {56, '/'},     {76, 127},  {Right, kCodeRight}, {Left, kCodeLeft}, {Down, kCodeDown},
     {Up, kCodeUp}}};

/** Passes the result of a MoTech input call on, and throws when it is a refusal. */
int accepted(int status) {
    if (status < 0) {
        throw std::runtime_error(std::string("The input map refused a call: ") +
                                 motech_status_name(status));
    }
    return status;
}

/** Takes each axis from the first pair where it moves, else from the second. */
MoTechSeatVec prefer(MoTechSeatVec first, MoTechSeatVec second) {
    const float x = first.x != 0.0f ? first.x : second.x;
    const float y = first.y != 0.0f ? first.y : second.y;
    return {x, y};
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

uint32_t key_code(int scancode) {
    if (scancode >= kKeyLetterBase && scancode <= kKeyLetterLast) {
        return static_cast<uint32_t>('a' + scancode - kKeyLetterBase);
    }
    if (scancode >= kKeyDigitBase && scancode < kKeyDigitZero) {
        return static_cast<uint32_t>('1' + scancode - kKeyDigitBase);
    }
    if (scancode == kKeyDigitZero) {
        return '0';
    }
    if (scancode >= kKeyFunctionBase && scancode < kKeyFunctionBase + kFunctionKeys) {
        return kCodeF1 + static_cast<uint32_t>(scancode - kKeyFunctionBase);
    }
    for (const KeyCode &key : kKeyCodes) {
        if (key.scancode == scancode) {
            return key.code;
        }
    }
    return kCodeUnnamed + static_cast<uint32_t>(scancode);
}

uint32_t gamepad_code(int gamepad, int control) {
    return (static_cast<uint32_t>(gamepad) << kGamepadShift) | static_cast<uint32_t>(control);
}

MoTechInputSource source_of(int code, int gamepad) {
    if (code >= pad) {
        const int trigger = code == rt ? right_trigger : code - pad;
        const int button = code == lt ? left_trigger : trigger;
        return {MOTECH_DEVICE_GAMEPAD, MOTECH_INPUT_BUTTON, gamepad_code(gamepad, button)};
    }
    if (code >= wheel_up) {
        return {MOTECH_DEVICE_MOUSE, MOTECH_INPUT_BUTTON, static_cast<uint32_t>(code)};
    }
    if (code >= mouse) {
        return {MOTECH_DEVICE_MOUSE, MOTECH_INPUT_BUTTON, static_cast<uint32_t>(code - mouse)};
    }
    return {MOTECH_DEVICE_KEYBOARD, MOTECH_INPUT_BUTTON, key_code(code)};
}

float axis_position(int16_t raw) {
    return std::max(static_cast<float>(raw) / kAxisRange, -1.0f);
}

MoTechSeatTuning tuning(const InputOptions &options) {
    MoTechSeatTuning out = motech_seat_defaults();
    out.move_dead_zone = options.move_deadzone;
    out.look_dead_zone = options.look_deadzone;
    // The game reads each axis on its own, as the pad of the console reported them.
    out.shape = MOTECH_SEAT_SHAPE_AXIAL;
    out.curve = options.curve;
    out.trigger_threshold = trigger_percent;
    out.stick_invert_y = options.invert_look;
    out.stick_layout = options.stick_layout;
    out.vibration = options.rumble;
    out.vibration_strength = options.rumble_power;
    accepted(motech_seat_validate(&out));
    return out;
}

bool trigger_down(int16_t raw, bool was_down) {
    MoTechSeatTuning tune = motech_seat_defaults();
    tune.trigger_threshold = trigger_percent;
    return motech_seat_trigger_down(&tune, axis_position(raw), was_down);
}

MoTechStickSensitivity mouse_scale(const InputOptions &options) {
    constexpr double percent = static_cast<double>(kPercent);
    const double x = kDegreesPerCount * options.mouse_sensitivity / percent;
    const double ratio = options.vertical_ratio / (options.invert_y != 0 ? -percent : percent);
    return {x, x * ratio};
}

MoTechStickProfile look_stick_profile(MoTechTickRate rate) {
    return {kStickDeadZone,     kStickOuterCap, kStickCurve, kTurnDegreesPerSecond,
            kFlickCarryDegrees, rate,           kStickSteps};
}

/** Speeds up a fast motion as the options say, in full from the turn of one tick at full speed. */
static double accelerated(const InputOptions &options, double counts, double degrees_per_count,
                          double full_tick_degrees) {
    if (options.acceleration == 0) {
        return counts;
    }
    const double used = std::min(std::abs(counts * degrees_per_count) / full_tick_degrees, 1.0);
    return counts * (1.0 + used * options.accel_strength / static_cast<double>(kPercent));
}

MoTechStickLevels MouseStick::tick(const InputOptions &options, MoTechSeatVec counts,
                                   MoTechTickRate rate) {
    const float keep = static_cast<float>(options.smoothing) / kSmoothingDivisor;
    smoothed_ = {counts.x * (1 - keep) + smoothed_.x * keep,
                 counts.y * (1 - keep) + smoothed_.y * keep};
    const MoTechStickSensitivity scale = mouse_scale(options);
    const MoTechStickProfile profile = look_stick_profile(rate);
    const double full = profile.max_degrees_per_second * static_cast<double>(rate.period_ns) /
                        static_cast<double>(rate.ticks) / static_cast<double>(MOTECH_NS_PER_SECOND);
    accepted(motech_mouse_to_stick_add(
        &turn_, &scale,
        accelerated(options, static_cast<double>(smoothed_.x), scale.x_degrees_per_count, full),
        accelerated(options, static_cast<double>(smoothed_.y), scale.y_degrees_per_count, full)));
    MoTechStickLevels levels{};
    accepted(motech_mouse_to_stick_sample(&turn_, &profile, &levels));
    return levels;
}

PlayerMap::PlayerMap() : map_(motech_input_create()) {
    if (!map_) {
        throw std::runtime_error("Cannot create an input map");
    }
    for (size_t i = 0; i < actions_.size(); ++i) {
        const std::string name = "button" + std::to_string(i);
        actions_[i] = accepted(motech_input_define_action(map_.get(), name.c_str()));
    }
    walk_ = accepted(motech_input_define_action(map_.get(), "walk"));
    const auto axis = [this](const char *name, int clamp) {
        return accepted(motech_input_define_axis(map_.get(), name, clamp));
    };
    look_keys_ = {axis("look key x", 1), axis("look key y", 1)};
    move_keys_ = {axis("move key x", 1), axis("move key y", 1)};
    look_stick_ = {axis("look stick x", 1), axis("look stick y", 1)};
    move_stick_ = {axis("move stick x", 1), axis("move stick y", 1)};
    motion_ = {axis("mouse x", 0), axis("mouse y", 0)};
    reset_ticks();
}

void PlayerMap::reset_ticks() {
    ticks_.reset(motech_tick_input_create());
    if (!ticks_) {
        throw std::runtime_error("Cannot create a tick accumulator");
    }
    input_ = {};
}

/** Binds one code of an action when the player holds its device. */
void PlayerMap::bind_action(int action, const Devices &devices, int code) {
    if (code <= 0 || (code >= pad ? devices.gamepad < 0 : !devices.keyboard)) {
        return;
    }
    const int status =
        motech_input_bind_action(map_.get(), action, source_of(code, devices.gamepad));
    // Two slots may hold the same input, which is one binding.
    if (status != MOTECH_ERR_EXISTS) {
        accepted(status);
    }
}

void PlayerMap::bind(const InputOptions &options, const Devices &devices) {
    for (size_t action = 0; action < actions_.size(); ++action) {
        accepted(motech_input_clear_action(map_.get(), actions_[action]));
        for (unsigned scheme = 0; scheme < options.bindings.size(); ++scheme) {
            for (const int code : options.bindings[scheme][action]) {
                if (code != InputOptions::default_binding) {
                    bind_action(actions_[action], devices, code);
                    continue;
                }
                for (const int listed : defaults(scheme, static_cast<unsigned>(action))) {
                    bind_action(actions_[action], devices, listed);
                }
            }
        }
    }
    accepted(motech_input_clear_action(map_.get(), walk_));
    bind_action(walk_, devices, walk);
    bind_sticks(options, devices);
    bind_mouse(devices);
    reset_ticks();
}

/** Binds the stick axes to their keys and to the sticks of the gamepad. */
void PlayerMap::bind_sticks(const InputOptions &options, const Devices &devices) {
    const std::array<int, kStickAxisCount> keys = {look_keys_[0], look_keys_[1], move_keys_[0],
                                                   move_keys_[1]};
    const std::array<int, kStickAxisCount> pads = {look_stick_[0], look_stick_[1], move_stick_[0],
                                                   move_stick_[1]};
    const bool southpaw = options.stick_layout == MOTECH_SEAT_STICKS_SOUTHPAW;
    for (size_t i = 0; i < kStickAxisCount; ++i) {
        accepted(motech_input_clear_axis(map_.get(), keys[i]));
        accepted(motech_input_clear_axis(map_.get(), pads[i]));
        if (devices.keyboard) {
            accepted(motech_input_bind_axis(map_.get(), keys[i], source_of(sticks[i].negative),
                                            -1.0f, 0.0f));
            accepted(motech_input_bind_axis(map_.get(), keys[i], source_of(sticks[i].positive),
                                            1.0f, 0.0f));
        }
        if (devices.gamepad >= 0) {
            const int source = southpaw ? static_cast<int>(i) : sticks[i].source;
            accepted(motech_input_bind_axis(
                map_.get(), pads[i],
                {MOTECH_DEVICE_GAMEPAD, MOTECH_INPUT_AXIS, gamepad_code(devices.gamepad, source)},
                1.0f, 0.0f));
        }
    }
}

/** Binds the mouse motion for a player who holds the keyboard and mouse. */
void PlayerMap::bind_mouse(const Devices &devices) {
    for (const auto component : {MOTECH_MOTION_X, MOTECH_MOTION_Y}) {
        const int axis = motion_[component];
        accepted(motech_input_clear_axis(map_.get(), axis));
        if (devices.keyboard) {
            accepted(motech_input_bind_axis(map_.get(), axis,
                                            {MOTECH_DEVICE_MOUSE, MOTECH_INPUT_MOTION, component},
                                            1.0f, 0.0f));
        }
    }
    mouse_ = {};
}

void PlayerMap::record(unsigned button, int action) {
    const int status = motech_tick_input_record(ticks_.get(), button,
                                                motech_input_action_down(map_.get(), action));
    // A full accumulator keeps the old level, so the next event records it again.
    if (status != MOTECH_ERR_FULL) {
        accepted(status);
    }
}

void PlayerMap::handle(const MoTechInputEvent &event) {
    motech_input_handle_event(map_.get(), &event);
    for (size_t i = 0; i < actions_.size(); ++i) {
        record(static_cast<unsigned>(i), actions_[i]);
    }
    record(kWalkButton, walk_);
}

void PlayerMap::begin_frame() {
    motech_input_begin_frame(map_.get());
}

void PlayerMap::commit(MoTechTickRate rate) {
    accepted(motech_tick_input_commit(ticks_.get(), rate, &input_));
    walking_ = walking_ != (((input_.pressed_in_window >> kWalkButton) & 1u) != 0u);
}

MoTechSeatVec PlayerMap::pair(const std::array<int, 2> &axes) const {
    return {motech_input_axis_value(map_.get(), axes[0]),
            motech_input_axis_value(map_.get(), axes[1])};
}

void PlayerMap::present_buttons() const {
    pad_host_commit(input_);
}

void PlayerMap::present_sticks(const InputOptions &options, bool use_mouse) {
    const MoTechSeatTuning tune = tuning(options);
    const MoTechSeatVec look_raw = pair(look_stick_);
    MoTechSeatVec look = motech_seat_look_shape(&tune, look_raw.x, look_raw.y);
    const float gain = static_cast<float>(options.look_sensitivity) / kPercent;
    // A key wins over the stick of the same axis.
    look = motech_seat_look_scale(&tune, prefer(pair(look_keys_), {look.x * gain, look.y * gain}));
    MoTechStickLevels levels{};
    if (use_mouse) {
        const dfs::sys::TickRate rate =
            dfs::sys::tick_rate(audio_vblank_ns() == dfs::sys::kPalFieldNs);
        levels = mouse_.tick(options, pair(motion_), {rate.ticks, rate.per_ns});
    } else {
        // A turn that waits must not reach the guest once the mouse is free.
        mouse_ = {};
    }

    const MoTechSeatVec move_raw = pair(move_stick_);
    MoTechSeatVec move = prefer(pair(move_keys_), motech_seat_move(&tune, move_raw.x, move_raw.y));
    const bool walk_held = ((input_.active_in_window >> kWalkButton) & 1u) != 0u;
    if (options.walk_mode != 0 ? walking_ : walk_held) {
        move = {move.x * kWalkScale, move.y * kWalkScale};
    }
    const std::array<float, kStickAxisCount> out = {look.x, look.y, move.x, move.y};
    for (size_t i = 0; i < out.size(); ++i) {
        pad_host_axis(static_cast<unsigned>(i), axis_byte(out[i]));
    }
    // The mouse takes over each look axis it moves.
    const std::array<int32_t, 2> turned = {levels.x, levels.y};
    for (size_t i = 0; i < turned.size(); ++i) {
        if (turned[i] != 0) {
            pad_host_axis(static_cast<unsigned>(i), static_cast<int>(kByteCenter) + turned[i]);
        }
    }
}

bool Pads::bind(const InputOptions &options, const Assignment &devices) {
    if (options_ == options && devices_ == devices) {
        return false;
    }
    options_ = options;
    devices_ = devices;
    for (size_t i = 0; i < players_.size(); ++i) {
        players_[i].bind(options, devices[i].connected ? devices[i] : Devices{});
    }
    return true;
}

void Pads::release() {
    options_.reset();
    asked_.reset();
}

void Pads::handle(const MoTechInputEvent &event) {
    for (auto &player : players_) {
        player.handle(event);
    }
}

void Pads::begin_frame() {
    for (auto &player : players_) {
        player.begin_frame();
    }
}

void Pads::present_later(const InputOptions &options, bool use_mouse) {
    asked_ = Asked{options, use_mouse};
    fresh_sticks_.fill(true);
    for (size_t i = 0; i < players_.size(); ++i) {
        pad_host_player(static_cast<unsigned>(i), devices_[i].connected);
    }
}

void Pads::commit(unsigned player, MoTechTickRate rate) {
    if (player >= players_.size() || !devices_[player].connected) {
        return;
    }
    players_[player].commit(rate);
    if (!asked_) {
        return;
    }
    pad_host_player(player, true);
    players_[player].present_buttons();
    if (fresh_sticks_[player]) {
        players_[player].present_sticks(asked_->options, asked_->use_mouse);
        fresh_sticks_[player] = false;
    }
}

Pads &pads() {
    static Pads all;
    return all;
}
} // namespace binding
