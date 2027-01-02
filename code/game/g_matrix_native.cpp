// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_matrix_native.h"
extern "C" {
#include "g_math.h"
#include "g_util.h"
}
#include "g_cam_native.h"
#include "sys/sys_interp.h"

namespace {
/** Record offsets, sizes and limits of util/matrix.c. */
constexpr float kDegreesPerHalfTurn = 180.0f;
constexpr int kFpArg2 = 14;
constexpr float kPiRadians = 3.14159265f;
} // namespace

/** Sets the translation of a matrix. */
void MatrixUnit::matrixSetTrans() {
    util_matrixSetTrans(matrix(0), ctx->f[kFpArg0], ctx->f[kFpArg1], ctx->f[kFpArg2]);
}

/** Turns a vector by a matrix. */
void MatrixUnit::matrixVecMul() {
    util_matrixVecMul(matrix(0), vec(1, kVec3Count));
}

/** Copies the matrix of one joint to another. */
void MatrixUnit::calInbetweenMatrix() {
    util_calInbetweenMatrix(matrix(1), matrix(2));
}

/** The guest builds the projection from an aspect, widened by the host scale, and a vertical field
 *  of view, replaced by the override when one is set. */
void MatrixUnit::matrixPerspective() {
    const uint32_t out = arg(0);
    const float fovy = ctx->f[kFpArg1];
    const float degrees = fovy * kDegreesPerHalfTurn / kPiRadians;
    ctx->f[kFpArg0] *= dfs_viewAspectScale();
    if (dfs_viewFovOverride() > 0) {
        ctx->f[kFpArg1] = dfs_viewFov(degrees) * kPiRadians / kDegreesPerHalfTurn;
    }
    runBody();
    // The guest takes tanY from the player fov right after this call, so a fov override goes
    // there too. The scope or weapon zoom field the game asked for is scaled by the override
    // over 60, never flattened to it.
    const uint32_t player = camera_player(*this);
    if (dfs_viewFovOverride() > 0 && player && word(player + kPlayerProjection) == out) {
        *memory<float>(player + kPlayerFov) = dfs_viewFov(degrees);
    }
}

/** Builds the look at matrix of the guest and notes it as the view of the camera. */
void MatrixUnit::matrixLookAt() {
    const uint32_t out = arg(0);
    runBody();
    // The look at is the view state of the next camTick. The last one before it is the view of
    // that tick.
    dfs::sys::live_camera().capture(&memory<Row>(out, kVec4Count)[0][0]);
}
