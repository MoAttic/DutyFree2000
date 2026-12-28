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
constexpr uint32_t kHeading = 2972;
/** From a player record: the prop of its character. From a prop: its turn in degrees. */
constexpr uint32_t kPlayerProp = 384, kPropTurn = 80;
// ---- the pad: the right stick looks, the left one moves, R1 fires and cross confirms. The look
// stick stays level, since the guest aims the height of a shot by itself.
constexpr size_t kLookX = 0, kMoveX = 2, kMoveY = 3;
constexpr uint16_t kFire = 1u << 11, kCross = 1u << 14;
// ---- how it plays, in meters, degrees and ticks
constexpr size_t kMostCharacters = 32;
constexpr uint32_t kForgetTicks = 30, kShownTicks = 6;
constexpr float kRange = 40.0f, kNear = 5.0f, kAimYaw = 6.0f, kWalkYaw = 45.0f;
/** The error that pushes the look stick all the way, and the least push the guest heeds. */
constexpr float kFullYaw = 45.0f, kLeastPush = 0.3f, kOnTarget = 1.0f;
/** A player who neither moved nor turned this long is taken for dead. The guest keeps no flag of
 *  that which the host knows, and a press of fire and cross brings the player back. */
constexpr uint32_t kFrozenTicks = 120;
constexpr float kFrozenStep = 0.02f, kFrozenTurn = 0.2f;
/** The trigger is let go between shots, which single shot weapons need. */
constexpr uint32_t kShotPeriod = 12, kShotHeld = 8, kRevivePeriod = 60, kReviveHeld = 6;
/** A walk that gains less than this in one window is stuck, and then it steps aside. */
constexpr uint32_t kStuckWindow = 45, kSideTicks = 40, kReportTicks = 120;
/** A character that dies this near holds the view this long, so that its fall is seen. */
constexpr uint32_t kWatchTicks = 90;
constexpr float kWatchRange = 15.0f;
constexpr float kStuckGain = 0.3f, kDegrees = 57.2957795f, kTurn = 360.0f;

/** One character the guest animates. */
struct Seen {
    uint32_t prop = 0, age = kForgetTicks, unshown = kShownTicks;
    bool living = false;
};
/** Where a living or dead character stands now. */
struct Stand {
    uint32_t prop = 0, character = 0;
    MoTechVec3 at{};
    bool shown = false, dead = false;
};
/** The look stick: the push of the last tick, the heading it was read at, and how the heading has
 *  followed the pushes so far. It starts from a right push turning the heading down. */
