// SPDX-License-Identifier: GPL-3.0-or-later
// The guest work clock: how many nanoseconds of guest time a measure of work stands for.
#include "com_public.h"

namespace dfs {
namespace {
// Guest work units retain the original deterministic EE and VU timing.
constexpr uint64_t kNsPerCheckpoint = 30;
constexpr uint64_t kNsPerCall = 25;
constexpr uint64_t kNsPerPair = 3;
} // namespace

uint64_t work_ns(uint64_t checkpoints, uint64_t calls, uint64_t pairs) {
    return checkpoints * kNsPerCheckpoint + calls * kNsPerCall + pairs * kNsPerPair;
}
} // namespace dfs
