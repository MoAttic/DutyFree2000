// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_quaternion_native.h"
#include "g_ee_math.h"
#include <algorithm>
#include <array>

namespace {
/** Record offsets, sizes and limits of util/quaternion.c. */
constexpr int kW = 3;
constexpr EeFloat kHalfTurnQuarter = 1.57079637f, kSmallestStep = 1.1920929e-7f;

using Quaternion = std::array<EeFloat, kVec4Count>;

/** Writes a quaternion to guest memory. */
void put(EeFloat *out, const Quaternion &q) {
    std::memcpy(out, q.data(), sizeof q);
}

/** The square of the length of a quaternion. */
EeFloat square(const EeFloat *q) {
    return q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[kW] * q[kW];
}

/** The shares of two quaternions in a blend. */
struct Shares {
    EeFloat first, second;
};

/** The shares on the arc between two quaternions, by the cosine of the angle between them. */
Shares arc_shares(EeFloat cosine, EeFloat t) {
    const EeFloat one = 1.0f;
    if (!(one + cosine > kSmallestStep)) {
        return {ee_sin((one - t) * kHalfTurnQuarter), -ee_sin(t * kHalfTurnQuarter)};
    }
    if (!(one - cosine > kSmallestStep)) {
        return {one - t, t};
    }
    const EeFloat angle = ee_acos(cosine);
    const EeFloat sine = ee_sin(angle);
    // The game divides inside the first sine and not after it. Its animations rest on that.
    return {ee_sin((one - t) * angle / sine), ee_sin(t * angle) / sine};
}

/** Blends one quaternion to another on the arc between them. */
void blend(EeFloat *out, const EeFloat *from, const Quaternion &to, EeFloat t) {
    const EeFloat cosine = from[0] * to[0] + from[1] * to[1] + from[2] * to[2] + from[kW] * to[kW];
    const Shares share = arc_shares(cosine, t);
    Quaternion q;
    for (size_t i = 0; i < q.size(); ++i) {
        q[i] = share.first * from[i] + share.second * to[i];
    }
    put(out, q);
}

/** Tells whether a quaternion lies closer to the opposite of another than to the other. */
bool closer_to_opposite(const EeFloat *from, const Quaternion &to) {
    Quaternion apart, together;
    for (size_t i = 0; i < to.size(); ++i) {
        apart[i] = from[i] - to[i];
        together[i] = from[i] + to[i];
    }
    return square(apart.data()) > square(together.data());
}

/** Reads a quaternion from guest memory. */
Quaternion taken(const EeFloat *q) {
    Quaternion value;
    std::memcpy(value.data(), q, sizeof value);
    return value;
}

/** Turns a quaternion to its opposite, which stands for the same turn. */
Quaternion opposite(Quaternion q) {
    for (EeFloat &part : q) {
        part = EeFloat(0.0f) - part;
    }
    return q;
}
} // namespace

EeFloat *QuaternionUnit::quaternion(int i) const {
    return memory<EeFloat>(arg(i), kVec4Count);
}

void QuaternionUnit::axisQuaternion(int axis) {
    const EeFloat half = EeFloat(ctx->f[kFpArg0]) * EeFloat(0.5f);
    Quaternion q;
    q[0] = ee_cos(half);
    q[static_cast<size_t>(axis) + 1] = ee_sin(half);
    put(quaternion(0), q);
}

/** Writes the quaternion of a turn about the x axis. */
void QuaternionUnit::rotx2fquat() {
    axisQuaternion(0);
}

/** Writes the quaternion of a turn about the y axis. */
void QuaternionUnit::roty2fquat() {
    axisQuaternion(1);
}

/** Writes the quaternion of a turn about the z axis. */
void QuaternionUnit::rotz2fquat() {
    axisQuaternion(2);
}

/** Writes the quaternion of three angles, with w first. */
void QuaternionUnit::rot2fquat() {
    const auto *const angles = memory<EeFloat>(arg(0), kVec3Count);
    const EeFloat half = 0.5f;
    const EeFloat x = angles[0] * half, y = angles[1] * half, z = angles[2] * half;
    const EeFloat sx = ee_sin(x), cx = ee_cos(x);
    const EeFloat sy = ee_sin(y), cy = ee_cos(y);
    const EeFloat sz = ee_sin(z), cz = ee_cos(z);
    const EeFloat cxcy = cx * cy, cxsy = cx * sy, sxcy = sx * cy, sxsy = sx * sy;
    put(quaternion(1), {cxcy * cz + sxsy * sz, sxcy * cz - cxsy * sz, cxsy * cz + sxcy * sz,
                        cxcy * sz - sxsy * cz});
}

