// SPDX-License-Identifier: GPL-3.0-or-later
// State interpolation for presentation above the tick rate. The simulation steps on the sys_time tick grid and keeps
// the previous and current state of each camera and transform. The host blends them by the tick alpha when it
// presents between ticks. Pure arithmetic, no host calls, so tests drive it directly.
#pragma once
#include <cmath>

namespace dfs::sys {
struct Pose {
    float pos[3]{};
    float rot[4]{0, 0, 0, 1};  // unit quaternion x, y, z, w
};

// A step longer than this many world units between two ticks is a teleport, not motion.
inline constexpr float kTeleportDistance = 1000.0f;

inline float clamp_alpha(float alpha) { return alpha != alpha ? 1.0f : alpha < 0.0f ? 0.0f : alpha > 1.0f ? 1.0f : alpha; }
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }

// Blends angles in radians along the shorter arc, so 350 and 10 degrees meet at 0 and not at 180.
inline float lerp_angle(float a, float b, float t) {
    constexpr float kPi = 3.14159265358979f;
    float delta = std::fmod(b - a, 2.0f * kPi);
    if (delta > kPi) delta -= 2.0f * kPi;
    else if (delta < -kPi) delta += 2.0f * kPi;
    return a + delta * t;
}

// True when the move from previous to current must not be blended: a cut flag from the game (room change, camera
// mode switch, respawn) or a step past max_distance.
inline bool teleported(const Pose &previous, const Pose &current, bool cut, float max_distance = kTeleportDistance) {
    if (cut) return true;
    float sum = 0.0f;
    for (int i = 0; i < 3; ++i) {
        const float d = current.pos[i] - previous.pos[i];
        sum += d * d;
    }
    return !(sum <= max_distance * max_distance);  // also true for NaN
}

// Normalized lerp along the shorter arc. A zero length result falls back to the current rotation.
inline void blend_rotation(const float *a, const float *b, float t, float *out) {
    float dot = 0.0f;
    for (int i = 0; i < 4; ++i) dot += a[i] * b[i];
    const float sign = dot < 0.0f ? -1.0f : 1.0f;
    float q[4], length = 0.0f;
    for (int i = 0; i < 4; ++i) {
        q[i] = lerp(a[i], sign * b[i], t);
        length += q[i] * q[i];
    }
    if (!(length > 1e-12f)) {
        for (int i = 0; i < 4; ++i) out[i] = b[i];
        return;
    }
    const float inverse = 1.0f / std::sqrt(length);
    for (int i = 0; i < 4; ++i) out[i] = q[i] * inverse;
}

// The pose to draw at alpha between the previous and current tick. At alpha 0 it is the previous pose, at 1 the
// current one, and a teleport always draws the current pose so nothing streaks across the map.
inline Pose interpolate(const Pose &previous, const Pose &current, float alpha, bool cut = false) {
    if (teleported(previous, current, cut)) return current;
    const float t = clamp_alpha(alpha);
    Pose out;
    for (int i = 0; i < 3; ++i) out.pos[i] = lerp(previous.pos[i], current.pos[i], t);
    blend_rotation(previous.rot, current.rot, t, out.rot);
    return out;
}

// The same for a field of view or any scalar, with the same guard.
inline float interpolate_scalar(float previous, float current, float alpha, bool cut = false) {
    return cut ? current : lerp(previous, current, clamp_alpha(alpha));
}
}
