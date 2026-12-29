// SPDX-License-Identifier: GPL-3.0-or-later
/** State interpolation for presentation above the tick rate. The simulation steps on the sys_time
 *  tick grid and keeps the previous and current state of each camera and transform. The host blends
 *  them by the tick alpha when it presents between ticks. Pure arithmetic, no host calls, so tests
 *  drive it directly. */
#pragma once
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>

namespace dfs::sys {
/** How many components a position or a rotation matrix row has. */
inline constexpr int kPositionComponents = 3;
/** How many components a quaternion has. */
inline constexpr int kRotationComponents = 4;
/** How many floats make one side of a row major view or projection matrix. */
inline constexpr int kMatrixSide = 4;
/** How many floats one view or projection matrix holds. */
inline constexpr int kMatrixFloats = 16;
/** The float offset of the translation row in a row major matrix. */
inline constexpr int kTranslationOffset = 12;
/** The index of the w term in a quaternion stored as x, y, z, w. */
inline constexpr int kQuaternionW = 3;
/** The quaternion scale that turns a trace root into the w term. */
inline constexpr float kQuaternionRootScale = 4.0f;

/** A position and a unit quaternion rotation, the state one tick keeps of a camera or entity. */
struct Pose {
    float pos[kPositionComponents]{};
    float rot[kRotationComponents]{0, 0, 0, 1}; // unit quaternion x, y, z, w
};

/** A step longer than this many world units between two ticks is a teleport, not motion. */
inline constexpr float kTeleportDistance = 1000.0f;
/** Pi, for angle arithmetic in radians. */
inline constexpr float kPi = 3.14159265358979f;
/** The squared length under which a blended quaternion counts as zero. */
inline constexpr float kZeroLengthSquared = 1e-12f;

/** Clamps a blend factor to [0, 1] and treats NaN as 1 so a bad factor draws the current state. */
inline float clamp_alpha(float alpha) {
    const float capped = alpha > 1.0f ? 1.0f : alpha;
    const float clamped = alpha < 0.0f ? 0.0f : capped;
    return alpha != alpha ? 1.0f : clamped;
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
    for (int i = 0; i < kPositionComponents; ++i) {
        const float d = current.pos[i] - previous.pos[i];
        sum += d * d;
    }
    return !(sum <= max_distance * max_distance); // also true for NaN
}

/** Blends two unit quaternions by normalized lerp along the shorter arc. A zero length result falls
 *  back to the current rotation. */
inline void blend_rotation(const float *a, const float *b, float t, float *out) {
    float dot = 0.0f;
    for (int i = 0; i < kRotationComponents; ++i) {
        dot += a[i] * b[i];
    }
    const float sign = dot < 0.0f ? -1.0f : 1.0f;
    float q[kRotationComponents], length = 0.0f;
    for (int i = 0; i < kRotationComponents; ++i) {
        q[i] = lerp(a[i], sign * b[i], t);
        length += q[i] * q[i];
    }
    if (!(length > kZeroLengthSquared)) {
        for (int i = 0; i < kRotationComponents; ++i) {
            out[i] = b[i];
        }
        return;
    }
    const float inverse = 1.0f / std::sqrt(length);
    for (int i = 0; i < kRotationComponents; ++i) {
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
    for (int i = 0; i < kPositionComponents; ++i) {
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
    auto r = [m](int row, int col) { return m[row * kMatrixSide + col]; };
    const float trace = r(0, 0) + r(1, 1) + r(2, 2);
    if (trace > 0.0f) {
        const float s = std::sqrt(trace + 1.0f) * 2.0f;
        return {(r(2, 1) - r(1, 2)) / s, (r(0, 2) - r(2, 0)) / s, (r(1, 0) - r(0, 1)) / s,
                s / kQuaternionRootScale};
    }
    if (r(0, 0) > r(1, 1) && r(0, 0) > r(2, 2)) {
        const float s = std::sqrt(1.0f + r(0, 0) - r(1, 1) - r(2, 2)) * 2.0f;
        return {s / kQuaternionRootScale, (r(0, 1) + r(1, 0)) / s, (r(0, 2) + r(2, 0)) / s,
                (r(2, 1) - r(1, 2)) / s};
    }
    if (r(1, 1) > r(2, 2)) {
        const float s = std::sqrt(1.0f + r(1, 1) - r(0, 0) - r(2, 2)) * 2.0f;
        return {(r(0, 1) + r(1, 0)) / s, s / kQuaternionRootScale, (r(1, 2) + r(2, 1)) / s,
                (r(0, 2) - r(2, 0)) / s};
    }
    const float s = std::sqrt(1.0f + r(2, 2) - r(0, 0) - r(1, 1)) * 2.0f;
    return {(r(0, 2) + r(2, 0)) / s, (r(1, 2) + r(2, 1)) / s, s / kQuaternionRootScale,
            (r(1, 0) - r(0, 1)) / s};
}

/** Reads a view matrix as the guest look at writes it: row major 4 by 4, the upper 3 by 3 the
 * camera axes in columns and row 3 the translation, -dot(eye, axis). The pose is the eye and the
 * rotation of the axes. */
inline Pose pose_from_view(const float *m) {
    auto r = [m](int row, int col) { return m[row * kMatrixSide + col]; };
    Pose p;
    for (int j = 0; j < kPositionComponents; ++j) {
        p.pos[j] = -(m[kTranslationOffset] * r(j, 0) + m[kTranslationOffset + 1] * r(j, 1) +
                     m[kTranslationOffset + 2] * r(j, 2));
    }
    const Quaternion q = quaternion_from_axes(m);
    p.rot[0] = q.x, p.rot[1] = q.y, p.rot[2] = q.z, p.rot[kQuaternionW] = q.w;
    return p;
}

/** Writes the view matrix of a pose, the inverse of pose_from_view, into 16 floats. */
inline void view_from_pose(const Pose &p, float *out) {
    const float x = p.rot[0], y = p.rot[1], z = p.rot[2], w = p.rot[kQuaternionW];
    const float r[kPositionComponents][kPositionComponents] = {
        {1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)},
        {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)},
        {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)}};
    for (int row = 0; row < kPositionComponents; ++row) {
        for (int col = 0; col < kPositionComponents; ++col) {
            out[row * kMatrixSide + col] = r[row][col];
        }
        out[row * kMatrixSide + kPositionComponents] = 0.0f;
    }
    for (int col = 0; col < kPositionComponents; ++col) {
        out[kTranslationOffset + col] =
            -(p.pos[0] * r[0][col] + p.pos[1] * r[1][col] + p.pos[2] * r[2][col]);
    }
    out[kMatrixFloats - 1] = 1.0f;
}

