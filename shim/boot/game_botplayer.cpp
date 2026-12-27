// SPDX-License-Identifier: GPL-3.0-or-later
// The controller only fills a pad, so its float math is host input and a recording of the pads
// replays it.
#include "boot/game_botplayer.h"
#include "boot/game_figure.h"
#include "sys/sys_report.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <optional>

namespace dfs::botplayer {
namespace {
using figure::peek;
// ---- where the guest keeps a character, the same in all three editions
constexpr uint32_t kPropCharacter = 352, kCharacterState = 0xa9c, kDeadState = 16;
constexpr uint32_t kAimPitch = 2968, kHeading = 2972;
// ---- the pad: the right stick looks, the left one moves, R1 fires and cross confirms
constexpr size_t kLookX = 0, kLookY = 1, kMoveX = 2, kMoveY = 3;
constexpr uint16_t kFire = 1u << 11, kCross = 1u << 14;
// ---- how it plays, in meters, degrees and ticks
constexpr size_t kMostCharacters = 32;
constexpr uint32_t kForgetTicks = 30, kShownTicks = 6;
constexpr float kEyes = 1.5f, kChest = 1.1f, kRange = 40.0f, kNear = 5.0f;
constexpr float kAimYaw = 6.0f, kAimPitchMost = 8.0f, kWalkYaw = 45.0f;
/** The error that pushes the look stick all the way, and the least push the guest heeds. */
constexpr float kFullYaw = 45.0f, kFullPitch = 40.0f, kLeastPush = 0.3f, kOnTarget = 1.0f;
/** The trigger is let go between shots, which single shot weapons need. */
constexpr uint32_t kShotPeriod = 12, kShotHeld = 8, kRevivePeriod = 60, kReviveHeld = 6;
/** A walk that gains less than this in one window is stuck, and then it steps aside. */
constexpr uint32_t kStuckWindow = 45, kSideTicks = 40, kReportTicks = 120;
constexpr float kStuckGain = 0.3f, kDegrees = 57.2957795f, kTurn = 360.0f;

/** One character the guest animates. */
struct Seen {
    uint32_t prop = 0, age = kForgetTicks, unshown = kShownTicks;
};
/** Where a living or dead character stands now. */
struct Stand {
    uint32_t character = 0;
    MoTechVec3 at{};
    bool shown = false, dead = false;
};
/** Everything the controller remembers between two ticks. */
struct State {
    std::array<Seen, kMostCharacters> seen{};
    bool running = false;
    uint32_t tick = 0, pushed = 0, aside = 0, shots = 0;
    float side = 1.0f;
    MoTechVec3 mark{};
};
State g_state;

/** Reads where the character of a heard prop stands. Empty when it was not heard lately or the
 *  prop holds none. */
std::optional<Stand> stand_of(const Seen &seen) {
    if (seen.prop == 0 || seen.age >= kForgetTicks) {
        return {};
    }
    const auto character = peek<uint32_t>(seen.prop + kPropCharacter);
    const auto place = figure::placement(seen.prop);
    if (!character || !*character || !place) {
        return {};
    }
    const auto state = peek<uint32_t>(*character + kCharacterState);
    return Stand{*character, place->origin, seen.unshown < kShownTicks,
                 state && *state == kDeadState};
}

/** Tells whether a character is player one, whose number is zero. */
bool is_self(const Stand &stand) {
    const auto number = peek<int32_t>(stand.character);
    return number && *number == 0;
}

/** The flat distance between two places. */
float level_distance(MoTechVec3 a, MoTechVec3 b) {
    return std::hypot(a.x - b.x, a.z - b.z);
}

/** Tells whether one target is the better one: a shown one first, then the nearest. */
bool better(const Stand &a, const std::optional<Stand> &b, MoTechVec3 from) {
    if (!b) {
        return true;
    }
    if (a.shown != b->shown) {
        return a.shown;
    }
    return level_distance(a.at, from) < level_distance(b->at, from);
}

/** The stick byte for a push from minus one through one. */
uint8_t stick(float push) {
    const float byte = kStickCenterByte + std::clamp(push, -1.0f, 1.0f) * (kStickCenterByte - 1);
    return static_cast<uint8_t>(byte);
}

/** The push that closes an angle error, none once it is closed. */
float push_for(float error, float full) {
    if (std::fabs(error) < kOnTarget) {
        return 0;
    }
    const float push = std::clamp(std::fabs(error) / full, kLeastPush, 1.0f);
    return std::copysign(push, error);
}

/** Steps aside for a while when the walk forward gains no ground. */
void watch_stuck(MoTechVec3 at) {
    if (g_state.pushed == 0) {
        g_state.mark = at;
    }
    if (++g_state.pushed < kStuckWindow) {
        return;
    }
    if (level_distance(at, g_state.mark) < kStuckGain) {
        g_state.aside = kSideTicks;
        g_state.side = -g_state.side;
    }
    g_state.pushed = 0;
}

/** Walks towards a target that is far or not shown. */
void walk_to(PadInput &pad, const Stand &self, const Stand &target, float yaw_error) {
    if (g_state.aside > 0) {
        --g_state.aside;
        pad.axes[kMoveX] = stick(g_state.side);
        return;
    }
    const bool close = target.shown && level_distance(self.at, target.at) <= kNear;
    if (close || std::fabs(yaw_error) > kWalkYaw) {
        g_state.pushed = 0;
        return;
    }
    pad.axes[kMoveY] = stick(-1.0f); // up on the stick is forward
    watch_stuck(self.at);
}

/** Aims at a target, walks to it and fires when it is shown and on the sight. */
void hunt(PadInput &pad, const Stand &self, const Stand &target) {
    const float heading = peek<float>(self.character + kHeading).value_or(0);
    const float pitch = peek<float>(self.character + kAimPitch).value_or(0);
    const float east = target.at.x - self.at.x, north = target.at.z - self.at.z;
    const float range = std::hypot(east, north);
    const float rise = target.at.y + kChest - (self.at.y + kEyes);
    const float yaw_error = std::remainder(std::atan2(east, north) * kDegrees - heading, kTurn);
    const float pitch_error = std::remainder(std::atan2(rise, range) * kDegrees - pitch, kTurn);
    // A right push turns the heading down, and an up push raises the aim.
    pad.axes[kLookX] = stick(-push_for(yaw_error, kFullYaw));
    pad.axes[kLookY] = stick(-push_for(pitch_error, kFullPitch));
    walk_to(pad, self, target, yaw_error);
    const bool sighted = std::fabs(yaw_error) <= kAimYaw && std::fabs(pitch_error) <= kAimPitchMost;
    const bool fire = target.shown && sighted && range <= kRange;
    if (fire && g_state.tick % kShotPeriod < kShotHeld) {
        pad.buttons = static_cast<uint16_t>(pad.buttons | kFire);
        ++g_state.shots;
    }
    if (g_state.tick % kReportTicks == 0) {
        dfs_write_text(stderr,
                       "botplayer: at %.1f %.1f %.1f heading %.0f pitch %.0f target %.1f m yaw "
                       "error %.0f shown %d fire ticks %u\n",
                       static_cast<double>(self.at.x), static_cast<double>(self.at.y),
                       static_cast<double>(self.at.z), static_cast<double>(heading),
                       static_cast<double>(pitch), static_cast<double>(range),
                       static_cast<double>(yaw_error), target.shown ? 1 : 0, g_state.shots);
    }
}

/** Finds player one among the characters heard lately. */
std::optional<Stand> find_self() {
    for (const Seen &seen : g_state.seen) {
        const auto stand = stand_of(seen);
        if (stand && is_self(*stand)) {
            return stand;
        }
    }
    return {};
}

/** Picks the living character to hunt. */
std::optional<Stand> find_target(MoTechVec3 from) {
    std::optional<Stand> target;
    for (const Seen &seen : g_state.seen) {
        const auto stand = stand_of(seen);
        const bool enemy = stand && !stand->dead && !is_self(*stand);
        if (enemy && better(*stand, target, from)) {
            target = stand;
        }
    }
    return target;
}

/** Ages what was heard by one tick. */
void age() {
    for (Seen &seen : g_state.seen) {
        ++seen.age;
        ++seen.unshown;
    }
}
} // namespace

void start() {
    g_state = State{};
    g_state.running = true;
}

void stop() {
    g_state = State{};
}

void heard(uint32_t prop, bool shown) {
    if (!g_state.running) {
        return;
    }
    Seen *slot = &g_state.seen.front();
    for (Seen &seen : g_state.seen) {
        if (seen.prop == prop) {
            slot = &seen;
            break;
        }
        if (seen.age > slot->age) {
            slot = &seen;
        }
    }
    if (slot->prop != prop) {
        *slot = Seen{prop};
    }
    slot->age = 0;
    if (shown) {
        slot->unshown = 0;
    }
}

void drive(PadInput &pad) {
    if (!g_state.running) {
        return;
    }
    ++g_state.tick;
    const auto self = find_self();
    const auto target = self ? find_target(self->at) : std::nullopt;
    age();
    if (!self) {
        return;
    }
    pad = PadInput{};
    if (self->dead) {
        if (g_state.tick % kRevivePeriod < kReviveHeld) {
            pad.buttons = static_cast<uint16_t>(kFire | kCross);
        }
        return;
    }
    if (target) {
        hunt(pad, *self, *target);
    }
}
} // namespace dfs::botplayer
