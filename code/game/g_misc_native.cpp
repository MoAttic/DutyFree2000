// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_misc_native.h"
extern "C" {
#include "g_math.h"
#include "g_util.h"
}

/** Returns the exponent of the power of two that holds a number. */
void MiscUnit::PowerOf2() {
    result(util_PowerOf2(arg(0)));
}

/** Lists the items from the largest key down. */
void MiscUnit::bubbleSort() {
    int n = static_cast<int32_t>(arg(2));
    if (n <= 0) {
        return;
    }
    const auto count = static_cast<uint32_t>(n);
    auto out = memory<uint32_t>(arg(1), count);
    dfs_bubbleSort(memory<int32_t>(arg(0), 2 * count), out, n, arg(0));
}
