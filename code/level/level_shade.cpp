// SPDX-License-Identifier: GPL-3.0-or-later
#include "level_shade.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>

namespace df::level {
namespace {

constexpr uint32_t kCorners = 3, kAxes = 3;
/** A node of this many triangles or fewer is not split. */
constexpr uint32_t kLeafTriangles = 4;
/** Each split halves a node, so this many levels hold more triangles than a level file may. */
constexpr size_t kMaxDepth = 64;
/** A point starts this far off its surface, past the grid of the level positions. */
constexpr float kLift = 0.03f;
/** A ray that runs along a triangle does not meet it. */
constexpr float kParallel = 1e-9f;
/** The rays toward a sun that has a size. */
constexpr uint32_t kSunRays = 8;
constexpr float kGoldenAngle = 2.39996322972865332f;
/** A direction with a longer part than this along an axis needs another axis beside it. */
constexpr float kSteep = 0.9f;
/** How far a corner moves toward the middle of its triangle, as a share and at most. */
constexpr float kInsideShare = 0.1f, kInsideMost = 0.25f;

using Point = std::array<float, kAxes>;

/** A position as an array, so that a loop may walk its axes. */
Point point_of(const MoTechVec3 &v) {
    return {v.x, v.y, v.z};
}

/** The vector from b to a. */
Point minus(const Point &a, const Point &b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

/** The cross product, at right angles to both. */
Point cross(const Point &a, const Point &b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

/** The dot product. */
float dot(const Point &a, const Point &b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

/** True when a triangle lies ahead of a point, by the test of Moller and Trumbore. */
bool meets(const std::array<Point, kCorners> &triangle, const Point &from, const Point &toward) {
    const Point u = minus(triangle[1], triangle[0]), v = minus(triangle[2], triangle[0]);
    const Point across = cross(toward, v);
    const float area = dot(u, across);
    if (std::fabs(area) < kParallel) {
        return false;
    }
    const Point offset = minus(from, triangle[0]);
    const float a = dot(offset, across) / area;
    const Point turned = cross(offset, u);
    const float b = dot(toward, turned) / area;
    const bool is_past_sides = a >= 0.0f && b >= 0.0f;
    const bool is_inside = is_past_sides && a + b <= 1.0f;
    return is_inside && dot(v, turned) / area > 0.0f;
}

/** The unit vector along another one. */
Point unit(const Point &v) {
    const float length = std::sqrt(dot(v, v));
    return {v[0] / length, v[1] / length, v[2] / length};
}

/** The part of a ray that lies from near to far along its way. */
struct Stretch {
    float near = 0.0f;
    float far = std::numeric_limits<float>::max();
};

/** Narrows a stretch to what lies between the planes low and high across one axis, along which the
 *  ray starts at start and moves by way. False for a ray that runs beside the planes and outside
 *  them. */
bool narrow(float low, float high, float start, float way, Stretch &inside) {
    if (way == 0.0f) {
        return start >= low && start <= high;
    }
    const float one = (low - start) / way;
    const float other = (high - start) / way;
    inside.near = std::max(inside.near, std::min(one, other));
    inside.far = std::min(inside.far, std::max(one, other));
    return true;
}

} // namespace

/** The smallest box around some triangles. */
Shade::Box Shade::box_of(std::span<const Triangle> triangles) {
    constexpr float kFar = std::numeric_limits<float>::max();
    Box box{{kFar, kFar, kFar}, {-kFar, -kFar, -kFar}};
    for (const Triangle &triangle : triangles) {
        for (const Point &corner : triangle) {
            for (uint32_t a = 0; a < kAxes; ++a) {
                box.low[a] = std::min(box.low[a], corner[a]);
                box.high[a] = std::max(box.high[a], corner[a]);
            }
        }
    }
    return box;
}

/** Halves a node along the longest side of its box, by the middle of its triangles. */
void Shade::split(uint32_t node) {
    const Node parent = nodes_[node];
    if (parent.count <= kLeafTriangles) {
        return;
    }
    uint32_t axis = 0;
    for (uint32_t a = 1; a < kAxes; ++a) {
        if (parent.box.high[a] - parent.box.low[a] > parent.box.high[axis] - parent.box.low[axis]) {
            axis = a;
        }
    }
    const auto place = [axis](const Triangle &t) { return t[0][axis] + t[1][axis] + t[2][axis]; };
    const std::span<Triangle> held{triangles_.data() + parent.first, parent.count};
    const uint32_t half = parent.count / 2;
    std::nth_element(
        held.begin(), held.begin() + static_cast<std::ptrdiff_t>(half), held.end(),
        [&place](const Triangle &a, const Triangle &b) { return place(a) < place(b); });
    const auto child = static_cast<uint32_t>(nodes_.size());
    nodes_.push_back({box_of(held.first(half)), parent.first, half});
    nodes_.push_back({box_of(held.subspan(half)), parent.first + half, parent.count - half});
    nodes_[node].first = child;
    nodes_[node].count = 0;
}

Shade::Shade(std::span<const MoTechLightSurface> surfaces) {
    for (const MoTechLightSurface &surface : surfaces) {
        if ((surface.flags & MOTECH_SURFACE_CAST_SHADOW) == 0) {
            continue;
        }
        for (uint32_t i = 0; i + kCorners <= surface.index_count; i += kCorners) {
            Triangle triangle;
            for (uint32_t c = 0; c < kCorners; ++c) {
                triangle[c] = point_of(surface.vertices[surface.indices[i + c]].position);
            }
            triangles_.push_back(triangle);
        }
    }
    nodes_.push_back({box_of(triangles_), 0, static_cast<uint32_t>(triangles_.size())});
    for (uint32_t node = 0; node < nodes_.size(); ++node) {
        split(node);
    }
}

bool Shade::blocks(const MoTechVec3 &from, const MoTechVec3 &toward) const {
    const Point start = point_of(from), way = point_of(toward);
    const auto enters = [&start, &way](const Box &box) {
        Stretch inside;
        for (uint32_t a = 0; a < kAxes; ++a) {
            if (!narrow(box.low[a], box.high[a], start[a], way[a], inside)) {
                return false;
            }
        }
        return inside.near <= inside.far;
    };
    std::array<uint32_t, kMaxDepth> waiting{};
    size_t count = 1;
    while (count > 0) {
        const Node &node = nodes_[waiting[--count]];
        if (!enters(node.box)) {
            continue;
        }
        if (node.count == 0 && node.first != 0) {
            waiting[count++] = node.first;
            waiting[count++] = node.first + 1;
            continue;
        }
        const std::span<const Triangle> held{triangles_.data() + node.first, node.count};
        if (std::any_of(held.begin(), held.end(),
                        [&](const Triangle &t) { return meets(t, start, way); })) {
            return true;
        }
    }
    return false;
}

float Shade::sun_share(const MoTechLight &sun, const MoTechVec3 &point,
                       const MoTechVec3 &normal) const {
    const Point toward = unit({-sun.direction.x, -sun.direction.y, -sun.direction.z});
    const MoTechVec3 from{point.x + normal.x * kLift, point.y + normal.y * kLift,
                          point.z + normal.z * kLift};
    if (sun.source_radius <= 0.0f) {
        return blocks(from, {toward[0], toward[1], toward[2]}) ? 0.0f : 1.0f;
    }
    // Two directions at right angles to the ray span the disc of the sun.
    const Point helper = std::fabs(toward[1]) < kSteep ? Point{0, 1, 0} : Point{1, 0, 0};
    const Point right = unit(cross(helper, toward)), up = cross(toward, right);
    uint32_t seen = 0;
    for (uint32_t i = 0; i < kSunRays; ++i) {
        const float share = (static_cast<float>(i) + 0.5f) / static_cast<float>(kSunRays);
        const float radius = std::sqrt(share) * sun.source_radius;
        const float angle = static_cast<float>(i) * kGoldenAngle;
        const float x = radius * std::cos(angle), y = radius * std::sin(angle);
        const Point way =
            unit({toward[0] + right[0] * x + up[0] * y, toward[1] + right[1] * x + up[1] * y,
                  toward[2] + right[2] * x + up[2] * y});
        seen += blocks(from, {way[0], way[1], way[2]}) ? 0u : 1u;
    }
    return static_cast<float>(seen) / static_cast<float>(kSunRays);
}

MoTechVec3 inside_corner(const MoTechVec3 &corner, const MoTechVec3 &middle) {
    const Point way = minus(point_of(middle), point_of(corner));
    const float length = std::sqrt(dot(way, way));
    const float share = length > 0.0f ? std::min(kInsideShare, kInsideMost / length) : 0.0f;
    return {corner.x + way[0] * share, corner.y + way[1] * share, corner.z + way[2] * share};
}

} // namespace df::level
