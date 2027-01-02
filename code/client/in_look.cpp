// SPDX-License-Identifier: GPL-3.0-or-later
#include "in_look.h"
#include "in_bindings.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <string>

namespace binding {
namespace {
constexpr double kPercent = 100.0;
constexpr double kDegreesPerCount = 0.022;
constexpr double kFullTurn = 2.0 * std::numbers::pi;
constexpr double kRadiansPerDegree = std::numbers::pi / 180.0;
/** The units of a LookTurn in one radian. */
constexpr double kUnitsPerRadian = 4294967296.0 / kFullTurn;
/** The turn rate from which acceleration counts in full. */
constexpr double kFullSpeedDegreesPerSecond = 180.0;
constexpr float kSmoothingDivisor = 110.0f;

/** Throws when a look call of MoTech was refused, which only a wrong tune or angle can do. */
void accepted(int status) {
    if (status != MOTECH_OK) {
        throw std::logic_error(std::string("Mouse look: ") + motech_status_name(status));
    }
}

/** The view of the guest as MoTech angles. Both turn left with a growing yaw. */
MoTechLookAngles angles_of(const GuestView &view) {
    return {static_cast<double>(view.heading) * kRadiansPerDegree,
            static_cast<double>(view.pitch) * kRadiansPerDegree};
}

/** Speeds up a fast motion as the options say, in full from the turn of one tick at full speed. */
double accelerated(const InputOptions &options, float counts, double degrees_per_count,
                   double full_tick_degrees) {
    const double moved = static_cast<double>(counts);
    if (options.acceleration == 0) {
        return moved;
    }
    const double used = std::min(std::abs(moved * degrees_per_count) / full_tick_degrees, 1.0);
    return moved * (1.0 + used * options.accel_strength / kPercent);
}

/** An angle in the units of a command. A turn past half a circle wraps, as an angle does. */
int32_t units_of(double radians) {
    return static_cast<int32_t>(static_cast<uint32_t>(std::llround(radians * kUnitsPerRadian)));
}

/** The degrees one mouse count asks for on an axis. */
struct Scale {
    double x, y;
};
/** Reads the degrees of a count from the options. */
Scale mouse_degrees(const InputOptions &options) {
    const double x = kDegreesPerCount * options.mouse_sensitivity / kPercent;
    return {x, x * options.vertical_ratio / kPercent};
}
} // namespace

MoTechLookTune look_tune(const InputOptions &options, double zoom) {
    const Scale scale = mouse_degrees(options);
    MoTechLookTune tune{};
    // Counts grow to the right and down, and the angles grow to the left and up.
    tune.yaw_per_count = -scale.x * zoom * kRadiansPerDegree;
    tune.pitch_per_count = -scale.y * zoom * kRadiansPerDegree;
    tune.pitch_min = -kPitchLimitDegrees * kRadiansPerDegree;
    tune.pitch_max = kPitchLimitDegrees * kRadiansPerDegree;
    tune.invert_pitch = options.invert_y != 0;
    return tune;
}

MouseLook::MouseLook() : box_(motech_look_mailbox_create()) {
    if (!box_) {
        throw std::runtime_error("Cannot create a look mailbox");
    }
}

MoTechLookAngles MouseLook::beyond() const {
    if (!settled_) {
        return {};
    }
    const MoTechLookAngles guest = angles_of(view_);
    return {std::remainder(guest.yaw - ticked_.yaw, kFullTurn), guest.pitch - ticked_.pitch};
}

MoTechSeatVec MouseLook::smooth(const InputOptions &options, MoTechSeatVec counts,
                                double share) const {
    const float keep = static_cast<float>(options.smoothing) / kSmoothingDivisor;
    const float rest = keep * static_cast<float>(share);
    return {counts.x * (1 - keep) + smoothed_.x * rest, counts.y * (1 - keep) + smoothed_.y * rest};
}

void MouseLook::steer(MoTechLook &look, const InputOptions &options, LookInput input,
                      MoTechTickRate rate) const {
    const auto zoom = static_cast<double>(view_.zoom);
    const MoTechLookTune tune = look_tune(options, zoom);
    const Scale scale = mouse_degrees(options);
    const double full = kFullSpeedDegreesPerSecond / motech_tick_rate_hz(rate);
    accepted(motech_look_mouse(&look, &tune, accelerated(options, input.counts.x, scale.x, full),
                               accelerated(options, input.counts.y, scale.y, full)));
    accepted(motech_look_turn(&look, &tune, {input.gyro.yaw * zoom, input.gyro.pitch * zoom}));
}

void MouseLook::turn(const InputOptions &options, LookInput input, MoTechTickRate rate) {
    bool placed = false;
    accepted(motech_look_mailbox_accept(box_.get(), &live_, &placed));
    if (placed) {
        input = {};
        smoothed_ = {};
        ticked_ = live_;
    }
    // No tick turns what the guest turned by itself again.
    const MoTechLookTune tune = look_tune(options, static_cast<double>(view_.zoom));
    const MoTechLookAngles guest = beyond();
    accepted(motech_look_turn(&live_, &tune, guest));
    accepted(motech_look_turn(&ticked_, &tune, guest));
    settled_ = false;
    smoothed_ = smooth(options, input.counts, 1.0);
    steer(live_, options, {smoothed_, input.gyro}, rate);
    accepted(motech_look_mailbox_publish(box_.get(), &live_));
}

MoTechLookAngles MouseLook::ahead(const InputOptions &options, LookInput input, MoTechTickRate rate,
                                  double share) const {
    MoTechLook shared{};
    accepted(motech_look_mailbox_read(box_.get(), &shared));
    if (shared.generation != live_.generation) {
        return {}; // a view was placed, and the input before it is dropped
    }
    const MoTechLookTune tune = look_tune(options, static_cast<double>(view_.zoom));
    MoTechLook from = live_;
    accepted(motech_look_turn(&from, &tune, beyond()));
    MoTechLook to = from;
    steer(to, options, {smooth(options, input.counts, share), input.gyro}, rate);
    return {to.turned - from.turned, to.pitch - from.pitch};
}

LookTurn MouseLook::take() {
    MoTechLook now{};
    MoTechLookAngles moved{};
    accepted(motech_look_mailbox_read(box_.get(), &now));
    accepted(motech_look_consume(&now, &ticked_, &moved));
    return {units_of(moved.yaw), units_of(moved.pitch)};
}

void MouseLook::release() {
    smoothed_ = {};
}

void MouseLook::settle(const GuestView &view) {
    view_ = view;
    settled_ = true;
}

void MouseLook::place(const GuestView &view) {
    view_ = view;
    settled_ = false;
    const MoTechLookTune limits = look_tune(InputOptions{}, 0.0);
    accepted(motech_look_mailbox_reset(box_.get(), &limits, angles_of(view)));
}

void MouseLook::cut() {
    place(view_);
}
} // namespace binding
