// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"
extern "C" {
#include "g_session.h"
}

/** A taken loop back edge is a scheduler checkpoint in the recompiled guest. */
inline GuestLoop guest_loop(GuestCall &call) {
    return {call.runtime,
            [](void *runtime) { static_cast<PS2Runtime *>(runtime)->eeCheckpointDue(); }};
}