/** Writes the matrix of a quaternion of any length. */
void QuaternionUnit::quaternionToMatrix() {
    const Quaternion q = taken(quaternion(1));
    const EeFloat s = EeFloat(2.0f) / square(q.data());
    const EeFloat xs = q[0] * s, ys = q[1] * s, zs = q[2] * s;
    const EeFloat wx = q[kW] * xs, wy = q[kW] * ys, wz = q[kW] * zs;
    const EeFloat xx = q[0] * xs, xy = q[0] * ys, xz = q[0] * zs;
    const EeFloat yy = q[1] * ys, yz = q[1] * zs, zz = q[2] * zs;
    const EeFloat zero = 0.0f, one = 1.0f;
    const std::array<Quaternion, kVec4Count> m = {{{one - (yy + zz), xy + wz, xz - wy, zero},
                                                   {xy - wz, one - (xx + zz), yz + wx, zero},
                                                   {xz + wy, yz - wx, one - (xx + yy), zero},
                                                   {zero, zero, zero, one}}};
    EeFloat *out = memory<EeFloat>(arg(0), kVec4Count * kVec4Count);
    for (const Quaternion &row : m) {
        out = std::copy(row.begin(), row.end(), out);
    }
}

/** Blends two quaternions on the shorter arc. */
void QuaternionUnit::quaternionSlerp() {
    const EeFloat t = ctx->f[kFpArg0];
    const EeFloat *const from = quaternion(0);
    const Quaternion to = taken(quaternion(1));
    EeFloat *const out = quaternion(2);
    if (t == EeFloat(0.0f)) {
        put(out, taken(from));
    } else if (t == EeFloat(1.0f)) {
        put(out, to);
    } else {
        blend(out, from, closer_to_opposite(from, to) ? opposite(to) : to, t);
    }
}

/** Blends two quaternions on the longer arc, as the game does. At the end of the blend the game
 *  copied memory that it never wrote. This gives the second quaternion there. */
void QuaternionUnit::quaternionSlerp2() {
    const EeFloat t = ctx->f[kFpArg0];
    const EeFloat *const from = quaternion(0);
    const Quaternion to = taken(quaternion(1));
    EeFloat *const out = quaternion(2);
    if (t == EeFloat(0.0f)) {
        put(out, taken(from));
    } else if (t == EeFloat(1.0f)) {
        put(out, to);
    } else {
        const Quaternion other = opposite(to);
        blend(out, from, closer_to_opposite(from, other) ? other : to, t);
    }
}

/** Blends two quaternions part by part. */
void QuaternionUnit::quaternionLerp() {
    const EeFloat t = ctx->f[kFpArg0];
    const EeFloat s = EeFloat(1.0f) - t;
    const EeFloat *const from = quaternion(0), *const to = quaternion(1);
    EeFloat *const out = quaternion(2);
    for (int i = 0; i < kVec4Count; ++i) {
        out[i] = s * from[i] + t * to[i];
    }
}

/** Multiplies two quaternions. */
void QuaternionUnit::quaternionMul() {
    const Quaternion a = taken(quaternion(1)), b = taken(quaternion(2));
    put(quaternion(0), {a[kW] * b[0] + a[0] * b[kW] + a[1] * b[2] - a[2] * b[1],
                        a[kW] * b[1] + a[1] * b[kW] + a[2] * b[0] - a[0] * b[2],
                        a[kW] * b[2] + a[2] * b[kW] + a[0] * b[1] - a[1] * b[0],
                        a[kW] * b[kW] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]});
}

/** Inverts a quaternion. */
void QuaternionUnit::quaternionInvert() {
    const EeFloat *const in = quaternion(1);
    EeFloat *const out = quaternion(0);
    for (int i = 0; i < kVec3Count; ++i) {
        out[i] = -in[i];
    }
    out[kW] = in[kW];
}

/** Scales a quaternion to the length one. */
void QuaternionUnit::quaternionNormalise() {
    EeFloat *const q = quaternion(0);
    const EeFloat scale = EeFloat(1.0f) / ee_sqrt(square(q));
    for (int i = 0; i < kVec4Count; ++i) {
        q[i] *= scale;
    }
}
