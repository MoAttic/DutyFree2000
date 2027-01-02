// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of util/quaternion.c. */
struct QuaternionUnit : GuestCall {
    void quaternionInvert();
};
