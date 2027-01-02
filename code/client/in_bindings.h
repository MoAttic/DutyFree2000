// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "in_gyro.h"
#include "in_look.h"
#include "sys/sys_motech.h"
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

/** The seats that new settings list. The lists take any number from one on. */
inline constexpr size_t kNewSeats = 4;
/** How many buttons the guest pad has, which are the first actions of each binding scheme. */
inline constexpr size_t kGuestButtons = 16;
/** The action after them, which the gyro modes with a button listen to. The guest never sees it. */
inline constexpr size_t kGyroAction = kGuestButtons;
/** How many actions each binding scheme lists. */
inline constexpr size_t kBindableActions = kGyroAction + 1;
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
    /** A MoTechGyroMode and a MoTechGyroSpace value, and two scales in percent. At a sensitivity of
     *  100 the view turns as far as the gamepad. */
    int gyro_mode{}, gyro_space{}, gyro_sensitivity{}, gyro_vertical_ratio{}, gyro_invert_x{},
        gyro_invert_y{};
    int walk_mode{}, weapon_wheel{}, number_keys{};
    /** The device of each seat, minus one for none. Its length is the number of seats. */
    std::vector<int> devices = std::vector<int>(kNewSeats, -1);
    /** Whether the pad of each seat is plugged in. A seat past the end of the list is. */
    std::vector<bool> plugged = std::vector<bool>(kNewSeats, true);
    std::array<std::array<std::array<int, 2>, kBindableActions>, 2> bindings{};
    /** Tells whether the pad of a seat is plugged in. */
    bool seat_plugged(size_t seat) const {
        return seat >= plugged.size() || plugged[seat];
    }
    /** Plugs the pad of a seat in or out. */
    void plug(size_t seat, bool in) {
        if (seat >= plugged.size()) {
            plugged.resize(seat + 1, true);
        }
        plugged[seat] = in;
    }
    bool operator==(const InputOptions &) const = default;
};

namespace binding {
// Keyboard codes use USB scancodes. Other inputs have disjoint ranges in settings.
constexpr int mouse = 512, wheel_up = 768, wheel_down = 769;
constexpr int pad = 1024, lt = 1280, rt = 1281;
constexpr int walk = 226;
/** The keyboard scancodes the menu and the default bindings name. */
enum Key {
    Enter = 40,
    Esc = 41,
    Backspace = 42,
    Tab = 43,
    Space = 44,
    Grave = 53,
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
enum Button {
    A = pad,
    B,
    X,
    Y,
    Back,
    Guide,
    Start,
    L3,
    R3,
    LB,
    RB,
    DUp,
    DDown,
    DLeft,
    DRight,
    Misc,
    Paddle1,
    Paddle2,
    Paddle3,
    Paddle4,
    Touchpad
};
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

/** The pad button numbers that stand for the two analog triggers. */
constexpr int left_trigger = 30, right_trigger = 31;
/** How far a trigger travels, in percent, before it counts as pressed. */
constexpr int trigger_percent = 31;
/** The MoTech key code of a USB scancode: the character or named key that a console bind names, or
 * a code past all of those for a key without such a name. */
uint32_t key_code(int scancode);
/** The MoTech source a binding code stands for, on one gamepad when it is a pad code. */
MoTechInputSource source_of(int code, int gamepad = 0);
/** The MoTech code of a button or an axis of one gamepad, counted from zero. */
uint32_t gamepad_code(int gamepad, int control);
/** The position of a raw 16 bit axis, from minus one through one. */
float axis_position(int16_t raw);
/** The gamepad tuning that the options ask for. */
MoTechSeatTuning tuning(const InputOptions &options);
/** True when a trigger at a raw position is pressed, given whether it was pressed before. */
bool trigger_down(int16_t raw, bool was_down);
/** The devices one player holds: the keyboard with the mouse, and one gamepad or minus one. */
struct Devices {
    bool connected = false, keyboard = false;
    int gamepad = -1;
    /** The number of the gamepad in its motion readings, zero without one. A gamepad that is
     * plugged in again gets another one. */
    uint32_t sensor = 0;
    bool operator==(const Devices &) const = default;
};
/** The devices of every player. */
using Assignment = std::vector<Devices>;

/** The guest pad of one player as a MoTech input map. */
class PlayerMap {
  public:
    /** Creates the map with every action and axis and no binding. */
    PlayerMap();
    /** Binds the devices of the player as the options say. Everything reads as released after. */
    void bind(const InputOptions &options, const Devices &devices);
    /** Feeds one event of the engine and records the button levels it leaves. */
    void handle(const MoTechInputEvent &event);
    /** Forgets the mouse motion of the last frame. */
    void begin_frame();
    /** Commits the buttons of the next simulation field, which lasts one tick of the rate. */
    void commit(MoTechTickRate rate);
    /** Writes the committed buttons to the guest pad of the player that is selected. */
    void present_buttons() const;
    /** Writes the sticks to the guest pad of the player that is selected. */
    void present_sticks(const InputOptions &options);
    /** Takes one motion reading of the gamepad of the player. */
    void sense(const InputOptions &options, const MoTechSensorEvent &reading);
    /** Forgets what the gyro measured, since another gamepad takes the seat. */
    void reset_gyro() {
        gyro_.reset();
    }
    /** Writes what the mouse and the gyro turn the view by in this tick. Outside of play neither
     *  turns anything. */
    void present_look(const InputOptions &options, bool use_mouse, MoTechTickRate rate);
    /** What the next present_look would turn the view by for these counts of the mouse and the
     *  gyro readings so far, in radians. See MouseLook::ahead. */
    MoTechLookAngles look_ahead(const InputOptions &options, MoTechSeatVec counts,
                                MoTechTickRate rate, double share) const {
        return mouse_.ahead(options, {counts, gyro_.waiting()}, rate, share);
    }
    /** The mouse look, for the simulation and the late picture. */
    MouseLook &look() {
        return mouse_;
    }

