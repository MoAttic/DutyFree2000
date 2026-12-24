// SPDX-License-Identifier: GPL-3.0-or-later
// The Input plugin of the engine: host device changes as a queue of MoTech events.
#include "in_events.h"
#include <algorithm>

namespace {
constexpr unsigned kPadButtons = 32;

/** An event of a control that has a level: a button at zero or one, or an axis. */
MoTechInputEvent level_event(MoTechInputSource source, float value) {
    return {source.type, source.device, source.code, value, 0.0f, 0.0f};
}
} // namespace

/** Points the table at this object. */
HostInput::HostInput() : api_{this, poll} {}

/** The poll entry of the table. */
int HostInput::poll(void *self, MoTechInputEvent *event) {
    auto &queue = static_cast<HostInput *>(self)->queue_;
    if (queue.empty()) {
        return 0;
    }
    *event = queue.front();
    queue.pop_front();
    return 1;
}

void HostInput::button(MoTechInputSource source, bool down) {
    queue_.push_back(level_event(source, down ? 1.0f : 0.0f));
}

void HostInput::key(int scancode, bool down) {
    const auto at = static_cast<size_t>(scancode);
    if (scancode > 0 && at < keys_.size() && keys_[at] != down) {
        keys_[at] = down;
        button(binding::source_of(scancode), down);
    }
}

void HostInput::mouse_button(int number, bool down) {
    const auto at = static_cast<size_t>(number);
    if (number > 0 && at < mouse_.size() && mouse_[at] != down) {
        mouse_[at] = down;
        button(binding::source_of(binding::mouse + number), down);
    }
}

void HostInput::motion(int dx, int dy) {
    queue_.push_back({MOTECH_INPUT_MOTION, MOTECH_DEVICE_MOUSE, 0, 0.0f, static_cast<float>(dx),
                      static_cast<float>(dy)});
}

void HostInput::wheel(bool up) {
    wheel_[up ? 0 : 1] = true;
    button(binding::source_of(up ? binding::wheel_up : binding::wheel_down), true);
}

void HostInput::gamepad(size_t index, const PadSnapshot &now) {
    if (index >= pads_.size()) {
        pads_.resize(index + 1);
    }
    SentPad &pad = pads_[index];
    pad.muted &= now.buttons;
    const uint32_t buttons = now.buttons & ~pad.muted;
    for (unsigned i = 0; i < kPadButtons; ++i) {
        const uint32_t bit = 1u << i;
        if (((buttons ^ pad.sent.buttons) & bit) != 0u) {
            button({MOTECH_DEVICE_GAMEPAD, MOTECH_INPUT_BUTTON,
                    binding::gamepad_code(static_cast<int>(index), static_cast<int>(i))},
                   (buttons & bit) != 0u);
        }
    }
    for (size_t i = 0; i < now.axes.size(); ++i) {
        if (now.axes[i] != pad.sent.axes[i]) {
            queue_.push_back(
                level_event({MOTECH_DEVICE_GAMEPAD, MOTECH_INPUT_AXIS,
                             binding::gamepad_code(static_cast<int>(index), static_cast<int>(i))},
                            binding::axis_position(now.axes[i])));
        }
    }
    pad.sent = {buttons, now.axes};
}

void HostInput::release_mouse() {
    for (size_t i = 0; i < mouse_.size(); ++i) {
        mouse_button(static_cast<int>(i), false);
    }
    std::erase_if(queue_, [](const MoTechInputEvent &e) { return e.type == MOTECH_INPUT_MOTION; });
}

void HostInput::release_all() {
    for (size_t i = 0; i < keys_.size(); ++i) {
        key(static_cast<int>(i), false);
    }
    release_mouse();
}

void HostInput::mute(const std::vector<PadSnapshot> &pads) {
    queue_.clear();
    keys_.reset();
    mouse_.reset();
    wheel_ = {};
    pads_.clear();
    for (const auto &pad : pads) {
        pads_.push_back({{}, pad.buttons});
    }
}

void HostInput::replay() {
    for (size_t i = 0; i < keys_.size(); ++i) {
        if (keys_[i]) {
            button(binding::source_of(static_cast<int>(i)), true);
        }
    }
    for (size_t i = 0; i < mouse_.size(); ++i) {
        if (mouse_[i]) {
            button(binding::source_of(binding::mouse + static_cast<int>(i)), true);
        }
    }
    for (auto &pad : pads_) {
        pad.sent = {};
    }
}

void HostInput::end_frame() {
    for (size_t i = 0; i < wheel_.size(); ++i) {
        if (wheel_[i]) {
            button(binding::source_of(i == 0 ? binding::wheel_up : binding::wheel_down), false);
        }
    }
    wheel_ = {};
}

HostInput &host_input() {
    static HostInput input;
    return input;
}
