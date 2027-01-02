// SPDX-License-Identifier: GPL-3.0-or-later
// The float functions of the C library of the guest, on the float rules of the EE.
#pragma once
#include "g_ee_float.h"

/** The sine of an angle in radians. */
EeFloat ee_sin(EeFloat x);
/** The cosine of an angle in radians. */
EeFloat ee_cos(EeFloat x);
/** The arc sine in radians, zero for a value outside -1 to 1. */
EeFloat ee_asin(EeFloat x);
/** The arc cosine in radians, zero for a value outside -1 to 1. */
EeFloat ee_acos(EeFloat x);
/** The square root. The library rounds it to the nearest float. The value MUST NOT be negative. */
EeFloat ee_sqrt(EeFloat x);
/** The largest whole number that is not above the value. */
EeFloat ee_floor(EeFloat x);
