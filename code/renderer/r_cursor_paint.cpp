// SPDX-License-Identifier: GPL-3.0-or-later
// The pose, the light and the colors are those of the pictures the owner picked. A smooth step of
// those pictures is a row of triangles here, whose corners carry the step.
#include "r_cursor_paint.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace dfs::renderer {
namespace {
using df::level::CursorModel;
using df::level::kModelAxes;
using df::level::ModelTriangle;
using sys::MenuImage;
using Vec3 = std::array<float, kModelAxes>;
using Matrix = std::array<Vec3, kModelAxes>;
using Vertices = std::vector<MoTechGpuVertex>;

/** A place on the canvas in pixels, y down. */
struct Spot {
    float x = 0.0f, y = 0.0f;
};

constexpr float kCanvas = float(sys::kCursorSides.front());
/** Where the tip of the silhouette stands, and how far the silhouette reaches. */
constexpr float kTip = kCanvas * sys::kCursorTip, kFar = 121.0f;
constexpr float kByteMax = 255.0f;
constexpr uint32_t kByte = 255u, kGreenShift = 8u, kBlueShift = 16u, kAlphaShift = 24u;
/** The pieces a smooth step is drawn in. */
constexpr int kSteps = 4;

/** The dot product. */
float dot(const Vec3 &a, const Vec3 &b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
/** Takes the second vector from the first. */
Vec3 minus(const Vec3 &a, const Vec3 &b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
/** The vector scaled. */
Vec3 times(const Vec3 &a, float scale) {
    return {a[0] * scale, a[1] * scale, a[2] * scale};
}
/** The product of each pair of numbers. */
Vec3 times(const Vec3 &a, const Vec3 &b) {
    return {a[0] * b[0], a[1] * b[1], a[2] * b[2]};
}
/** Adds one vector to another. */
Vec3 plus(const Vec3 &a, const Vec3 &b) {
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
}
/** The middle of a triangle. */
Vec3 middle_of(const Vec3 &a, const Vec3 &b, const Vec3 &c) {
    return times(plus(plus(a, b), c), 1.0f / float(df::level::kTriangleCorners));
}
/** The vector at length one. */
Vec3 unit(const Vec3 &a) {
    return times(a, 1.0f / std::sqrt(dot(a, a)));
}
/** The cross product. */
Vec3 cross(const Vec3 &a, const Vec3 &b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
/** Turns by a rotation. */
Vec3 turn(const Matrix &m, const Vec3 &v) {
    return {dot(m[0], v), dot(m[1], v), dot(m[2], v)};
}
/** Turns by the inverse of a rotation. */
Vec3 turn_back(const Matrix &m, const Vec3 &v) {
    return plus(plus(times(m[0], v[0]), times(m[1], v[1])), times(m[2], v[2]));
}
/** A color of bytes from 0 to 1. */
constexpr Vec3 bytes(float r, float g, float b) {
    return {r / kByteMax, g / kByteMax, b / kByteMax};
}
/** The smooth step from 0 at one value to 1 at another. */
float smooth(float x, float from, float to) {
    constexpr float kLevelEnds = 3.0f; // The factor of the cubic that is level at both ends.
    const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
    return t * t * (kLevelEnds - 2.0f * t);
}
/** The place a share of the way along a step. */
float along(float from, float to, int step, int steps = kSteps) {
    return from + (to - from) * float(step) / float(steps);
}

/** The texel of a color. */
uint32_t texel(const Vec3 &color, float alpha) {
    const auto byte = [](float value) {
        return static_cast<uint32_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * kByteMax));
    };
    return byte(color[0]) | byte(color[1]) << kGreenShift | byte(color[2]) << kBlueShift |
           byte(alpha) << kAlphaShift;
}
/** The color of a texel. */
Vec3 color_of(uint32_t value) {
    return bytes(float(value & kByte), float(value >> kGreenShift & kByte),
                 float(value >> kBlueShift & kByte));
}

/** A vertex on the canvas without perspective. */
MoTechGpuVertex flat(Spot at, const Vec3 &color, float alpha) {
    MoTechGpuVertex v{};
    v.x = at.x / kCanvas * 2.0f - 1.0f;
    v.y = 1.0f - at.y / kCanvas * 2.0f;
    v.w = v.q = 1.0f; // z stays 0, before every model
    v.s = at.x / kCanvas;
    v.t = at.y / kCanvas;
    v.r = color[0], v.g = color[1], v.b = color[2], v.a = alpha;
    return v;
}
constexpr size_t kQuadCorners = 4;
/** Adds the two triangles of four corners that go around. */
void add_quad(Vertices &out, const std::array<MoTechGpuVertex, kQuadCorners> &c) {
    out.insert(out.end(), {c[0], c[1], c[2], c[0], c[2], c.back()});
}

// The camera.

/** The nearest and the farthest w that a model has. */
constexpr float kNearW = 0.2f, kFarW = 2.0f;

/** A pinhole camera whose picture stands on the canvas with its top left corner on the tip. */
class Camera {
  public:
    /** Looks at the triangles, turned, from a distance. */
    Camera(const std::vector<ModelTriangle> &model, const Matrix &pose, float distance)
        : pose_(pose), distance_(distance) {
        std::vector<Spot> spots;
        for (const ModelTriangle &t : model) {
            for (const auto &corner : t.corners) {
                spots.push_back(spot(corner.place));
            }
        }
        if (spots.empty()) {
            throw std::runtime_error("The model of a cursor is empty");
        }
        Spot first = spots.front();
        for (const Spot &at : spots) {
            first = at.x + at.y < first.x + first.y ? at : first;
        }
        float reach = 0.0f;
        for (const Spot &at : spots) {
            reach = std::max({reach, at.x - first.x, at.y - first.y});
        }
        scale_ = (kFar - kTip) / reach;
        move_ = {kTip - first.x * scale_, kTip - first.y * scale_};
    }
    /** Where a place of the model stands on the canvas. */
    Spot spot(const Vec3 &place) const {
        const Vec3 seen = turn(pose_, place);
        const float near = distance_ / (distance_ + seen[2]);
        return {seen[0] * near * scale_ + move_.x, seen[1] * near * scale_ + move_.y};
    }
    /** The vertex of a place of the model. */
    MoTechGpuVertex vertex(const Vec3 &place, const Vec3 &color, float alpha) const {
        MoTechGpuVertex v = flat(spot(place), color, alpha);
        v.w = (distance_ + turn(pose_, place)[2]) / distance_;
        v.x *= v.w;
        v.y *= v.w;
        v.z = kFarW / (kFarW - kNearW) * (v.w - kNearW);
        return v;
    }
    /** Where the eye is in the space of the model. */
    Vec3 eye() const {
        return times(pose_[2], -distance_);
    }

  private:
    Matrix pose_;
    float distance_;
    float scale_ = 1.0f;
    Spot move_{};
};

// The textures.

/** A part of the columns of a texture. */
struct Columns {
    int first, count;
};

/** The part of a texture and then its mirror image on both sides, so that it repeats without an
 *  edge. Its contrast about its mean grows by a factor. */
MenuImage mirrored(const MenuImage &from, Columns part, float contrast) {
    if (part.first + part.count > from.width) {
        throw std::runtime_error("A texture of a cursor is too narrow");
    }
    const auto at = [&](int x, int y) {
        return color_of(from.texels[size_t(y) * size_t(from.width) + size_t(part.first + x)]);
    };
    Vec3 mean{};
    for (int i = 0; i < part.count * from.height; ++i) {
        mean = plus(mean, at(i % part.count, i / part.count));
    }
    mean = times(mean, 1.0f / float(part.count * from.height));
    MenuImage out{2 * part.count, 2 * from.height, {}};
    out.texels.reserve(size_t(out.width) * size_t(out.height));
    for (int y = 0; y < out.height; ++y) {
        for (int x = 0; x < out.width; ++x) {
            const Vec3 color = at(std::min(x, out.width - 1 - x), std::min(y, out.height - 1 - y));
            out.texels.push_back(texel(plus(mean, times(minus(color, mean), contrast)), 1.0f));
        }
    }
    return out;
}

/** Sets the texture place of a vertex, in texels whose middle is a whole number. */
void read_at(MoTechGpuVertex &v, const MenuImage &texture, float across, float down) {
    v.s = (across + 0.5f) / float(texture.width);
    v.t = (down + 0.5f) / float(texture.height);
}

// The outline.

/** The corners of the smallest polygon without dents around the spots, in order around it. */
std::vector<Spot> hull(std::vector<Spot> spots) {
    std::sort(spots.begin(), spots.end(),
              [](const Spot &a, const Spot &b) { return a.x != b.x ? a.x < b.x : a.y < b.y; });
    constexpr float kStraight = 1e-3f;
    const auto half = [&](auto from, auto to) {
        std::vector<Spot> side;
        for (auto at = from; at != to; ++at) {
            while (side.size() > 1) {
                const Spot &a = side[side.size() - 2], &b = side.back();
                if ((b.x - a.x) * (at->y - a.y) - (b.y - a.y) * (at->x - a.x) > kStraight) {
                    break;
                }
                side.pop_back();
            }
            side.push_back(*at);
        }
        side.pop_back(); // The other half starts with it.
        return side;
    };
    std::vector<Spot> out = half(spots.begin(), spots.end());
    const std::vector<Spot> rest = half(spots.rbegin(), spots.rend());
    out.insert(out.end(), rest.begin(), rest.end());
    return out;
}

/** The outline of a cursor with the direction into it from every side. */
class Outline {
  public:
    /** Takes the corners in order around it. */
    explicit Outline(std::vector<Spot> corners) : corners_(std::move(corners)) {
        for (size_t i = 0; i < corners_.size(); ++i) {
            const Spot a = corners_[i], b = corner(i + 1);
            const float length = std::hypot(b.x - a.x, b.y - a.y);
            inward_.push_back({-(b.y - a.y) / length, (b.x - a.x) / length});
        }
    }
    /** The count of sides, which is that of corners. */
    size_t sides() const {
        return corners_.size();
    }
    /** A corner, counted around. */
    Spot corner(size_t i) const {
        return corners_[i % corners_.size()];
    }
    /** The direction into the outline from the side after a corner. */
    Spot inward(size_t i) const {
        return inward_[i % inward_.size()];
    }
    /** The corner moved in so that it is this far from both of its sides. */
    Spot inset(size_t i, float distance) const {
        const Spot a = inward(i + sides() - 1), b = inward(i);
        const float share = distance / (1.0f + a.x * b.x + a.y * b.y);
        const Spot at = corner(i);
        return {at.x + (a.x + b.x) * share, at.y + (a.y + b.y) * share};
    }

  private:
    std::vector<Spot> corners_, inward_;
};

/** The whole inside of an outline. */
Vertices fill(const Outline &outline) {
    Vertices out;
    const auto at = [&](size_t i) { return flat(outline.corner(i), {1, 1, 1}, 1.0f); };
    for (size_t i = 1; i + 1 < outline.sides(); ++i) {
        out.insert(out.end(), {at(0), at(i), at(i + 1)});
    }
    return out;
}

/** A line inside an outline: solid up to a distance from the edge and gone at another one. */
struct Line {
    Vec3 color;
    float strength, solid, gone;
};

/** The triangles of a line. */
Vertices line_inside(const Outline &outline, const Line &line) {
    std::vector<float> stops{0.0f};
    for (int step = 0; step <= kSteps; ++step) {
        stops.push_back(along(line.solid, line.gone, step));
    }
    Vertices out;
    const auto at = [&](size_t corner, float distance) {
        return flat(outline.inset(corner, distance), line.color,
                    line.strength * (1.0f - smooth(distance, line.solid, line.gone)));
    };
    for (size_t i = 0; i < outline.sides(); ++i) {
        for (size_t s = 0; s + 1 < stops.size(); ++s) {
            add_quad(out, {at(i, stops[s]), at(i + 1, stops[s]), at(i + 1, stops[s + 1]),
                           at(i, stops[s + 1])});
        }
    }
    return out;
}

/** The glow outside an outline. */
constexpr float kHaloReach = 5.5f, kHaloPower = 1.5f;
/** The distances from the edge of the canvas between which the glow comes up. */
constexpr float kHaloClear = 2.1f, kHaloFull = 5.5f;
constexpr int kHaloAcross = 16, kHaloOut = 8;

/** The color of a glow, and how much it covers at the outline. */
struct Halo {
    Vec3 color;
    float strength;
};

/** One end of a strip of glow: where it starts and the way out. */
struct Ray {
    Spot from, out;
};

/** Adds the glow between two rays. */
void add_glow(Vertices &out, const Ray &a, const Ray &b, const Halo &halo) {
    const auto at = [&](const Ray &ray, int step) {
        const float far = along(0.0f, kHaloReach, step, kHaloOut);
        const Spot spot{ray.from.x + ray.out.x * far, ray.from.y + ray.out.y * far};
        const float side = std::min({spot.x, spot.y, kCanvas - spot.x, kCanvas - spot.y});
        const float alpha = halo.strength * std::pow(1.0f - far / kHaloReach, kHaloPower) *
                            smooth(side, kHaloClear, kHaloFull);
        return flat(spot, halo.color, alpha);
    };
    for (int step = 0; step < kHaloOut; ++step) {
        add_quad(out, {at(a, step), at(b, step), at(b, step + 1), at(a, step + 1)});
    }
}

/** The glow along every side and around every corner. */
Vertices glow_around(const Outline &outline, const Halo &halo) {
    Vertices out;
    for (size_t i = 0; i < outline.sides(); ++i) {
        const Spot a = outline.corner(i), b = outline.corner(i + 1);
        const Spot way{-outline.inward(i).x, -outline.inward(i).y};
        const auto on_side = [&](int step) {
            return Ray{{along(a.x, b.x, step, kHaloAcross), along(a.y, b.y, step, kHaloAcross)},
                       way};
        };
        const Spot next{-outline.inward(i + 1).x, -outline.inward(i + 1).y};
        const float angle =
            std::atan2(way.x * next.y - way.y * next.x, way.x * next.x + way.y * next.y);
        const auto round_corner = [&](int step) {
            const float turned = along(0.0f, angle, step, kHaloAcross);
            const float c = std::cos(turned), s = std::sin(turned);
            return Ray{b, {way.x * c - way.y * s, way.x * s + way.y * c}};
        };
        for (int step = 0; step < kHaloAcross; ++step) {
            add_glow(out, on_side(step), on_side(step + 1), halo);
            add_glow(out, round_corner(step), round_corner(step + 1), halo);
        }
    }
    return out;
}

/** How a cursor ends at its edge, at rest and over a button. */
struct Finish {
    Vec3 ink, rim;
    Halo halo;
    float line, rim_width, lift;
};
/** The green of the menus, which marks a cursor over a button. */
constexpr Vec3 kButtonGreen = bytes(84, 255, 96);
constexpr float kInkStrength = 0.85f, kInkSolid = 0.6f, kInkGone = 1.4f;
constexpr float kRimStrength = 0.92f, kRimSolid = 0.7f, kRimGone = 1.5f;

/** Adds the outline of a model to its painting. */
void finish(CursorPainting &out, const std::vector<ModelTriangle> &model, const Camera &camera,
            const Finish &how) {
    std::vector<Spot> spots;
    for (const ModelTriangle &t : model) {
        for (const auto &corner : t.corners) {
            spots.push_back(camera.spot(corner.place));
        }
    }
    const Outline outline(hull(std::move(spots)));
    out.body = fill(outline);
    out.contour =
        line_inside(outline, {how.ink, kInkStrength, how.line * kInkSolid, how.line * kInkGone});
    out.rim = line_inside(
        outline, {how.rim, kRimStrength, how.rim_width * kRimSolid, how.rim_width * kRimGone});
    out.halo = glow_around(outline, how.halo);
    out.lift = how.lift;
    out.ink = texel(how.ink, 0.0f);
}

// The crystal.

constexpr Matrix kShardPose = {
    {{0.3799f, 0.6058f, -0.6991f}, {-0.0859f, 0.7756f, 0.6254f}, {0.921f, -0.1775f, 0.3467f}}};
constexpr float kShardDistance = 2.2f;
constexpr Vec3 kShardSun = {-0.45f, -0.66f, -0.60f};
constexpr Vec3 kShardDeep = bytes(26, 14, 74);
constexpr Vec3 kNearTone = {0.98f, 0.90f, 1.10f};
constexpr Vec3 kFarTone = {0.98f, 0.94f, 1.12f};
constexpr Vec3 kShine = bytes(236, 232, 255), kFleck = bytes(232, 236, 255);
constexpr Vec3 kCrease = bytes(0xF6, 0xF0, 0xFF);
constexpr float kShardGain = 1.30f, kShardBase = 0.22f, kShineStrength = 0.55f, kShinePower = 22.0f;
constexpr float kLightMiddle = 0.55f, kLightSpan = 0.75f;
constexpr float kFleckStrength = 0.85f, kFleckFrom = 150.0f, kFleckTo = 235.0f;
constexpr float kFleckAcross = 44.0f, kFleckDepth = 0.6f, kFleckDown = 34.0f;
constexpr float kNearCover = 0.66f, kFarCover = 0.80f;
constexpr float kCreaseStrength = 0.95f, kFarCreaseShare = 0.45f;
constexpr float kCreaseSolid = 0.2f, kCreaseGone = 0.95f;
/** Two facets whose normals agree this well are one. */
constexpr float kSameFacet = 0.985f;
/** The shard is as bright as the text below it, so its rim is wide and its halo dark. */
constexpr Finish kShardFinish = {
    bytes(38, 24, 84), kButtonGreen, {bytes(6, 14, 10), 0.9f}, 1.35f, 2.4f, 0.10f};
/** The textures of the crystal painting. */
constexpr int kSheenTexture = 0, kFleckTexture = 1;

/** The white of the flecks, whose alpha says where the texture is pale. */
MenuImage flecks(const MenuImage &quartz) {
    MenuImage out = mirrored(quartz, {0, quartz.width}, 1.0f);
    for (uint32_t &value : out.texels) {
        const Vec3 color = color_of(value);
        const float mean = (color[0] + color[1] + color[2]) / float(color.size()) * kByteMax;
        value = texel({1, 1, 1}, smooth(mean, kFleckFrom, kFleckTo));
    }
    return out;
}

/** One facet triangle of the shard. */
struct Facet {
    const ModelTriangle *own; /**< Where the disc has it. */
    ModelTriangle placed;     /**< The same about the middle of the shard. */
    Vec3 normal{};            /**< Out of the shard, as the camera is turned. */
    size_t plane = 0;         /**< The first facet that lies in its plane. */
    bool near = false;        /**< Whether it faces the eye. */
};

/** The middle of the different corners of a model. */
Vec3 middle(const std::vector<ModelTriangle> &model) {
    constexpr float kSame = 1e5f;
    std::map<std::array<int64_t, kModelAxes>, Vec3> corners;
    for (const ModelTriangle &t : model) {
        for (const auto &corner : t.corners) {
            const Vec3 &p = corner.place;
            corners.try_emplace(
                {std::lround(p[0] * kSame), std::lround(p[1] * kSame), std::lround(p[2] * kSame)},
                p);
        }
    }
    Vec3 sum{};
    for (const auto &[key, place] : corners) {
        sum = plus(sum, place);
    }
    return times(sum, 1.0f / float(corners.size()));
}

/** The facets of a shard about its middle, seen by the camera of its pose. */
std::vector<Facet> facets_of(const std::vector<ModelTriangle> &shard) {
    const Vec3 centre = middle(shard);
    const Vec3 eye = times(kShardPose[2], -kShardDistance);
    std::vector<Facet> out;
    for (const ModelTriangle &t : shard) {
        Facet facet{&t, t};
        for (auto &corner : facet.placed.corners) {
            corner.place = minus(corner.place, centre);
        }
        const auto &[a, b, c] = facet.placed.corners;
        Vec3 normal = unit(cross(minus(b.place, a.place), minus(c.place, a.place)));
        const Vec3 at = middle_of(a.place, b.place, c.place);
        normal = dot(normal, at) < 0.0f ? times(normal, -1.0f) : normal;
        facet.near = dot(normal, minus(eye, a.place)) > 0.0f;
        facet.normal = turn(kShardPose, normal);
        facet.plane = out.size();
        const auto same = std::find_if(out.begin(), out.end(), [&](const Facet &other) {
            return dot(other.normal, facet.normal) > kSameFacet;
        });
        facet.plane = same == out.end() ? facet.plane : same->plane;
        out.push_back(facet);
    }
    return out;
}

/** The light a facet has everywhere, and what it takes of its texture. */
struct FacetLight {
    Vec3 fixed, texture;
};
/** Lights a facet by the sun of the pose. */
FacetLight light_of(const Facet &facet) {
    const Vec3 sun = unit(kShardSun), half = unit(plus(sun, {0, 0, -1}));
    const float facing = std::clamp(dot(facet.normal, sun), -1.0f, 1.0f);
    const float lit = std::clamp(kLightMiddle + kLightSpan * facing, 0.0f, 1.0f);
    const float share = kShardBase + (1.0f - kShardBase) * lit;
    const Vec3 &tone = facet.near ? kNearTone : kFarTone;
    const float shine = std::pow(std::clamp(dot(facet.normal, half), 0.0f, 1.0f), kShinePower);
    return {
        plus(times(times(kShardDeep, 1.0f - share), tone), times(kShine, shine * kShineStrength)),
        times(tone, kShardGain * share)};
}

/** Adds a light line between two spots that fades to both sides. */
void add_crease(Vertices &out, Spot a, Spot b, float strength) {
    const float length = std::hypot(b.x - a.x, b.y - a.y);
    const Spot way{-(b.y - a.y) / length, (b.x - a.x) / length};
    std::vector<float> stops;
    for (int step = kSteps; step >= 0; --step) {
        stops.push_back(-along(kCreaseSolid, kCreaseGone, step));
    }
    for (int step = 0; step <= kSteps; ++step) {
        stops.push_back(along(kCreaseSolid, kCreaseGone, step));
    }
    const auto at = [&](Spot from, float off) {
        const float alpha = strength * (1.0f - smooth(std::abs(off), kCreaseSolid, kCreaseGone));
        return flat({from.x + way.x * off, from.y + way.y * off}, times(kCrease, kPaintRange),
                    alpha);
    };
    for (size_t i = 0; i + 1 < stops.size(); ++i) {
        add_quad(out, {at(a, stops[i]), at(b, stops[i]), at(b, stops[i + 1]), at(a, stops[i + 1])});
    }
}

/** The corners that two facets share. */
std::vector<Vec3> shared_corners(const Facet &one, const Facet &other) {
    constexpr float kSame = 1e-4f;
    std::vector<Vec3> out;
    for (const auto &a : one.placed.corners) {
        for (const auto &b : other.placed.corners) {
            const Vec3 gap = minus(a.place, b.place);
            if (dot(gap, gap) < kSame * kSame) {
                out.push_back(a.place);
            }
        }
    }
    return out;
}

/** The lines where two facets of one side meet. The far ones are fainter. */
Vertices creases(const std::vector<Facet> &facets, const Camera &camera, bool near) {
    std::vector<const Facet *> side;
    for (const Facet &facet : facets) {
        if (facet.near == near) {
            side.push_back(&facet);
        }
    }
    const float strength = kCreaseStrength * (near ? 1.0f : kFarCreaseShare);
    Vertices out;
    for (size_t i = 0; i < side.size(); ++i) {
        for (size_t j = 0; j < i; ++j) {
            const auto shared = shared_corners(*side[j], *side[i]);
            if (shared.size() == 2 && side[i]->plane != side[j]->plane) {
                add_crease(out, camera.spot(shared[0]), camera.spot(shared[1]), strength);
            }
        }
    }
    return out;
}

/** One side of the shard: its light, its texture, its flecks when it is the far one, and its
 *  creases. */
PaintGroup shard_side(const std::vector<Facet> &facets, const Camera &camera,
                      const std::vector<PaintTexture> &textures, bool near) {
    PaintLayer base{PaintLayer::kPlain, PaintBlend::Cover, {}};
    PaintLayer sheen{kSheenTexture, PaintBlend::Add, {}};
    PaintLayer fleck{kFleckTexture, PaintBlend::Stain, {}};
    const MenuImage &quartz = textures[size_t(kSheenTexture)].image;
    for (const Facet &facet : facets) {
        if (facet.near != near) {
            continue;
        }
        const FacetLight light = light_of(facet);
        for (size_t c = 0; c < facet.placed.corners.size(); ++c) {
            const auto &corner = facet.placed.corners[c];
            const Vec3 &p = facet.own->corners[c].place;
            base.vertices.push_back(
                camera.vertex(corner.place, times(light.fixed, kPaintRange), 1.0f));
            MoTechGpuVertex v = camera.vertex(
                corner.place, times(times(light.texture, corner.tint), kPaintRange), 1.0f);
            read_at(v, quartz, corner.uv[0] * float(quartz.width),
                    corner.uv[1] * float(quartz.height));
            sheen.vertices.push_back(v);
            v = camera.vertex(corner.place, times(kFleck, kPaintRange), kFleckStrength);
            read_at(v, textures[size_t(kFleckTexture)].image,
                    (p[0] + kFleckDepth * p[2]) * kFleckAcross, p[1] * kFleckDown);
            fleck.vertices.push_back(v);
        }
    }
    PaintGroup out{{std::move(base), std::move(sheen)}, near ? kNearCover : kFarCover};
    if (!near) {
        out.layers.push_back(std::move(fleck));
    }
    out.layers.push_back({PaintLayer::kPlain, PaintBlend::Over, creases(facets, camera, near)});
    return out;
}

// The brick.

constexpr Matrix kBrickPose = {
    {{-0.1456f, -0.7004f, 0.6988f}, {0.8777f, -0.4174f, -0.2354f}, {0.4565f, 0.5791f, 0.6755f}}};
constexpr float kBrickDistance = 0.6f;
constexpr Vec3 kBrickSun = {-0.30f, -0.62f, -0.72f};
/** Half the width and length of the brick and of its hollow, and where its front, the floor of the
 *  hollow and its back lie. */
constexpr float kHalfWidth = 0.094531f, kHalfLength = 0.189844f;
constexpr float kOpenWidth = 0.065625f, kOpenLength = 0.165625f;
constexpr float kFront = -0.0625f, kFloor = -0.045313f, kBack = 0.065625f;
/** Where the walls of the hollow meet its floor. */
constexpr float kFloorWidth = 0.028906f, kFloorLength = 0.121875f;
constexpr float kTouch = 1e-4f, kSquareOn = 0.9f;
/** The texels in a unit of the model, and where the outer faces start in the clay. */
constexpr float kTexels = 300.0f, kClayAcross = 64.0f, kClayDown = 20.0f;
/** The distances over which a shadow, the shade of a corner, a worn edge and the lip change. */
constexpr float kShadowEdge = 0.004f, kCornerShade = 0.014f;
constexpr float kWornSolid = 0.0012f, kWornGone = 0.0050f, kLipGone = 0.003f;
constexpr float kCornerDark = 0.74f, kWornStrength = 0.38f, kLipStrength = 0.45f;
constexpr Vec3 kWorn = bytes(255, 190, 160), kLip = bytes(44, 14, 16);
constexpr Vec3 kBurntTone = {0.74f, 0.56f, 0.60f};
constexpr float kSalmonTone = 1.04f, kSalmonFrom = 0.45f, kSalmonTo = 0.85f;
constexpr float kClayContrast = 1.45f, kOrangeContrast = 1.5f, kBurntContrast = 0.35f;
/** The columns of the hollow texture with the light, the orange and the burnt clay. */
constexpr Columns kSalmonColumns = {2, 35};
constexpr Columns kOrangeColumns = {41, 44};
constexpr Columns kBurntColumns = {90, 38};
constexpr Finish kBrickFinish = {
    bytes(40, 14, 22), kButtonGreen, {kButtonGreen, 0.54f}, 0.8f, 1.1f, 0.10f};

/** The faces of the brick by how they are painted. */
enum class Clay { Rim, End, Side, Floor, Wall };
/** The textures of the brick painting. */
constexpr int kClayPaint = 0, kOrangePaint = 1, kBurntPaint = 2, kSalmonPaint = 3;
/** What a face shows in shadow, and what the full sun adds. */
struct Shading {
    float shadow, sun;
};
constexpr Shading kClayShading = {0.50f, 0.72f};
constexpr Shading kRimShading = {0.50f, 0.50f};
constexpr Shading kFloorShading = {0.46f, 0.52f};

/** A flat polygon without dents, in the space of the model. */
using Cell = std::vector<Vec3>;
/** A number that changes evenly over the model. A cut runs where it is zero. */
using Level = std::function<float(const Vec3 &)>;

/** The two parts of a cell on both sides of where the level is zero. A part may be empty. */
std::array<Cell, 2> halves(const Cell &cell, const Level &level) {
    constexpr float kOnCut = 1e-7f;
    Cell low, high;
    for (size_t i = 0; i < cell.size(); ++i) {
        const Vec3 &a = cell[i], &b = cell[(i + 1) % cell.size()];
        const float at = level(a), next = level(b);
        if (at <= kOnCut) {
            low.push_back(a);
        }
        if (at >= -kOnCut) {
            high.push_back(a);
        }
        if (std::min(at, next) < -kOnCut && std::max(at, next) > kOnCut) {
            const Vec3 between = plus(a, times(minus(b, a), at / (at - next)));
            low.push_back(between);
            high.push_back(between);
        }
    }
    return {std::move(low), std::move(high)};
}

/** Cuts every cell in two where the level is zero. */
void cut(std::vector<Cell> &cells, const Level &level) {
    std::vector<Cell> out;
    for (const Cell &cell : cells) {
        for (Cell &part : halves(cell, level)) {
            if (part.size() > 2) {
                out.push_back(std::move(part));
            }
        }
    }
    cells = std::move(out);
}

/** Cuts the cells at every step of a change that starts at one value of a level and ends at
 *  another. */
void cut_steps(std::vector<Cell> &cells, const Level &level, float from, float to) {
    for (int step = 0; step <= kSteps; ++step) {
        const float value = along(from, to, step);
        cut(cells, [&](const Vec3 &p) { return level(p) - value; });
    }
}

/** Paints the faces of the brick. */
class BrickPainter {
  public:
    /** Paints with a camera and the textures of the painting, which both outlive it. */
    BrickPainter(const Camera &camera, const std::vector<PaintTexture> &textures)
        : camera_(camera), textures_(textures), sun_(turn_back(kBrickPose, unit(kBrickSun))) {}

    /** Paints one face of the model. */
    void add(const ModelTriangle &t) {
        const auto &[a, b, c] = t.corners;
        Vec3 normal = unit(cross(minus(b.place, a.place), minus(c.place, a.place)));
        if (dot(normal, minus(camera_.eye(), a.place)) < 0.0f) {
            normal = times(normal, -1.0f);
        }
        const Vec3 middle = middle_of(a.place, b.place, c.place);
        const Clay clay = clay_of(middle, normal);
        std::vector<Cell> cells{{a.place, b.place, c.place}};
        if (clay == Clay::Floor || clay == Clay::Wall) {
            cut_hollow(cells);
        } else {
            cut_outside(cells, clay);
        }
        for (const Cell &cell : cells) {
            for (size_t i = 1; i + 1 < cell.size(); ++i) {
                for (const Vec3 &p : {cell[0], cell[i], cell[i + 1]}) {
                    add_corner(p, clay, dot(normal, sun_));
                }
            }
        }
    }
    /** Gives the layers away. */
    PaintGroup take() {
        PaintGroup out;
        for (int texture = 0; texture < kSalmonPaint; ++texture) {
            out.layers.push_back({texture, PaintBlend::Cover, std::move(clays_[size_t(texture)])});
        }
        out.layers.push_back({kSalmonPaint, PaintBlend::Over, std::move(clays_[kSalmonPaint])});
        out.layers.push_back({PaintLayer::kPlain, PaintBlend::Over, std::move(worn_)});
        out.layers.push_back({PaintLayer::kPlain, PaintBlend::Over, std::move(lip_)});
        return out;
    }

  private:
    /** How a face is painted, by its middle and its normal. */
    static Clay clay_of(const Vec3 &middle, const Vec3 &normal) {
        const bool open =
            std::abs(middle[0]) < kOpenWidth && std::abs(middle[1]) < kOpenLength && middle[2] < 0;
        if (open) {
            return middle[2] > kFloor - kTouch ? Clay::Floor : Clay::Wall;
        }
        if (std::abs(normal[2]) > kSquareOn) {
            return Clay::Rim;
        }
        return std::abs(normal[1]) > kSquareOn ? Clay::End : Clay::Side;
    }
    /** Where the way to the sun from a place in the hollow leaves it. */
    Vec3 way_out(const Vec3 &p) const {
        constexpr float kLeastSlope = 1e-3f; // A sun that is level or behind stays finite.
        return plus(p, times(sun_, (p[2] - kFront) / std::max(-sun_[2], kLeastSlope)));
    }
    /** Cuts the hollow where a shadow ends and where the shade of a corner does. */
    void cut_hollow(std::vector<Cell> &cells) const {
        for (const float side : {-1.0f, 1.0f}) {
            for (const auto &[axis, open, corner] : {std::tuple{0, kOpenWidth, kFloorWidth},
                                                     std::tuple{1, kOpenLength, kFloorLength}}) {
                const size_t at = size_t(axis);
                cut_steps(
                    cells, [&, at](const Vec3 &p) { return way_out(p)[at] * side; },
                    open - kShadowEdge, open + kShadowEdge);
                const Level across = [at, side](const Vec3 &p) { return p[at] * side; };
                cut_steps(cells, across, corner - kCornerShade, corner);
                cut_steps(cells, across, corner, corner + kCornerShade);
            }
        }
    }
    /** Cuts an outer face where its worn edge and the lip of the hollow end. */
    static void cut_outside(std::vector<Cell> &cells, Clay clay) {
        for (const float side : {-1.0f, 1.0f}) {
            const Level wide = [side](const Vec3 &p) { return kHalfWidth - p[0] * side; };
            const Level tall = [side](const Vec3 &p) { return kHalfLength - p[1] * side; };
            const Level deep = [side](const Vec3 &p) {
                return side < 0.0f ? p[2] - kFront : kBack - p[2];
            };
            cut_steps(cells, clay == Clay::Side ? tall : wide, kWornSolid, kWornGone);
            cut_steps(cells, clay == Clay::Rim ? tall : deep, kWornSolid, kWornGone);
            if (clay == Clay::Rim) {
                cut_steps(cells, wide, kHalfWidth - kOpenWidth - kLipGone, kHalfWidth - kOpenWidth);
                cut_steps(cells, tall, kHalfLength - kOpenLength - kLipGone,
                          kHalfLength - kOpenLength);
            }
        }
    }
    /** How much of the sun reaches a place in the hollow. */
    float open_sky(const Vec3 &p) const {
        const Vec3 q = way_out(p);
        const float clear = std::min(kOpenWidth - std::abs(q[0]), kOpenLength - std::abs(q[1]));
        return smooth(clear, -kShadowEdge, kShadowEdge);
    }
    /** The shade in the corners of the hollow. */
    static float corner_shade(const Vec3 &p) {
        const float deep = std::min(std::abs(std::abs(p[0]) - kFloorWidth),
                                    std::abs(std::abs(p[1]) - kFloorLength));
        return kCornerDark + (1.0f - kCornerDark) * smooth(deep, 0.0f, kCornerShade);
    }
    /** Adds a corner with a texture and a color. */
    void paint(int texture, const Vec3 &p, Spot from, const Vec3 &color, float alpha = 1.0f) {
        MoTechGpuVertex v = camera_.vertex(p, times(color, kPaintRange), alpha);
        read_at(v, textures_[size_t(texture)].image, from.x, from.y);
        clays_[size_t(texture)].push_back(v);
    }
    /** Adds one corner of a face to every layer that shows there. */
    void add_corner(const Vec3 &p, Clay clay, float sunward) {
        const Vec3 at = times(p, kTexels);
        const float lit = std::clamp(sunward, 0.0f, 1.0f);
        const auto grey = [](const Shading &shading, float light) {
            const float level = shading.shadow + shading.sun * light;
            return Vec3{level, level, level};
        };
        switch (clay) {
        case Clay::Floor:
            paint(kOrangePaint, p, {at[1], at[0]},
                  times(grey(kFloorShading, lit * open_sky(p)), corner_shade(p)));
            return;
        case Clay::Wall: {
            const float shade = corner_shade(p), tone = kSalmonTone * shade;
            paint(kBurntPaint, p, {at[1], at[0]}, times(kBurntTone, shade));
            paint(kSalmonPaint, p, {at[1], at[0]}, {tone, tone, tone},
                  smooth(sunward, kSalmonFrom, kSalmonTo));
            return;
        }
        case Clay::Rim:
            paint(kOrangePaint, p, {at[1], at[0]}, grey(kRimShading, lit));
            break;
        case Clay::End:
        case Clay::Side:
            paint(kClayPaint, p,
                  {(clay == Clay::End ? at[0] : at[1]) + kClayAcross, at[2] + kClayDown},
                  grey(kClayShading, lit));
            break;
        }
        add_wear(p, clay);
    }
    /** Adds the worn edge of an outer face, and the lip of the hollow. */
    void add_wear(const Vec3 &p, Clay clay) {
        const float wide = kHalfWidth - std::abs(p[0]), tall = kHalfLength - std::abs(p[1]);
        const float deep = std::min(p[2] - kFront, kBack - p[2]);
        const float first = clay == Clay::Side ? tall : wide;
        const float second = clay == Clay::Rim ? tall : deep;
        const float edge = std::min(first, second);
        worn_.push_back(
            camera_.vertex(p, times(kWorn, kPaintRange),
                           kWornStrength * (1.0f - smooth(edge, kWornSolid, kWornGone))));
        if (clay == Clay::Rim) {
            const float lip = std::max(std::abs(p[0]) - kOpenWidth, std::abs(p[1]) - kOpenLength);
            lip_.push_back(camera_.vertex(p, times(kLip, kPaintRange),
                                          kLipStrength * (1.0f - smooth(lip, 0.0f, kLipGone))));
        }
    }

    const Camera &camera_;
    const std::vector<PaintTexture> &textures_;
    Vec3 sun_;
    std::array<Vertices, size_t(kSalmonPaint) + 1> clays_;
    Vertices worn_, lip_;
};
/** The triangles after half a turn about z, which puts y down as on a screen. The poses and the
 *  places above count in that space. */
std::vector<ModelTriangle> turned_down(std::vector<ModelTriangle> model) {
    for (ModelTriangle &t : model) {
        for (auto &corner : t.corners) {
            corner.place = {-corner.place[0], -corner.place[1], corner.place[2]};
        }
    }
    return model;
}
} // namespace

CursorPainting paint_crystal(const CursorModel &shard) {
    const MenuImage &quartz = shard.textures.at(0);
    CursorPainting out;
    out.textures = {{quartz, true}, {flecks(quartz), false}};
    const std::vector<ModelTriangle> down = turned_down(shard.triangles);
    const std::vector<Facet> facets = facets_of(down);
    std::vector<ModelTriangle> placed;
    placed.reserve(facets.size());
    for (const Facet &facet : facets) {
        placed.push_back(facet.placed);
    }
    const Camera camera(placed, kShardPose, kShardDistance);
    out.groups = {shard_side(facets, camera, out.textures, false),
                  shard_side(facets, camera, out.textures, true)};
    finish(out, placed, camera, kShardFinish);
    return out;
}

CursorPainting paint_brick(const CursorModel &brick) {
    const MenuImage &clay = brick.textures.at(0), &hollow = brick.textures.at(1);
    CursorPainting out;
    out.textures = {{mirrored(clay, {0, clay.width}, kClayContrast)},
                    {mirrored(hollow, kOrangeColumns, kOrangeContrast)},
                    {mirrored(hollow, kBurntColumns, kBurntContrast)},
                    {mirrored(hollow, kSalmonColumns, 1.0f)}};
    const std::vector<ModelTriangle> down = turned_down(brick.triangles);
    const Camera camera(down, kBrickPose, kBrickDistance);
    BrickPainter painter(camera, out.textures);
    for (const ModelTriangle &t : down) {
        painter.add(t);
    }
    out.groups.push_back(painter.take());
    finish(out, down, camera, kBrickFinish);
    return out;
}
} // namespace dfs::renderer
