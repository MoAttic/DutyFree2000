// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_ee_float.h"
#include "g_guest.h"

/** The native functions of util/quaternion.c. */
struct QuaternionUnit : GuestCall {
    void rotx2fquat();
    void roty2fquat();
    void rotz2fquat();
    void rot2fquat();
    void quaternionToMatrix();
    void quaternionSlerp();
    void quaternionSlerp2();
    void quaternionLerp();
    void quaternionMul();
    void quaternionInvert();
    void quaternionNormalise();
    /** Writes the quaternion of a turn about one axis, with w first. */
    void axisQuaternion(int axis);
    /** One quaternion that the call names. */
    EeFloat *quaternion(int i) const;
};
