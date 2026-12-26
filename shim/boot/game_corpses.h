// SPDX-License-Identifier: GPL-3.0-or-later
// The corpses of the guest. When a death animation ends the guest copies the dead character into a
// corpse prop and hands it to one of its spawn transitions, which fades it out and deletes it. A
// corpse taken out of its transition lies until it is handed to one again.
#pragma once
#include <cstdint>
#include <optional>

namespace dfs::corpses {
/** One corpse: its prop, its object, the model of that object, and the ticks it has lain. Held says
 *  that no transition fades it. */
struct Corpse {
    uint32_t prop = 0, object = 0, model = 0, age = 0;
    bool held = false;
};
/** Tells whether the guest still has a corpse: its prop, its object, its model and its record. */
bool stands(const Corpse &corpse);
/** The corpse of a prop and its object. Empty when the guest has none there. */
std::optional<Corpse> read(uint32_t object, uint32_t prop);
/** Takes a corpse out of the transition that fades it and shows it unfaded. False when none has
 *  it. */
bool take(const Corpse &corpse);
/** Hands a corpse to a free transition, which fades it as the console does. False when none is
 *  free. */
bool give_back(const Corpse &corpse);
} // namespace dfs::corpses