struct Look {
    float push = 0, angle = 0, follows = -1.0f;
};
/** Everything the controller remembers between two ticks. */
struct State {
    std::array<Seen, kMostCharacters> seen{};
    bool running = false;
    uint32_t tick = 0, pushed = 0, aside = 0, shots = 0;
    float side = 1.0f;
    MoTechVec3 mark{};
    Look yaw{};
    uint32_t frozen = 0;
    float facing = 0;
    MoTechVec3 stood{};
    PlayerPointer player = nullptr;
    uint32_t watching = 0;
    MoTechVec3 fall{};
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
    return Stand{seen.prop, *character, place->origin, seen.unshown < kShownTicks,
                 state && *state == kDeadState};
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
float push_for(float error) {
    if (std::fabs(error) < kOnTarget) {
        return 0;
    }
    const float push = std::clamp(std::fabs(error) / kFullYaw, kLeastPush, 1.0f);
    return std::copysign(push, error);
}

/** Gives the push that closes the error of the heading, and learns from the last push which
 *  way the angle follows it. */
float look(Look &axis, float angle, float error) {
    axis.follows += std::remainder(angle - axis.angle, kTurn) * axis.push;
    axis.angle = angle;
    axis.push = std::copysign(1.0f, axis.follows) * push_for(error);
    return axis.push;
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

/** The turn that faces a place, in degrees from the heading. */
float yaw_to(const Stand &self, MoTechVec3 at, float heading) {
    const float east = at.x - self.at.x, north = at.z - self.at.z;
    return std::remainder(std::atan2(east, north) * kDegrees - heading, kTurn);
}

/** Turns to where a character fell and stands there, with no step and no shot. */
void watch_fall(PadInput &pad, const Stand &self) {
    --g_state.watching;
    g_state.pushed = 0;
    const float heading = peek<float>(self.character + kHeading).value_or(0);
    pad.axes[kLookX] = stick(look(g_state.yaw, heading, yaw_to(self, g_state.fall, heading)));
}

/** Aims at a target, walks to it and fires when it is shown and on the sight. */
void hunt(PadInput &pad, const Stand &self, const Stand &target) {
    const float heading = peek<float>(self.character + kHeading).value_or(0);
    const float range = level_distance(self.at, target.at);
    const float yaw_error = yaw_to(self, target.at, heading);
    pad.axes[kLookX] = stick(look(g_state.yaw, heading, yaw_error));
    walk_to(pad, self, target, yaw_error);
    const bool fire = target.shown && std::fabs(yaw_error) <= kAimYaw && range <= kRange;
    if (fire && g_state.tick % kShotPeriod < kShotHeld) {
        pad.buttons = static_cast<uint16_t>(pad.buttons | kFire);
        ++g_state.shots;
    }
    if (g_state.tick % kReportTicks == 0) {
        const float turn = peek<float>(self.prop + kPropTurn).value_or(0);
        dfs_write_text(stderr,
                       "botplayer: at %.1f %.1f %.1f heading %.0f turn %.0f target %.1f m yaw "
                       "error %.0f shown %d fire ticks %u frozen %u\n",
                       static_cast<double>(self.at.x), static_cast<double>(self.at.y),
                       static_cast<double>(self.at.z), static_cast<double>(heading),
                       static_cast<double>(turn), static_cast<double>(range),
                       static_cast<double>(yaw_error), target.shown ? 1 : 0, g_state.shots,
                       g_state.frozen);
    }
}

/** Reads player one from the record of the current player. Empty in menus, which have no prop.
 */
std::optional<Stand> find_self() {
    const auto player = peek<uint32_t>(g_state.player());
    const auto prop = player ? peek<uint32_t>(*player + kPlayerProp) : std::nullopt;
    return prop && *prop ? stand_of(Seen{*prop, 0, kShownTicks}) : std::nullopt;
}

/** What the characters heard lately, other than player one, hold. */
struct Others {
    bool any = false;
    std::optional<Stand> target;
};

/** Starts to watch a character that lived a tick ago and has died near player one. */
void note_death(Seen &seen, const Stand &stand, MoTechVec3 from) {
    const bool died = seen.living && stand.dead;
    seen.living = !stand.dead;
    if (died && g_state.watching == 0 && level_distance(stand.at, from) <= kWatchRange) {
        g_state.watching = kWatchTicks;
        g_state.fall = stand.at;
    }
}

/** Picks the living character to hunt, notes who died and tells whether any other one is heard.
 */
Others find_others(const Stand &self) {
    Others others;
    for (Seen &seen : g_state.seen) {
        const auto stand = stand_of(seen);
        if (!stand || stand->prop == self.prop) {
            continue;
        }
        others.any = true;
        note_death(seen, *stand, self.at);
        if (!stand->dead && better(*stand, others.target, self.at)) {
            others.target = stand;
        }
    }
    return others;
}

/** Presses fire and cross now and then while player one neither moves nor turns. */
void revive(PadInput &pad, const Stand &self) {
    const float facing = peek<float>(self.character + kHeading).value_or(0);
    const bool still = level_distance(self.at, g_state.stood) < kFrozenStep &&
                       std::fabs(facing - g_state.facing) < kFrozenTurn;
    g_state.frozen = still ? g_state.frozen + 1 : 0;
    g_state.stood = self.at;
    g_state.facing = facing;
    if (g_state.frozen >= kFrozenTicks && g_state.tick % kRevivePeriod < kReviveHeld) {
        pad.buttons = static_cast<uint16_t>(pad.buttons | kFire | kCross);
    }
}

/** Ages what was heard by one tick. */
void age() {
    for (Seen &seen : g_state.seen) {
        ++seen.age;
        ++seen.unshown;
    }
}
} // namespace

void start(PlayerPointer player) {
    g_state = State{};
    g_state.player = player;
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
    const Others others = self ? find_others(*self) : Others{};
    age();
    if (!self || !others.any) {
        return;
    }
    pad = PadInput{};
    if (g_state.watching > 0) {
        watch_fall(pad, *self);
    } else if (others.target) {
        hunt(pad, *self, *others.target);
    }
    revive(pad, *self);
}
} // namespace dfs::botplayer
