// SPDX-License-Identifier: GPL-3.0-or-later
// The mouse look between the host input and the guest view. A command carries the turn of a tick,
// so every machine of a match turns the same view by the same angle.
#pragma once
#include "client/in_look.h"
#include <functional>
#include <optional>

namespace dfs::look {
/** Names the local input seat behind a guest player, nothing for a player of another machine. */
using SeatOf = std::function<std::optional<unsigned>(unsigned player)>;
/** Lets the mouse of each seat turn the view of its player. */
void start(SeatOf seat_of);
/** Takes the hooks away. */
void stop();
/** The rotation from the view of the last tick to the view of now, for a picture between two
 *  ticks. It is the view of player one, who holds the mouse. */
MoTechLookRotation late();
} // namespace dfs::look
