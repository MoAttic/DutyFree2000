// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_frontred_native.h"

namespace {
/** Record offsets, sizes and limits of front/frontred.c. */
constexpr int kLevelEntryBytes = 8;
} // namespace

/** Counts the front end levels while giving the scheduler its checkpoints. */
void FrontRedUnit::frontredReset() {
    auto &count = slot(globals.numlevels);
    for (count = 0; word(globals.levels + kLevelEntryBytes * count); ++count) {
        if (count && runtime->eeCheckpointDue()) {
            return;
        }
    }
}
