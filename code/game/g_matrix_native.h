// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_ee_float.h"
#include "g_guest.h"

/** The native functions of util/matrix.c. */
struct MatrixUnit : GuestCall {
    void matrixRotX();
    void matrixRotY();
    void matrixRotZ();
    void matrixRotZXY();
    void matrixTransRotY();
    void matrixTransRotZXY();
    void matrixTrans();
    void matrixSetTrans();
    void matrixScale();
    void matrixDoScaleX();
    void matrixScaleSet();
    void matrixLook();
    void matrixLookAt();
    void matrixPerspective();
    void matrixOrtho();
    void matrixVecMul();
    void matrixVecMulAligned();
    void matrixVec3Mul4();
    void matrixVec3Mul4Aligned();
    void matrixVecRot();
    void matrixVecRotAligned();
    void matrixVecTrans();
    void matrixToQuaternion();
    void matrixToQuaternionNew();
    void calInbetweenMatrix();
    void matrixroll();
    void matrixLerp();
    void matrix2Euler();
    /** One row of a matrix in guest memory. */
    using EeRow = EeFloat[kVec4Count];
    /** The matrix that the call names. */
    EeRow *rows(int i) const;
    /** The numbers that the call points at. */
    EeFloat *numbers(int i, uint32_t count) const;
    /** A float that the call passes in a register. */
    EeFloat number(int i) const;
};