  private:
    /** Frees a MoTech input map. */
    struct Delete {
        void operator()(MoTechInputMap *map) const {
            motech_input_destroy(map);
        }
    };
    /** Frees a tick accumulator. */
    struct DeleteTicks {
        void operator()(MoTechTickAccumulator *ticks) const {
            motech_tick_input_destroy(ticks);
        }
    };
    /** Starts the tick accumulator over, with every button up. */
    void reset_ticks();
    /** Records the level of one action as a button of the accumulator. */
    void record(unsigned button, int action);
    /** The value of two axes that belong together. */
    MoTechSeatVec pair(const std::array<int, 2> &axes) const;
    void bind_action(int action, const Devices &devices, int code);
    void bind_sticks(const InputOptions &options, const Devices &devices);
    void bind_mouse(const Devices &devices);

    std::unique_ptr<MoTechInputMap, Delete> map_;
    std::unique_ptr<MoTechTickAccumulator, DeleteTicks> ticks_;
    MoTechTickInput input_{};
    std::array<int, kBindableActions> actions_{};
    int walk_ = 0;
    std::array<int, 2> look_keys_{}, move_keys_{}, look_stick_{}, move_stick_{}, motion_{};
    MouseLook mouse_;
    GyroAim gyro_;
    bool walking_ = false;
};

/** The guest pads of every player. The engine hands each input event to them through the game
 *  module. */
class Pads {
  public:
    /** Rebinds the maps when the options or the devices changed. True when it did, and then every
     *  input that is held has to be sent again. Every seat that ever came keeps its map, and one
     *  that the devices no longer name holds nothing. */
    bool bind(const InputOptions &options, Assignment devices);
    /** Forgets what is held, so the next bind starts over. */
    void release();
    /** Feeds one event of the engine to every player. */
    void handle(const MoTechInputEvent &event);
    /** Hands a motion reading to the player who holds the gamepad. */
    void sense(const MoTechSensorEvent &reading);
    /** Starts a frame of input. */
    void begin_frame();
    /** Asks the commits to present, since the events of the frame reach the maps at the top of the
     *  next tick. Plugs the connected players in at once. */
    void present_later(const InputOptions &options, bool use_mouse);
    /** Commits the buttons of one player for the field that is about to read its pad, and writes
     *  them to the guest pad. The simulation calls it once for each player and field. */
    void commit(unsigned player, MoTechTickRate rate);
    /** What the next commit of a player would turn its view by, in radians, for the counts of the
     *  mouse that no frame has handled yet. The share is how much of the tick has passed. It
     *  changes nothing, and it is zero while the mouse turns no view. */
    MoTechLookAngles look_ahead(unsigned player, MoTechSeatVec counts, double share) const;
    /** The mouse look of a player. */
    MouseLook &look(unsigned player) {
        return players_.at(player).look();
    }
    /** Starts the look of every player again, since the camera cut away or back. */
    void cut_looks();

  private:
    /** What present_later was asked for. */
    struct Asked {
        InputOptions options;
        bool use_mouse;
    };
    std::vector<PlayerMap> players_ = std::vector<PlayerMap>(kNewSeats);
    std::optional<InputOptions> options_;
    std::optional<Asked> asked_;
    std::vector<bool> fresh_ = std::vector<bool>(kNewSeats);
    MoTechTickRate rate_{}; /**< The rate of the last commit, none before it. */
    Assignment devices_ = Assignment(kNewSeats);
};
/** The one set of guest pads of the process. */
Pads &pads();
} // namespace binding
