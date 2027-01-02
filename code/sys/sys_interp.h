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
#include <stdexcept>
extern "C" {
#include <motech/interp.h>
}

namespace dfs::sys {
/** How many components a position or a rotation matrix row has. */
inline constexpr int kPositionComponents = 3;
/** How many floats make one side of a row major view or projection matrix. */
inline constexpr int kMatrixSide = 4;
/** How many floats one view or projection matrix holds. */
inline constexpr int kMatrixFloats = 16;
/** The float offset of the translation row in a row major matrix. */
inline constexpr int kTranslationOffset = 12;
/** The quaternion scale that turns a trace root into the w term. */
inline constexpr float kQuaternionRootScale = 4.0f;

/** A step longer than this many world units between two ticks is a teleport, not motion. */
inline constexpr float kTeleportDistance = 1000.0f;
/** Tells when the move from previous to current must not be blended: a cut flag from the game (room
 *  change, camera mode switch, respawn) or a step past max_distance. */
inline bool teleported(const MoTechPose &previous, const MoTechPose &current, bool cut,
                       float max_distance = kTeleportDistance) {
    if (cut) {
        return true;
    }
    const MoTechVec3 step = motech_vec3_sub(current.position, previous.position);
    const float sum = motech_vec3_dot(step, step);
    return !(sum <= max_distance * max_distance); // also true for NaN
}

/** Reads the rotation of a view matrix as a quaternion. The matrix is row major 4 by 4 and r reads
 *  the upper 3 by 3 by row and column. */
inline MoTechQuat quaternion_from_axes(const float *m) {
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
 * rotation of the axes, brought to unit length because the guest axes are only close to it. */
inline MoTechPose pose_from_view(const float *m) {
    auto r = [m](int row, int col) { return m[row * kMatrixSide + col]; };
    float eye[kPositionComponents];
    for (int j = 0; j < kPositionComponents; ++j) {
        eye[j] = -(m[kTranslationOffset] * r(j, 0) + m[kTranslationOffset + 1] * r(j, 1) +
                   m[kTranslationOffset + 2] * r(j, 2));
    }
    return {{eye[0], eye[1], eye[2]}, motech_quat_normalize(quaternion_from_axes(m))};
}

/** Writes the view matrix of a pose, the inverse of pose_from_view, into 16 floats. */
inline void view_from_pose(const MoTechPose &p, float *out) {
    const float x = p.rotation.x, y = p.rotation.y, z = p.rotation.z, w = p.rotation.w;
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
            -(p.position.x * r[0][col] + p.position.y * r[1][col] + p.position.z * r[2][col]);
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

/** Where the picture being presented lies, each in [0, 1]: on the way from the view of its tick to
 *  the next one, and in the time of the field that runs. */
struct PicturePlace {
    double alpha = 1.0;
    double share = 1.0;
};

/** What the look of the player turned a view by, in radians. A positive yaw turns left and a
 *  positive pitch looks up. */
struct ViewTurn {
    double yaw = 0.0;
    double pitch = 0.0;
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
        const MoTechPose pose = pose_from_view(view);
        std::lock_guard<std::mutex> lock(mutex_);
        pending_ = pose;
        has_pending_ = true;
    }
    /** Notes that the look of the player turned the guest, which the next commit shows. */
    void turn(ViewTurn by) {
        std::lock_guard<std::mutex> lock(mutex_);
        turning_ = {turning_.yaw + by.yaw, turning_.pitch + by.pitch};
    }
    /** Commits the captured view as the next tick. cut marks a room change or new camera that must
     *  not blend. No view blends into the first commit or over a step past kTeleportDistance. led
     *  says that the view follows the look of the player. */
    void tick(bool cut = false, bool led = false) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!has_pending_) {
            return;
        }
        has_pending_ = false;
        const bool first = newest_ < oldest_;
        const bool snaps = first || teleported(at(newest_).pose, pending_, cut);
        ++newest_;
        commits_[static_cast<size_t>(newest_ % kViewHistory)] = {pending_, snaps, led, turning_};
        turning_ = {};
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
     *  stays when the next one is a cut or is not there yet. Writes nothing for an unknown tick.
     *  Throws when MoTech refuses the alpha or a rotation of a blend. */
    NextView view_from(uint64_t tick, double alpha, float *out) const {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!kept(tick)) {
            return NextView::Unknown;
        }
        const MoTechPose &from = at(tick).pose;
        if (tick == newest_) {
            view_from_pose(from, out);
            return NextView::Pending;
        }
        const Commit &next = at(tick + 1);
        MoTechPose between = from;
        // At zero the view is the one of the tick to the bit, so a still picture is not drawn
        // again.
        const bool blends = !next.snaps && alpha != 0.0;
        if (blends && motech_interp_pose(&from, &next.pose, alpha, &between) != MOTECH_OK) {
            throw std::runtime_error("MoTech refused the camera blend");
        }
        view_from_pose(between, out);
        return NextView::Known;
    }
    /** What the look of the player has turned the guest by that view_from does not show at the same
     *  alpha. Nothing for an unknown tick, and when the view did not follow the look from that tick
     *  on without a cut. */
    std::optional<ViewTurn> turn_after(uint64_t tick, double alpha) const {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!kept(tick)) {
            return std::nullopt;
        }
        ViewTurn left = turning_;
        for (uint64_t later = tick; later <= newest_; ++later) {
            const Commit &commit = at(later);
            if (commit.snaps || !commit.led) {
                return std::nullopt;
            }
            const double missing = later == tick + 1 ? 1.0 - alpha : 1.0;
            const double share = later == tick ? 0.0 : missing;
            left = {left.yaw + share * commit.turn.yaw, left.pitch + share * commit.turn.pitch};
        }
        return left;
    }
    /** Forgets every commit so the camera reads as not started. The numbers go on, so a tick from
     *  before is never taken for a new one. */
    void reset() {
        std::lock_guard<std::mutex> lock(mutex_);
        oldest_ = newest_ + 1;
        has_pending_ = false;
        turning_ = {};
    }

  private:
    /** The pose of one tick, whether the one before it must not blend into it, whether it follows
     *  the look of the player and what that look turned it by since the one before. */
    struct Commit {
        MoTechPose pose{};
        bool snaps = false;
        bool led = false;
        ViewTurn turn{};
    };
    /** Whether the view of a tick is still here. The caller holds the lock. */
    bool kept(uint64_t tick) const {
        return tick >= oldest_ && tick <= newest_ && newest_ - tick < kViewHistory;
    }
    /** The slot of a tick. The caller holds the lock. */
    const Commit &at(uint64_t tick) const {
        return commits_[static_cast<size_t>(tick % kViewHistory)];
    }

    mutable std::mutex mutex_;
    std::array<Commit, kViewHistory> commits_{};
    MoTechPose pending_{};
    ViewTurn turning_{};               // since the newest commit
    uint64_t oldest_ = 1, newest_ = 0; // none is kept while the newest is below the oldest
    bool has_pending_ = false;
};

/** The one live camera of the process. */
inline LiveCamera &live_camera() {
    static LiveCamera camera;
    return camera;
}
} // namespace dfs::sys
