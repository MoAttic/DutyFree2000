// SPDX-License-Identifier: GPL-3.0-or-later
// The mouse and the gyro as view angles. Each input poll turns a MoTech look, and each tick takes
// what the view turned since the tick before it. No stick stands between them and the view.
#pragma once
#include "sys/sys_motech.h"
#include <cstdint>
#include <memory>
#include <optional>

extern "C" {
#include <motech/look_mailbox.h>
}

struct InputOptions;

/** What the view of a player turns in one tick, in 1/2^32 of a full turn, as a MoTech command
 *  counts. A positive yaw turns left and a positive pitch looks up. */
struct LookTurn {
    int32_t yaw = 0, pitch = 0;
    bool operator==(const LookTurn &) const = default;
};

/** Where the guest looks after its tick, in its own degrees, and how much of the normal field of
 *  view it shows. A scope shows less, so it turns slower. Aiming tells whether the player aims with
 *  the crosshair. */
struct GuestView {
    float heading = 0, pitch = 0, zoom = 1;
    bool aiming = false;
};

/** What the devices of a player did in one poll: the counts of the mouse, and the radians of the
 *  gyro. */
struct LookInput {
    MoTechSeatVec counts{};
    MoTechLookAngles gyro{};
};

namespace binding {
/** How far the guest lets a player look up and down, in degrees. */
inline constexpr double kPitchLimitDegrees = 50.0;

/** The tune of the mouse: the radians of one count at the zoom of the guest. It has no stick. */
MoTechLookTune look_tune(const InputOptions &options, double zoom);

/**
 * The mouse look of one player. The input side turns it and the simulation side takes the turn,
 * settles it and places it. The two sides run by turns, and the view crosses between them in the
 * MoTech mailbox.
 */
class MouseLook {
  public:
    /** Creates the mailbox, which looks level ahead. */
    MouseLook();
    /** Input side: turns the view at once by the input of one poll. What was gathered before a
     *  placement belongs to the old view and is dropped. */
    void turn(const InputOptions &options, LookInput input, MoTechTickRate rate);
    /** Input side: whether the player aimed with the crosshair in the last tick. */
    bool aiming() const {
        return view_.aiming;
    }
    /** Simulation side: takes what the view turned since the tick before. */
    LookTurn take();
    /** Input side: the mouse is free, so nothing it did may turn the view later. */
    void release();
    /** Simulation side: the guest ended its tick with this view. The next poll goes on from it,
     *  since the sticks, the limits and the level return of the guest turn the view as well. */
    void settle(const GuestView &view);
    /** Simulation side: a spawn or a teleport set this view. */
    void place(const GuestView &view);
    /** Simulation side: the camera cut away or back, so the view starts again where it is. */
    void cut();
    /** Between two ticks: the rotation from the view of the last tick to the view of now. */
    MoTechLookRotation late() const;

  private:
    /** Frees a mailbox. */
    struct Delete {
        void operator()(MoTechLookMailbox *box) const {
            motech_look_mailbox_destroy(box);
        }
    };
    /** Goes on from where the guest ended up. No tick turns that part again. */
    void follow(const MoTechLookTune &tune);

    std::unique_ptr<MoTechLookMailbox, Delete> box_;
    MoTechLook live_{}, ticked_{};
    MoTechSeatVec smoothed_{};
    GuestView view_{};
    bool settled_ = false;
};
} // namespace binding