/** How many cells a rotation inside camera space has. */
inline constexpr int kLateCells = 9;
/** Turns a view matrix inside the space of its camera, as a true rotation. The rotation is column
 *  major with x right, y up and z back, which are the axes of the guest camera as well. */
inline void turn_view(const float (&rotation)[kLateCells], float *view) {
    for (int row = 0; row < kMatrixSide; ++row) {
        float *at = view + static_cast<std::ptrdiff_t>(row) * kMatrixSide;
        const float from[kPositionComponents] = {at[0], at[1], at[2]};
        for (int axis = 0; axis < kPositionComponents; ++axis) {
            at[axis] = rotation[axis] * from[0] + rotation[kPositionComponents + axis] * from[1] +
                       rotation[2 * kPositionComponents + axis] * from[2];
        }
    }
}

/** Moves a view projection built on one view over to another: out = to_view * inverse(from_view) *
 *  view_projection, all row major for row vectors. Both views MUST be rigid, a rotation and a
 *  translation, as view_from_pose writes them. A draw recorded with the view of its tick is drawn
 *  with a later view by this. out MUST NOT overlap an input. */
inline void carry_view_projection(const float *view_projection, const float *from_view,
                                  const float *to_view, float *out) {
    float step[kMatrixFloats] = {}; // to_view * inverse(from_view)
    for (int row = 0; row < kMatrixSide; ++row) {
        const float *to = to_view + static_cast<std::ptrdiff_t>(row) * kMatrixSide;
        const float origin = row == kPositionComponents ? 1.0f : 0.0f;
        for (int col = 0; col < kPositionComponents; ++col) {
            float sum = 0.0f;
            for (int k = 0; k < kPositionComponents; ++k) {
                // The inverse of a rigid view turns by the transpose and first takes away the move.
                sum += (to[k] - origin * from_view[kTranslationOffset + k]) *
                       from_view[col * kMatrixSide + k];
            }
            step[row * kMatrixSide + col] = sum;
        }
        step[row * kMatrixSide + kPositionComponents] = origin;
    }
    for (int row = 0; row < kMatrixSide; ++row) {
        for (int col = 0; col < kMatrixSide; ++col) {
            float sum = 0.0f;
            for (int k = 0; k < kMatrixSide; ++k) {
                sum += step[row * kMatrixSide + k] * view_projection[k * kMatrixSide + col];
            }
            out[row * kMatrixSide + col] = sum;
        }
    }
}

