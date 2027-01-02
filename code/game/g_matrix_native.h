// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of util/matrix.c. */
struct MatrixUnit : GuestCall {
    void matrixSetTrans();
    void matrixVecMul();
    void calInbetweenMatrix();
    void matrixPerspective();
    void matrixLookAt();
};
