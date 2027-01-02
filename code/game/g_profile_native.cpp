// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_profile_native.h"
#include <span>

namespace {
/** One timed part of a frame. */
struct ProfileEntry {
    int32_t active, timing;
    float time;
    int32_t start, end;
    uint32_t name, colour;
};
constexpr uint32_t kProfileEntries = 20, kProfileEntryBytes = 28;
static_assert(sizeof(ProfileEntry) == kProfileEntryBytes);

/** Every entry of the guest. */
std::span<ProfileEntry> entries(const GuestCall &call) {
    return {call.memory<ProfileEntry>(call.globals.profdata, kProfileEntries), kProfileEntries};
}
} // namespace

/** Frees every entry. */
void ProfileUnit::profileRestart() {
    for (ProfileEntry &entry : entries(*this)) {
        entry.active = 0;
        entry.name = 0;
    }
}

/** Frees every entry for a new level. */
void ProfileUnit::profileReset() {
    profileRestart();
}

/** Clears the time of every entry in use. */
void ProfileUnit::profileTick() {
    for (ProfileEntry &entry : entries(*this)) {
        if (entry.active) {
            entry.time = 0;
        }
    }
}
