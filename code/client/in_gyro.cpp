// SPDX-License-Identifier: GPL-3.0-or-later
#include "in_gyro.h"
#include "in_bindings.h"
#include <stdexcept>
#include <string>
#include <utility>

namespace binding {
namespace {
constexpr double kPercent = 100.0;
} // namespace

MoTechGyroTune gyro_tune(const InputOptions &options) {
    MoTechGyroTune tune{};
    tune.mode = static_cast<MoTechGyroMode>(options.gyro_mode);
    tune.space = static_cast<MoTechGyroSpace>(options.gyro_space);
    tune.sensitivity = options.gyro_sensitivity / kPercent;
    tune.vertical_ratio = options.gyro_vertical_ratio / kPercent;
    tune.invert_x = options.gyro_invert_x != 0;
    tune.invert_y = options.gyro_invert_y != 0;
    return tune;
}

void GyroAim::read(const InputOptions &options, const MoTechSensorEvent &reading,
                   MoTechGyroHold hold) {
    const MoTechGyroTune tune = gyro_tune(options);
    MoTechLookAngles turned{};
    if (const int status = motech_gyro_integrate(&gyro_, &tune, &reading, hold, &turned);
        status != MOTECH_OK) {
        throw std::logic_error(std::string("Gyro aim: ") + motech_status_name(status));
    }
    turned_.yaw += turned.yaw;
    turned_.pitch += turned.pitch;
}

MoTechLookAngles GyroAim::take() {
    return std::exchange(turned_, {});
}

void GyroAim::reset() {
    gyro_ = {};
    turned_ = {};
}
} // namespace binding
