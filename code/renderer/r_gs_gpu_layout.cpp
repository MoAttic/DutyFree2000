// SPDX-License-Identifier: GPL-3.0-or-later
// Where the 2D draws of the guest sit in a picture wider than 4 by 3. The guest places them for a
// 4 by 3 frame, and the wider frame stretches them. Only the columns are compressed back, around
// an anchor. World draws are left alone, since the projection already widens them. The glow of a
// light stands at a place of the world, so its own middle is its anchor.
#include "r_gs_gpu_bridge.h"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <span>

namespace dfs::renderer {
namespace bridge {
namespace {
/** The value of ZTST that always passes. */
constexpr int kZtstAlways = 1;
/** The terms of ALPHA that add the weighed source to what lies under it. */
constexpr int kTermSource = 0, kTermDestination = 1, kTermZero = 2;
/** The share of the picture width two boxes may be apart and still be one element. */
constexpr float kGapShare = 1.0f / 40.0f;
/** The share of the picture width of the band at each side that an element anchors from. */
constexpr float kSideShare = 1.0f / 3.0f;

/** The vertices the draw holds, never more than its array. */
std::span<const GsVertex> vertices_of(const GsDraw &draw) {
    const std::span<const GsVertex> all(draw.vertices);
    return all.first(std::min(static_cast<size_t>(draw.vertex_count), all.size()));
}

/** Says whether no depth test can hide the draw behind the world. A triangle that always passes but
 *  leaves a depth belongs to the world: gunGfx (gun.c) draws the weapon in the hand that way first,
 *  and its faces square to the view are as flat as a 2D draw. The HUD, the text and the menus mask
 *  the depth or draw at the nearest one. */
bool in_front(const GsDraw &draw) {
    const bool passes = !draw.state.zte || draw.state.ztst == kZtstAlways;
    const bool leaves_depth = draw.kind == GsPrimitive::Triangle && !draw.target.zmsk;
    if (passes && !leaves_depth) {
        return true;
    }
    const uint32_t nearest = depth_max(draw.target.zpsm);
    return std::ranges::all_of(vertices_of(draw),
                               [nearest](const GsVertex &v) { return v.z >= nearest; });
}

/** Says whether the vertices lie in one plane that faces the screen, so no perspective bends it. */
bool flat_to_screen(const GsDraw &draw) {
    if (draw.kind == GsPrimitive::Sprite) {
        return true;
    }
    const GsVertex &first = draw.vertices[0];
    return std::ranges::all_of(vertices_of(draw), [&](const GsVertex &v) {
        const bool unbent = v.uv || v.q == first.q;
        return v.z == first.z && unbent;
    });
}

/** Finds the root of an element, shortening the path on the way. */
size_t root_of(std::vector<size_t> &parent, size_t at) {
    while (parent[at] != at) {
        parent[at] = parent[parent[at]];
        at = parent[at];
    }
    return at;
}

/** Grows a box to hold another. */
void join(FlatBox &into, const FlatBox &box) {
    into.x0 = std::min(into.x0, box.x0);
    into.y0 = std::min(into.y0, box.y0);
    into.x1 = std::max(into.x1, box.x1);
    into.y1 = std::max(into.y1, box.y1);
}

/** Says whether two boxes touch or are no further apart than the gap. */
bool near(const FlatBox &a, const FlatBox &b, float gap) {
    const bool across = a.x0 <= b.x1 + gap && b.x0 <= a.x1 + gap;
    return across && a.y0 <= b.y1 + gap && b.y0 <= a.y1 + gap;
}

/** Makes each of so many draws an element of its own. */
void part(std::vector<size_t> &parent, size_t count) {
    parent.resize(count);
    std::iota(parent.begin(), parent.end(), size_t{0});
}

/** Fills in the box of each element at its root. */
void enclose(std::span<const FlatBox> boxes, FlatRoom &room) {
    room.whole.assign(boxes.begin(), boxes.end());
    for (size_t i = 0; i < boxes.size(); ++i) {
        join(room.whole[root_of(room.parent, i)], boxes[i]);
    }
}

/** Joins the draws that share a corner, as the triangles of one fan or strip do. */
void join_meshes(std::span<const MoTechGpuVertex> vertices, std::span<const FlatDraw> flat,
                 FlatRoom &room) {
    std::vector<FlatCorner> &corners = room.corners;
    corners.clear();
    for (size_t i = 0; i < flat.size(); ++i) {
        for (uint32_t v = flat[i].first; v < flat[i].end; ++v) {
            corners.push_back({vertices[v].x, vertices[v].y, i});
        }
    }
    std::sort(corners.begin(), corners.end(), [](const FlatCorner &a, const FlatCorner &b) {
        return std::pair(a.x, a.y) < std::pair(b.x, b.y);
    });
    part(room.parent, flat.size());
    for (size_t i = 1; i < corners.size(); ++i) {
        const FlatCorner &a = corners[i - 1], &b = corners[i];
        if (std::pair(a.x, a.y) == std::pair(b.x, b.y)) {
            room.parent[root_of(room.parent, b.draw)] = root_of(room.parent, a.draw);
        }
    }
}

/** The column that stays put when the element of a box is compressed. */
float anchor_of(const FlatBox &box, const FlatFrame &frame) {
    const float side = frame.width * kSideShare, middle = frame.width * 0.5f;
    if (frame.anchored && box.x0 < side && box.x1 <= middle) {
        return 0.0f;
    }
    if (frame.anchored && box.x1 > frame.width - side && box.x0 >= middle) {
        return frame.width;
    }
    return middle;
}
/** How far a box at an edge of the frame moves in, toward its middle. A box in the middle, or
 *  one across it, stays. */
float inward(float low, float high, float length, float inset) {
    const float side = length * kSideShare, middle = length * 0.5f;
    if (low < side && high <= middle) {
        return inset;
    }
    return high > length - side && low >= middle ? -inset : 0.0f;
}
} // namespace

bool screen_space(const GsDraw &draw) {
    return flat_to_screen(draw) && in_front(draw);
}

bool world_space(const GsDraw &draw) {
    return draw.kind == GsPrimitive::Triangle && !flat_to_screen(draw) && !in_front(draw);
}

bool light_sprite(const GsDraw &draw) {
    const GsPixelState &s = draw.state;
    const bool whole_source = s.ab_a == kTermSource && s.ab_b == kTermZero;
    const bool adds = s.abe && whole_source && s.ab_d == kTermDestination;
    const bool textured = draw.kind == GsPrimitive::Sprite && draw.texture.enabled;
    const bool over_all = draw.target.zmsk && in_front(draw);
    return textured && adds && over_all;
}

void narrow(std::span<MoTechGpuVertex> vertices, const FlatBox &box, float kept) {
    const float middle = (box.x0 + box.x1) * 0.5f;
    for (MoTechGpuVertex &v : vertices) {
        v.x = middle + (v.x - middle) * kept;
    }
}

bool covers_width(const FlatBox &box, const FlatFrame &frame) {
    return box.x0 <= frame.slack && box.x1 >= frame.width - frame.slack;
}

bool covers_height(const FlatBox &box, const FlatFrame &frame) {
    return box.y0 <= frame.slack && box.y1 >= frame.height - frame.slack;
}

void drop_overlays(std::span<const MoTechGpuVertex> vertices, const FlatFrame &frame,
                   std::vector<FlatDraw> &flat, std::vector<FlatBox> &boxes, FlatRoom &room) {
    join_meshes(vertices, flat, room);
    enclose(boxes, room);
    size_t left = 0;
    for (size_t i = 0; i < boxes.size(); ++i) {
        const FlatBox &mesh = room.whole[root_of(room.parent, i)];
        const bool spills = mesh.x0 < -frame.slack && mesh.x1 > frame.width + frame.slack;
        if (!spills) {
            flat[left] = flat[i];
            boxes[left] = boxes[i];
            ++left;
        }
    }
    flat.resize(left);
    boxes.resize(left);
}

void place_flat(std::span<const FlatBox> boxes, const FlatFrame &frame, FlatRoom &room) {
    std::vector<size_t> &parent = room.parent, &order = room.order;
    part(parent, boxes.size());
    order = parent;
    std::sort(order.begin(), order.end(),
              [&](size_t a, size_t b) { return boxes[a].x0 < boxes[b].x0; });
    const float gap = frame.width * kGapShare;
    // A backdrop is an element of its own, or it would join every element drawn over it.
    const auto backdrop = [&](size_t i) {
        return covers_width(boxes[i], frame) && covers_height(boxes[i], frame);
    };
    for (size_t i = 0; i < order.size(); ++i) {
        const FlatBox &a = boxes[order[i]];
        for (size_t j = i + 1; j < order.size() && boxes[order[j]].x0 <= a.x1 + gap; ++j) {
            const bool alone = backdrop(order[i]) || backdrop(order[j]);
            if (!alone && near(a, boxes[order[j]], gap)) {
                parent[root_of(parent, order[j])] = root_of(parent, order[i]);
            }
        }
    }
    enclose(boxes, room);
    std::vector<FlatPlace> &placed = room.places;
    placed.resize(boxes.size());
    for (size_t i = 0; i < boxes.size(); ++i) {
        const FlatBox &element = room.whole[root_of(parent, i)];
        const bool backdrop_element = covers_width(element, frame) && covers_height(element, frame);
        placed[i] = {anchor_of(element, frame), backdrop_element};
        if (!backdrop_element) {
            placed[i].shift_x = inward(element.x0, element.x1, frame.width, frame.inset_x);
            placed[i].shift_y = inward(element.y0, element.y1, frame.height, frame.inset_y);
        }
    }
}
} // namespace bridge

float gs_2d_squeeze(float aspect_scale) {
    // A fitted area a hair wider than 4 by 3, from whole pixels, is the same shape.
    constexpr float kSameShape = 1.005f;
    return aspect_scale > kSameShape ? 1.0f / aspect_scale : 1.0f;
}
} // namespace dfs::renderer
