// SPDX-License-Identifier: GPL-3.0-or-later
// The mouse look between the host input and the guest view. A command carries the turn of a tick,
// so every machine of a match turns the same view by the same angle.
#pragma once
#include "client/in_look.h"
#include "sys/sys_interp.h"
#include <functional>
#include <optional>

namespace dfs::look {
/** Names the local input seat behind a guest player, nothing for a player of another machine. */
using SeatOf = std::function<std::optional<unsigned>(unsigned player)>;
/** Lets the mouse of each seat turn the view of its player. */
void start(SeatOf seat_of);
/** Takes the hooks away. */
void stop();
/** How far a picture may turn past the camera of the guest, in degrees at the normal field of view.
 *  The guest draws only what its own view sees, so more would show missing rooms at the edge. This
 *  is what a turn of 180 degrees a second covers in a tick, which the way to the next view shows
 *  past the drawn one anyway. A scope lets it turn less, in proportion. */
inline constexpr double kLateLimitDegrees = 3.0;
/** Turns the view that a picture shows of a camera tick by what the mouse of player one did and the
 *  view does not hold yet: in the later ticks, in the turn that waits for the guest and in the
 *  counts that wait for the next tick. Nothing is taken, so the tick still turns all of it. */
void late(uint64_t tick, const sys::PicturePlace &place, float (&view)[sys::kMatrixFloats]);
} // namespace dfs::look
