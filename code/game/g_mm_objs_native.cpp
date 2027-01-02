// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_mm_objs_native.h"
extern "C" {
#include "g_environment.h"
}

/** Returns the number of free debug menu items. */
void MmObjsUnit::debugitems() {
    result(word(globals.numfreeitems));
}

/** Takes one item from the free menu item list. */
void MmObjsUnit::mmAllocItem() {
    auto &head = slot(globals.freeitems);
    auto item = head;
    if (item) {
        dfs_claimItem(memory<uint32_t>(item, 2), &head, &slot(globals.numfreeitems));
    }
    result(item);
}
