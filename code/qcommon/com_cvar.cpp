// SPDX-License-Identifier: GPL-3.0-or-later
// A cvar: a named integer setting with a range and a step.
#include "com_public.h"

namespace dfs {
bool Cvar::accepts(int candidate) const {
    return !name.empty() && step > 0 && candidate >= min && candidate <= max &&
           (int64_t(candidate) - min) % step == 0;
}

bool Cvar::set(int &value, int candidate) const {
    if (!accepts(candidate)) {
        return false;
    }
    value = candidate;
    return true;
}
} // namespace dfs
