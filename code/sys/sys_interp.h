// SPDX-License-Identifier: GPL-3.0-or-later
/** State interpolation for presentation above the tick rate. The simulation steps on the sys_time
 *  tick grid and keeps the previous and current state of each camera and transform. The host blends
 *  them by the tick alpha when it presents between ticks. Pure arithmetic, no host calls, so tests
 *  drive it directly. */
#pragma once
#include <cmath>
#include <mutex>

namespace dfs::sys {
/** A position and a unit quaternion rotation, the state one tick keeps of a camera or entity. */
struct Pose {
    float pos[3]{};
    float rot[4]{0, 0, 0, 1}; // unit quaternion x, y, z, w
};

/** A step longer than this many world units between two ticks is a teleport, not motion. */
inline constexpr float kTeleportDistance = 1000.0f;
/** Pi, for angle arithmetic in radians. */
inline constexpr float kPi = 3.14159265358979f;
/** The squared length under which a blended quaternion counts as zero. */
inline constexpr float kZeroLengthSquared = 1e-12f;

/** Clamps a blend factor to [0, 1] and treats NaN as 1 so a bad factor draws the current state. */
inline float clamp_alpha(float alpha) {
    return alpha != alpha ? 1.0f : alpha < 0.0f ? 0.0f : alpha > 1.0f ? 1.0f : alpha;
}
/** Blends linearly from a at t = 0 to b at t = 1. */
inline float lerp(float a, float b, float t) {
    return a + (b - a) * t;
}

/** Blends angles in radians along the shorter arc, so 350 and 10 degrees meet at 0 and not at 180.
 */
inline float lerp_angle(float a, float b, float t) {
    float delta = std::fmod(b - a, 2.0f * kPi);
    if (delta > kPi) {
        delta -= 2.0f * kPi;
    } else if (delta < -kPi) {
        delta += 2.0f * kPi;
    }
    return a + delta * t;
}

/** Tells when the move from previous to current must not be blended: a cut flag from the game (room
 *  change, camera mode switch, respawn) or a step past max_distance. */
inline bool teleported(const Pose &previous, const Pose &current, bool cut,
                       float max_distance = kTeleportDistance) {
    if (cut) {
        return true;
    }
    float sum = 0.0f;
    for (int i = 0; i < 3; ++i) {
        const float d = current.pos[i] - previous.pos[i];
        sum += d * d;
    }
    return !(sum <= max_distance * max_distance); // also true for NaN
}

/** Blends two unit quaternions by normalized lerp along the shorter arc. A zero length result falls
 *  back to the current rotation. */
inline void blend_rotation(const float *a, const float *b, float t, float *out) {
    float dot = 0.0f;
    for (int i = 0; i < 4; ++i) {
        dot += a[i] * b[i];
    }
    const float sign = dot < 0.0f ? -1.0f : 1.0f;
    float q[4], length = 0.0f;
    for (int i = 0; i < 4; ++i) {
        q[i] = lerp(a[i], sign * b[i], t);
        length += q[i] * q[i];
    }
    if (!(length > kZeroLengthSquared)) {
        for (int i = 0; i < 4; ++i) {
            out[i] = b[i];
        }
        return;
    }
    const float inverse = 1.0f / std::sqrt(length);
    for (int i = 0; i < 4; ++i) {
        out[i] = q[i] * inverse;
    }
}

/** Picks the pose to draw at alpha between the previous and current tick. At alpha 0 it is the
 *  previous pose, at 1 the current one, and a teleport always draws the current pose so nothing
 *  streaks across the map. */
inline Pose interpolate(const Pose &previous, const Pose &current, float alpha, bool cut = false) {
    if (teleported(previous, current, cut)) {
        return current;
    }
    const float t = clamp_alpha(alpha);
    Pose out;
    for (int i = 0; i < 3; ++i) {
        out.pos[i] = lerp(previous.pos[i], current.pos[i], t);
    }
    blend_rotation(previous.rot, current.rot, t, out.rot);
    return out;
}

/** Blends a field of view or any scalar the way interpolate blends a pose, with the same guard. */
inline float interpolate_scalar(float previous, float current, float alpha, bool cut = false) {
    return cut ? current : lerp(previous, current, clamp_alpha(alpha));
}

/** Holds the four rotation terms of a quaternion while it is read from a matrix. */
struct Quaternion {
    float x, y, z, w;
};

/** Reads the rotation of a view matrix as a quaternion. The matrix is row major 4 by 4 and r reads
 *  the upper 3 by 3 by row and column. */
inline Quaternion quaternion_from_axes(const float *m) {
    auto r = [m](int row, int col) { return m[row * 4 + col]; };
    const float trace = r(0, 0) + r(1, 1) + r(2, 2);
    if (trace > 0.0f) {
        const float s = std::sqrt(trace + 1.0f) * 2.0f;
        return {(r(2, 1) - r(1, 2)) / s, (r(0, 2) - r(2, 0)) / s, (r(1, 0) - r(0, 1)) / s,
                s / 4.0f};
    }
    if (r(0, 0) > r(1, 1) && r(0, 0) > r(2, 2)) {
        const float s = std::sqrt(1.0f + r(0, 0) - r(1, 1) - r(2, 2)) * 2.0f;
        return {s / 4.0f, (r(0, 1) + r(1, 0)) / s, (r(0, 2) + r(2, 0)) / s,
                (r(2, 1) - r(1, 2)) / s};
    }
    if (r(1, 1) > r(2, 2)) {
        const float s = std::sqrt(1.0f + r(1, 1) - r(0, 0) - r(2, 2)) * 2.0f;
        return {(r(0, 1) + r(1, 0)) / s, s / 4.0f, (r(1, 2) + r(2, 1)) / s,
                (r(0, 2) - r(2, 0)) / s};
    }
    const float s = std::sqrt(1.0f + r(2, 2) - r(0, 0) - r(1, 1)) * 2.0f;
    return {(r(0, 2) + r(2, 0)) / s, (r(1, 2) + r(2, 1)) / s, s / 4.0f, (r(1, 0) - r(0, 1)) / s};
}

/** Reads a view matrix as the guest look at writes it: row major 4 by 4, the upper 3 by 3 the
 * camera axes in columns and row 3 the translation, -dot(eye, axis). The pose is the eye and the
 * rotation of the axes. */
inline Pose pose_from_view(const float *m) {
    auto r = [m](int row, int col) { return m[row * 4 + col]; };
    Pose p;
    for (int j = 0; j < 3; ++j) {
        p.pos[j] = -(m[12] * r(j, 0) + m[13] * r(j, 1) + m[14] * r(j, 2));
    }
    const Quaternion q = quaternion_from_axes(m);
    p.rot[0] = q.x, p.rot[1] = q.y, p.rot[2] = q.z, p.rot[3] = q.w;
    return p;
}

/** Writes the view matrix of a pose, the inverse of pose_from_view, into 16 floats. */
inline void view_from_pose(const Pose &p, float *out) {
    const float x = p.rot[0], y = p.rot[1], z = p.rot[2], w = p.rot[3];
    const float r[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)},
                           {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)},
                           {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)}};
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            out[row * 4 + col] = r[row][col];
        }
        out[row * 4 + 3] = 0.0f;
    }
    for (int col = 0; col < 3; ++col) {
        out[12 + col] = -(p.pos[0] * r[0][col] + p.pos[1] * r[1][col] + p.pos[2] * r[2][col]);
    }
    out[15] = 1.0f;
}

