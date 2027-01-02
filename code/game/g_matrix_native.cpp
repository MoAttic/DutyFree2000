// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_matrix_native.h"
extern "C" {
#include "g_math.h"
#include "g_util.h"
}
#include "g_cam_native.h"
#include "g_ee_math.h"
#include "sys/sys_interp.h"
#include <algorithm>
#include <array>

namespace {
/** Record offsets, sizes and limits of util/matrix.c. */
constexpr float kDegreesPerHalfTurn = 180.0f, kPiRadians = 3.14159265f;
/** The arguments of matrixLook: the eye, the direction and the up vector, eight in registers and
 * the last one on the stack. */
constexpr int kLookRegisters = 8;
constexpr int kTurnArgument = 3, kFovArgument = 1, kNearArgument = 2, kFarArgument = 3;
constexpr int kW = 3;

using EeRow = MatrixUnit::EeRow;
using Vec3 = std::array<EeFloat, kVec3Count>;
constexpr EeFloat kZero = 0.0f, kOne = 1.0f, kHalf = 0.5f, kTwo = 2.0f;

/** Writes the matrix that changes nothing. */
void set_unit(EeRow *m) {
    for (int row = 0; row < kVec4Count; ++row) {
        for (int column = 0; column < kVec4Count; ++column) {
            m[row][column] = row == column ? kOne : kZero;
        }
    }
}

/** Writes the last row of a matrix. */
void set_translation(EeRow *m, const Vec3 &at) {
    std::copy(at.begin(), at.end(), m[kW]);
}

/** Writes the turn about one axis by the two axes that it moves. */
void set_turn(EeRow *m, int first, int second, EeFloat angle) {
    set_unit(m);
    const EeFloat s = ee_sin(angle), c = ee_cos(angle);
    m[first][second] = s;
    m[first][first] = c;
    m[second][second] = c;
    m[second][first] = -s;
}

/** Writes the turn about z, then x, then y, and a translation. */
void set_turns(EeRow *m, const Vec3 &angles, const Vec3 &at) {
    const EeFloat sx = ee_sin(angles[0]), cx = ee_cos(angles[0]);
    const EeFloat sy = ee_sin(angles[1]), cy = ee_cos(angles[1]);
    const EeFloat sz = ee_sin(angles[2]), cz = ee_cos(angles[2]);
    const EeFloat sxsy = sx * sy, sxcy = sx * cy;
    set_unit(m);
    m[0][0] = cz * cy + sz * sxsy;
    m[0][1] = sz * cx;
    m[0][2] = cz * -sy + sz * sxcy;
    m[1][0] = -sz * cy + cz * sxsy;
    m[1][1] = cz * cx;
    m[1][2] = sz * sy + cz * sxcy;
    m[2][0] = cx * sy;
    m[2][1] = -sx;
    m[2][2] = cx * cy;
    set_translation(m, at);
}

/** The dot product. */
EeFloat dot(const Vec3 &a, const Vec3 &b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

/** The cross product. */
Vec3 cross(const Vec3 &a, const Vec3 &b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

/** Scales a vector to a length, which is one or minus one. */
Vec3 with_length(Vec3 v, EeFloat length) {
    const EeFloat scale = length / ee_sqrt(dot(v, v));
    for (EeFloat &part : v) {
        part *= scale;
    }
    return v;
}

/** Writes the view from an eye along a direction. */
void set_look(EeRow *m, const Vec3 &eye, const Vec3 &direction, const Vec3 &up) {
    const Vec3 back = with_length(direction, -kOne);
    const Vec3 right = with_length(cross(up, back), kOne);
    const Vec3 above = with_length(cross(back, right), kOne);
    const std::array<const Vec3 *, kVec3Count> axes = {&right, &above, &back};
    for (int column = 0; column < kVec3Count; ++column) {
        const Vec3 &axis = *axes[static_cast<size_t>(column)];
        for (int row = 0; row < kVec3Count; ++row) {
            m[row][column] = axis[static_cast<size_t>(row)];
        }
        m[kW][column] = -dot(eye, axis);
        m[column][kW] = kZero;
    }
    m[kW][kW] = kOne;
}

/** A vector times one column of a matrix. The vector units of the EE take the matrix first. */
EeFloat column_product(const EeRow *m, const Vec3 &v, int column, bool matrix_first) {
    EeFloat sum = matrix_first ? m[0][column] * v[0] : v[0] * m[0][column];
    for (int row = 1; row < kVec3Count; ++row) {
        const EeFloat part = v[static_cast<size_t>(row)];
        sum += matrix_first ? m[row][column] * part : part * m[row][column];
    }
    return sum;
}

Vec3 taken(const EeFloat *v) {
    return {v[0], v[1], v[2]};
}

/** Turns a vector by a matrix in place. */
void turn(const EeRow *m, EeFloat *v, bool matrix_first) {
    const Vec3 in = taken(v);
    for (int i = 0; i < kVec3Count; ++i) {
        v[i] = column_product(m, in, i, matrix_first);
    }
}

/** Gives the quaternion of the turn that a matrix holds. */
std::array<EeFloat, kVec4Count> turn_of(const EeRow *m) {
    std::array<EeFloat, kVec4Count> q;
    const EeFloat trace = m[0][0] + m[1][1] + m[2][2];
    if (trace > kZero) {
        const EeFloat root = ee_sqrt(trace + kOne);
        const EeFloat scale = kHalf / root;
        return {(m[1][2] - m[2][1]) * scale, (m[2][0] - m[0][2]) * scale,
                (m[0][1] - m[1][0]) * scale, root * kHalf};
    }
    int i = m[1][1] > m[0][0] ? 1 : 0;
    if (m[2][2] > m[i][i]) {
        i = 2;
    }
    const int j = (i + 1) % kVec3Count, k = (j + 1) % kVec3Count;
    const EeFloat root = ee_sqrt((m[i][i] - (m[j][j] + m[k][k])) + kOne);
    const EeFloat scale = kHalf / root;
    q[static_cast<size_t>(i)] = root * kHalf;
    q[static_cast<size_t>(j)] = (m[i][j] + m[j][i]) * scale;
    q[static_cast<size_t>(k)] = (m[i][k] + m[k][i]) * scale;
    q[kW] = (m[j][k] - m[k][j]) * scale;
    return q;
}
} // namespace

EeRow *MatrixUnit::rows(int i) const {
    return memory<EeRow>(arg(i), kVec4Count);
}

EeFloat *MatrixUnit::numbers(int i, uint32_t count) const {
    return memory<EeFloat>(arg(i), count);
}

EeFloat MatrixUnit::number(int i) const {
    return ctx->f[kFpArg0 + i];
}

/** Writes the turn about the x axis. */
void MatrixUnit::matrixRotX() {
    set_turn(rows(0), 1, 2, number(0));
}

/** Writes the turn about the y axis. */
void MatrixUnit::matrixRotY() {
    set_turn(rows(0), 2, 0, number(0));
}

/** Writes the turn about the z axis. */
void MatrixUnit::matrixRotZ() {
    set_turn(rows(0), 0, 1, number(0));
}

/** Writes the turn about z, then x, then y. */
void MatrixUnit::matrixRotZXY() {
    set_turns(rows(0), {number(0), number(1), number(2)}, {});
}

/** Writes a turn about the y axis and a translation. */
void MatrixUnit::matrixTransRotY() {
    set_turn(rows(0), 2, 0, number(kTurnArgument));
    set_translation(rows(0), {number(0), number(1), number(2)});
}

/** Writes the turn about z, then x, then y, and a translation. */
void MatrixUnit::matrixTransRotZXY() {
    constexpr int kAngles = 3;
    set_turns(rows(0), {number(kAngles), number(kAngles + 1), number(kAngles + 2)},
              {number(0), number(1), number(2)});
}

/** Writes a translation. */
void MatrixUnit::matrixTrans() {
    set_unit(rows(0));
    matrixSetTrans();
}

/** Sets the translation of a matrix. */
void MatrixUnit::matrixSetTrans() {
    set_translation(rows(0), {number(0), number(1), number(2)});
}

/** Writes one scale for the three axes. */
void MatrixUnit::matrixScale() {
    EeRow *const m = rows(0);
    set_unit(m);
    for (int i = 0; i < kVec3Count; ++i) {
        m[i][i] = number(0);
    }
}

/** Scales what a matrix gives for x. */
void MatrixUnit::matrixDoScaleX() {
    EeRow *const m = rows(0);
    for (int row = 0; row < kVec4Count; ++row) {
        m[row][0] *= number(0);
    }
}

/** Writes one scale for each axis. */
void MatrixUnit::matrixScaleSet() {
    EeRow *const m = rows(0);
    set_unit(m);
    for (int i = 0; i < kVec3Count; ++i) {
        m[i][i] = number(i);
    }
}

/** Writes the view from an eye along a direction. */
void MatrixUnit::matrixLook() {
    std::array<EeFloat, kLookRegisters + 1> v;
    for (int i = 0; i < kLookRegisters; ++i) {
        v[static_cast<size_t>(i)] = number(i);
    }
    v.back() = *memory<EeFloat>(getRegU32(ctx, kStackPointerRegister));
    const auto part = [&v](size_t i) { return Vec3{v.at(i), v.at(i + 1), v.at(i + 2)}; };
    set_look(rows(0), part(0), part(kVec3Count), part(size_t{2} * kVec3Count));
}

/** Writes the view from an eye at a target and notes it as the view of the camera. */
void MatrixUnit::matrixLookAt() {
    const Vec3 eye = taken(numbers(1, kVec3Count)), target = taken(numbers(2, kVec3Count));
    EeRow *const m = rows(0);
    set_look(m, eye, {target[0] - eye[0], target[1] - eye[1], target[2] - eye[2]},
             taken(numbers(kArg3, kVec3Count)));
    // The look at is the view state of the next camTick. The last one before it is the view of
    // that tick.
    dfs::sys::live_camera().capture(&matrix(0)[0][0]);
}

/** The projection from an aspect, widened by the host scale, and a vertical field of view, replaced
 *  by the override when one is set. */
void MatrixUnit::matrixPerspective() {
    const uint32_t out = arg(0);
    const float fovy = ctx->f[kFpArg0 + kFovArgument];
    const float degrees = fovy * kDegreesPerHalfTurn / kPiRadians;
    const EeFloat aspect = ctx->f[kFpArg0] * dfs_viewAspectScale();
    const bool replaced = dfs_viewFovOverride() > 0;
    const EeFloat half =
        EeFloat(replaced ? dfs_viewFov(degrees) * kPiRadians / kDegreesPerHalfTurn : fovy) * kHalf;
    const EeFloat front = number(kNearArgument), back = number(kFarArgument);
    const EeFloat depth = back - front, height = ee_cos(half) / ee_sin(half);
    EeRow *const m = rows(0);
    for (int row = 0; row < kVec4Count; ++row) {
        std::fill_n(m[row], kVec4Count, kZero);
    }
    m[0][0] = height / aspect;
    m[1][1] = height;
    m[2][2] = -(front + back) / depth;
    m[2][kW] = -kOne;
    m[kW][2] = -(front * back * kTwo) / depth;
    // The guest takes tanY from the player fov right after this call, so a fov override goes
    // there too. The scope or weapon zoom field the game asked for is scaled by the override
    // over 60, never flattened to it.
    const uint32_t player = camera_player(*this);
    if (replaced && player && word(player + kPlayerProjection) == out) {
        *memory<float>(player + kPlayerFov) = dfs_viewFov(degrees);
    }
}

/** Writes the projection that keeps the size of things at every distance. */
void MatrixUnit::matrixOrtho() {
    EeRow *const m = rows(0);
    set_unit(m);
    // The planes come as the left, bottom, right, top, near and far one.
    constexpr int kOpposite = 2, kDepthPlane = 4;
    for (int i = 0; i < 2; ++i) {
        const EeFloat low = number(i), high = number(i + kOpposite);
        m[i][i] = kTwo / (high - low);
        m[kW][i] = (high + low) / (low - high);
    }
    const EeFloat front = number(kDepthPlane), back = number(kDepthPlane + 1);
    m[2][2] = kTwo / (front - back);
    m[kW][2] = (back + front) / (front - back);
}

/** Moves a point by a matrix. It runs many times in a frame and stays on the floats of the host. */
void MatrixUnit::matrixVecMul() {
    util_matrixVecMul(matrix(0), vec(1, kVec3Count));
}

/** Moves a point by a matrix as the vector unit does. */
void MatrixUnit::matrixVecMulAligned() {
    const EeRow *const m = rows(0);
    EeFloat *const v = numbers(1, kVec4Count);
    const Vec3 in = taken(v);
    for (int i = 0; i < kVec3Count; ++i) {
        v[i] = column_product(m, in, i, true) + m[kW][i];
    }
}

/** Moves a point by a matrix into four numbers. */
void MatrixUnit::matrixVec3Mul4() {
    const EeRow *const m = rows(0);
    const Vec3 in = taken(numbers(1, kVec3Count));
    EeFloat *const out = numbers(2, kVec4Count);
    for (int i = 0; i < kVec4Count; ++i) {
        out[i] = column_product(m, in, i, false) + m[kW][i];
    }
}

/** Moves a point by a matrix into four numbers as the vector unit does. */
void MatrixUnit::matrixVec3Mul4Aligned() {
    const EeRow *const m = rows(0);
    const Vec3 in = taken(numbers(1, kVec3Count));
    EeFloat *const out = numbers(2, kVec4Count);
    for (int i = 0; i < kVec4Count; ++i) {
        out[i] = column_product(m, in, i, true) + m[kW][i];
    }
}

/** Turns a vector by a matrix. */
void MatrixUnit::matrixVecRot() {
    turn(rows(0), numbers(1, kVec3Count), false);
}

/** Turns a vector by a matrix as the vector unit does. */
void MatrixUnit::matrixVecRotAligned() {
    turn(rows(0), numbers(1, kVec4Count), true);
}

/** Moves a point by the translation of a matrix. */
void MatrixUnit::matrixVecTrans() {
    const EeRow *const m = rows(0);
    EeFloat *const v = numbers(1, kVec3Count);
    for (int i = 0; i < kVec3Count; ++i) {
        v[i] += m[kW][i];
    }
}

/** Writes the quaternion of the turn that a matrix holds. */
void MatrixUnit::matrixToQuaternion() {
    const auto q = turn_of(rows(1));
    std::copy(q.begin(), q.end(), numbers(0, kVec4Count));
}

/** Does the same. The game has a second copy of the function. */
void MatrixUnit::matrixToQuaternionNew() {
    matrixToQuaternion();
}

/** Copies the matrix of one joint to another. */
void MatrixUnit::calInbetweenMatrix() {
    util_calInbetweenMatrix(matrix(1), matrix(2));
}

/** Writes the turn about an axis of length one by an angle in degrees. */
void MatrixUnit::matrixroll() {
    const EeFloat angle = number(0) * EeFloat(kPiRadians) / EeFloat(kDegreesPerHalfTurn);
    const EeFloat s = ee_sin(angle), c = ee_cos(angle), t = kOne - c;
    const Vec3 axis = taken(numbers(1, kVec3Count));
    const EeFloat x = axis[0], y = axis[1], z = axis[2];
    EeRow *const m = rows(0);
    set_unit(m);
    m[0][0] = t * (x * x) + c;
    m[0][1] = t * x * y - s * z;
    m[0][2] = t * x * z + s * y;
    m[1][0] = t * x * y + s * z;
    m[1][1] = t * (y * y) + c;
    m[1][2] = t * y * z - s * x;
    m[2][0] = t * x * z - s * y;
    m[2][1] = t * y * z + s * x;
    m[2][2] = t * (z * z) + c;
}

/** Blends two matrices part by part. */
void MatrixUnit::matrixLerp() {
    const EeFloat t = number(0), s = kOne - t;
    const EeRow *const from = rows(0), *const to = rows(1);
    EeRow *const out = rows(2);
    for (int row = 0; row < kVec4Count; ++row) {
        for (int column = 0; column < kVec4Count; ++column) {
            out[row][column] = s * from[row][column] + t * to[row][column];
        }
    }
}

/** Reads three angles from a matrix as the game does: the second one comes from the translation,
 *  unless the first is a quarter turn. There the game divides by zero, which the EE takes as its
 *  largest number. */
void MatrixUnit::matrix2Euler() {
    const EeRow *const m = rows(0);
    EeFloat *const out = numbers(1, kVec3Count);
    const EeFloat s = -m[1][kW];
    if (s == kOne) {
        const EeFloat largest = EeFloat::raw(ps2fp::kMax);
        const EeFloat second = ee_asin(m[2][kW] * largest), third = ee_asin(m[1][2] * largest);
        out[0] = ee_asin(s);
        out[1] = second;
        out[2] = third;
        return;
    }
    const EeFloat second = ee_asin(-m[kW][2]);
    out[0] = ee_asin(s);
    out[1] = second;
    out[2] = kZero;
}
