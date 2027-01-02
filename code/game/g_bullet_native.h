// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of gun/bullet.c. */
struct BulletUnit : GuestCall {
    void bulletGetGroupType();
    void bulletTypeExplosive();
    void addhead();
    void addtail();
    /** Puts a bullet at an end of a list. */
    void insertBullet(bool head);
};
