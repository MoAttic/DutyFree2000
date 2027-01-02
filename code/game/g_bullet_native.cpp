// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_bullet_native.h"
extern "C" {
#include "g_state.h"
}

/** Returns the group of a bullet type. */
void BulletUnit::bulletGetGroupType() {
    result(dfs_bulletGetGroupType(sarg(0)));
}

/** Tells whether a bullet type explodes. */
void BulletUnit::bulletTypeExplosive() {
    result(dfs_bulletTypeExplosive(sarg(0)));
}

/** Puts a bullet at an end of a list. */
void BulletUnit::insertBullet(bool head) {
    auto end = memory<int32_t>((head ? globals.head : globals.tail) + arg(1) * kWordBytes);
    auto links = *memory<uint32_t>(globals.bullets) + kWordBytes;
    auto node = memory<BulletLinks>(links + arg(0) * BulletStride);
    auto neighbor = memory<BulletLinks>(links + static_cast<uint32_t>(*end) * BulletStride);
    dfs_insertBullet(node, neighbor, end, sarg(0), head);
}

/** Puts a bullet at the head of a list. */
void BulletUnit::addhead() {
    insertBullet(true);
}

/** Puts a bullet at the tail of a list. */
void BulletUnit::addtail() {
    insertBullet(false);
}
