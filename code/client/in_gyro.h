// SPDX-License-Identifier: GPL-3.0-or-later
// The gyro of a gamepad as view angles. Each reading turns the view by the angle the hands turned,
// so it adds to the mouse and to the sticks of the guest.
#pragma once
#include "sys/sys_motech.h"

extern "C" {
#include <motech/gyro.h>
}

struct InputOptions;

namespace binding {
/** The gyro settings of the options menu as MoTech takes them. */
MoTechGyroTune gyro_tune(const InputOptions &options);

/** The gyro of one player: the direction up, the drift and the turn that no tick took yet. */
class GyroAim {
  public:
    /** Takes one reading. What the player holds decides whether it turns the view. */
    void read(const InputOptions &options, const MoTechSensorEvent &reading, MoTechGyroHold hold);
    /** Gives the turn since the last call, in radians, and forgets it. */
    MoTechLookAngles take();
    /** The turn that take would give, which stays. */
    MoTechLookAngles waiting() const {
        return turned_;
    }
    /** Another device takes the seat, so nothing that was measured counts any more. */
    void reset();

  private:
    MoTechGyro gyro_{};
    MoTechLookAngles turned_{};
};
} // namespace binding
