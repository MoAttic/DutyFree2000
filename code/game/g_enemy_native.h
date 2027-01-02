// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of enemy/enemy.c. */
struct EnemyUnit : GuestCall {
    void enemyAddToWeaponList();
    void enemyAddToBagList();
    void enemyAddToHealthList();
    void enemyAddToDropList();
    void enemyGetNumBases();
    void enemyGetBase();
    void enemyAddToEscortList();
    void enemyOnPad();
    void enemyGetTargetPad();
};