/** The live camera. The guest thread captures each look at as it runs and commits the last one at
 *  the end of every guest tick, so the track always holds the previous and current tick.
 *  Presentation reads the blend at the tick alpha. A commit with no new capture since the last one
 *  changes nothing, so a second multiply in a tick never advances it. */
class LiveCamera {
  public:
    /** Keeps the view the guest just wrote as the pending look at. */
    void capture(const float *view) {
        const Pose pose = pose_from_view(view);
        std::lock_guard<std::mutex> lock(mutex_);
        pending_ = pose;
        has_pending_ = true;
    }
    /** Commits the captured view as the current tick. cut marks a room change or new camera that
     *  must not blend. The first commit and a step past kTeleportDistance snap to the new pose. */
    void tick(bool cut = false) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!has_pending_) {
            return;
        }
        has_pending_ = false;
        previous_ = valid_ ? current_ : pending_;
        current_ = pending_;
        cut_ = !valid_ || teleported(previous_, current_, cut);
        valid_ = true;
    }
    /** Blends the camera pose at alpha, and false before the first commit. */
    bool pose_at(float alpha, Pose &out) const {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!valid_) {
            return false;
        }
        out = interpolate(previous_, current_, alpha, cut_);
        return true;
    }
    /** Blends the camera at alpha into a view matrix of 16 floats, false before the first commit.
     */
    bool view_at(float alpha, float *out) const {
        Pose pose;
        if (!pose_at(alpha, pose)) {
            return false;
        }
        view_from_pose(pose, out);
        return true;
    }
    /** Forgets every commit so the camera reads as not started. */
    void reset() {
        std::lock_guard<std::mutex> lock(mutex_);
        valid_ = has_pending_ = cut_ = false;
    }

  private:
    mutable std::mutex mutex_;
    Pose previous_, current_, pending_;
    bool valid_ = false, has_pending_ = false, cut_ = false;
};

/** The one live camera of the process. */
inline LiveCamera &live_camera() {
    static LiveCamera camera;
    return camera;
}
} // namespace dfs::sys
