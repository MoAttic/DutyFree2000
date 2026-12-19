// SPDX-License-Identifier: GPL-3.0-or-later
#include "com_public.h"

namespace dfs {
// Guest work units retain the original deterministic EE and VU timing.
uint64_t work_ns(uint64_t checkpoints, uint64_t calls, uint64_t pairs) {
    return checkpoints * 30 + calls * 25 + pairs * 3;
}
} // namespace dfs
