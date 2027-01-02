// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_quaternion_native.h"
extern "C" {
#include "g_util.h"
}

/** Inverts a quaternion. */
void QuaternionUnit::quaternionInvert() {
    util_quaternionInvert(vec(0), vec(1));
}
