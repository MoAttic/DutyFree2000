// SPDX-License-Identifier: GPL-3.0-or-later
// What stands between a point of a level and its sun. The export fits the sun with it, and Dynamic
// shades the corners of the rooms with it. Baked gets the same shadows from the light baker.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

extern "C" {
#include "motech/light_scene.h"
}

namespace df::level {

/** The triangles of a level that cast a shadow, sorted into boxes so that a ray meets few. */
class Shade {
  public:
    /** Takes the surfaces that cast a shadow. Their vertices are copied. */
    explicit Shade(std::span<const MoTechLightSurface> surfaces);

    /** True when a triangle lies ahead of a point in a unit direction. */
    bool blocks(const MoTechVec3 &from, const MoTechVec3 &toward) const;

    /** The share of a sun that a point of a surface sees, from 0 to 1. A sun with a source_radius
     * is seen in parts, so the edge of its shadow is soft. The point is first lifted along the
     * normal.
     */
    float sun_share(const MoTechLight &sun, const MoTechVec3 &point,
                    const MoTechVec3 &normal) const;

  private:
    static constexpr size_t kAxisCount = 3, kCornerCount = 3;
    using Point = std::array<float, kAxisCount>;
    using Triangle = std::array<Point, kCornerCount>;
    struct Box {
        Point low, high;
    };
    /** A leaf holds count triangles from first on. Any other node holds the nodes first and
     *  first + 1, and a count of 0. */
    struct Node {
        Box box;
        uint32_t first, count;
    };

    static Box box_of(std::span<const Triangle> triangles);
    void split(uint32_t node);

    std::vector<Triangle> triangles_;
    std::vector<Node> nodes_;
};

/** A corner of a triangle, moved a little toward the middle of it. A corner often lies on the foot
 * of a wall, where a hair decides whether it is in the shadow of that wall. */
MoTechVec3 inside_corner(const MoTechVec3 &corner, const MoTechVec3 &middle);

} // namespace df::level