/** The views the live camera keeps. The picture on screen is a few ticks older than the newest one,
 *  and the view after its own is needed as well. */
inline constexpr size_t kViewHistory = 8;

/** The view matrix of one tick of the live camera, by the number of the tick. The first tick is
 * one.
 */
struct TickView {
    uint64_t tick = 0;
    float view[kMatrixFloats]{};
};

/** What the live camera knows after the view of a tick. */
enum class NextView : uint8_t {
    Unknown, /**< The tick is not kept, or never was. */
    Pending, /**< The tick is the newest one. */
    Known    /**< The tick after it is kept too. */
};

/** The live camera. The guest thread captures each look at as it runs and commits the last one at
 *  the end of every guest tick. It keeps the views of the last ticks by number, so a picture that
 *  was drawn at one of them moves on to the view of the next. A commit with no new capture since
 * the last one changes nothing, so a second multiply in a tick never advances it. */
class LiveCamera {
  public:
    /** Keeps the view the guest just wrote as the pending look at. */
    void capture(const float *view) {
        const Pose pose = pose_from_view(view);
        std::lock_guard<std::mutex> lock(mutex_);
        pending_ = pose;
        has_pending_ = true;
    }
    /** Commits the captured view as the next tick. cut marks a room change or new camera that must
     *  not blend. No view blends into the first commit or over a step past kTeleportDistance. */
    void tick(bool cut = false) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!has_pending_) {
            return;
        }
        has_pending_ = false;
        const bool first = newest_ < oldest_;
        const bool snaps = first || teleported(at(newest_).pose, pending_, cut);
        ++newest_;
        commits_[static_cast<size_t>(newest_ % kViewHistory)] = {pending_, snaps};
    }
    /** The view of the newest tick, nothing before the first commit. */
    std::optional<TickView> newest() const {
        std::lock_guard<std::mutex> lock(mutex_);
        if (newest_ < oldest_) {
            return std::nullopt;
        }
        TickView out{newest_, {}};
        view_from_pose(at(newest_).pose, out.view);
        return out;
    }
    /** Writes the view at alpha on the way from a tick to the one after it. The view of the tick
     *  stays when the next one is a cut or is not there yet. Writes nothing for an unknown tick. */
    NextView view_from(uint64_t tick, float alpha, float *out) const {
        std::lock_guard<std::mutex> lock(mutex_);
        const bool kept = tick >= oldest_ && tick <= newest_ && newest_ - tick < kViewHistory;
        if (!kept) {
            return NextView::Unknown;
        }
        const Pose &from = at(tick).pose;
        if (tick == newest_) {
            view_from_pose(from, out);
            return NextView::Pending;
        }
        const Commit &next = at(tick + 1);
        view_from_pose(next.snaps ? from : interpolate(from, next.pose, alpha), out);
        return NextView::Known;
    }
    /** Forgets every commit so the camera reads as not started. The numbers go on, so a tick from
     *  before is never taken for a new one. */
    void reset() {
        std::lock_guard<std::mutex> lock(mutex_);
        oldest_ = newest_ + 1;
        has_pending_ = false;
    }

  private:
    /** The pose of one tick, and whether the one before it must not blend into it. */
    struct Commit {
        Pose pose;
        bool snaps = false;
    };
    /** The slot of a tick. The caller holds the lock. */
    const Commit &at(uint64_t tick) const {
        return commits_[static_cast<size_t>(tick % kViewHistory)];
    }

    mutable std::mutex mutex_;
    std::array<Commit, kViewHistory> commits_{};
    Pose pending_;
    uint64_t oldest_ = 1, newest_ = 0; // none is kept while the newest is below the oldest
    bool has_pending_ = false;
};

/** The one live camera of the process. */
inline LiveCamera &live_camera() {
    static LiveCamera camera;
    return camera;
}
} // namespace dfs::sys
