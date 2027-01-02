// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "in_bindings.h"
#include <bitset>
#include <deque>
#include <vector>

/** How many scancodes and mouse buttons the host can report. */
inline constexpr size_t kScancodes = 512, kMouseButtons = 256;
/** How many axes of a gamepad are sticks. The two after them are the triggers. */
inline constexpr size_t kPadStickAxes = 4;

/** The buttons of one gamepad, with the triggers as buttons 30 and 31, and its stick axes. */
struct PadSnapshot {
    uint32_t buttons = 0;
    std::array<int16_t, kPadStickAxes> axes{};
    bool operator==(const PadSnapshot &) const = default;
};

/**
 * The Input plugin of the engine. The host writes what its devices do, and the engine polls the
 * changes as MoTech events. An input that was held while the menu owned the devices stays silent
 * until it is let go.
 */
class HostInput {
  public:
    HostInput();
    HostInput(const HostInput &) = delete;
    HostInput &operator=(const HostInput &) = delete;
    /** The table to register with the engine. */
    const MoTechInputApi &api() const {
        return api_;
    }
    /** Reports a key by its USB scancode. A repeat changes nothing. */
    void key(int scancode, bool down);
    /** Reports a mouse button. */
    void mouse_button(int button, bool down);
    /** Reports relative mouse motion. */
    void motion(float dx, float dy);
    /** The mouse motion that the engine has not polled yet. It stays for the next poll. */
    MoTechSeatVec motion_waiting() const;
    /** Reports one wheel click, which counts as pressed for one frame. */
    void wheel(bool up);
    /** Reports the state of a gamepad, counted from zero. */
    void gamepad(size_t index, const PadSnapshot &now);
    /** Reports one reading of a motion sensor. One that holds no number is dropped. */
    void sensor(const MoTechSensorEvent &reading);
    /** Starts or stops the motion sensors of a device and answers a MoTech status. */
    using SensorSwitch = int (*)(uint32_t device, bool enabled);
    /** Installs what starts and stops the sensors. Without it no device has any. */
    void sensor_switch(SensorSwitch turn) {
        switch_ = turn;
    }
    /** Lets go of the mouse buttons and drops the motion. */
    void release_mouse();
    /** Lets go of every key and mouse button. */
    void release_all();
    /** The menu owns the devices: nothing reaches the game, and what is held now stays silent. */
    void mute(const std::vector<PadSnapshot> &pads);
    /** Sends everything that is held again, for maps that were bound anew. */
    void replay();
    /** Ends the frame, which lets go of the wheel. */
    void end_frame();

  private:
    /** What a gamepad last sent, and the buttons that stay silent until they are let go. */
    struct SentPad {
        PadSnapshot sent;
        uint32_t muted = 0;
    };
    static int poll(void *self, MoTechInputEvent *event);
    static int poll_sensor(void *self, MoTechSensorEvent *event);
    static int set_sensor_enabled(void *self, uint32_t device, bool enabled);
    void button(MoTechInputSource source, bool down);

    MoTechInputApi api_;
    SensorSwitch switch_ = nullptr;
    std::deque<MoTechInputEvent> queue_;
    std::deque<MoTechSensorEvent> readings_;
    std::bitset<kScancodes> keys_;
    std::bitset<kMouseButtons> mouse_;
    std::array<bool, 2> wheel_{};
    std::vector<SentPad> pads_;
};
/** The one host input of the process. */
HostInput &host_input();
