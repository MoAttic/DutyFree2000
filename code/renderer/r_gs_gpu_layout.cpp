// SPDX-License-Identifier: GPL-3.0-or-later
// Where the 2D draws of the guest sit in a picture wider than 16 by 9. The guest places them for a
// 16 by 9 frame, and the wider frame stretches them. Only the columns are compressed back, around
// an anchor. World draws are left alone, since the projection already widens them.
#include "r_gs_gpu_bridge.h"
#include <algorithm>
#include <cmath>
#include <numeric>

namespace dfs::renderer {
namespace bridge {
namespace {
/** The value of ZTST that always passes. */
constexpr int kZtstAlways = 1;
/** The share of the picture width two boxes may be apart and still be one element. */
constexpr float kGapShare = 1.0f / 40.0f;
/** The share of the picture width of the band at each side that an element anchors from. */
constexpr float kSideShare = 1.0f / 3.0f;

/** Says whether no depth test can hide the draw behind the world. */
bool in_front(const GsDraw &draw) {
    if (!draw.state.zte || draw.state.ztst == kZtstAlways) {
        return true;
    }
    const uint32_t nearest = depth_max(draw.target.zpsm);
    return std::all_of(draw.vertices, draw.vertices + draw.vertex_count,
                       [nearest](const GsVertex &v) { return v.z >= nearest; });
}

/** Says whether the vertices lie in one plane that faces the screen, so no perspective bends it. */
bool flat_to_screen(const GsDraw &draw) {
    if (draw.kind == GsPrimitive::Sprite) {
        return true;
    }
    const GsVertex &first = draw.vertices[0];
    return std::all_of(draw.vertices, draw.vertices + draw.vertex_count, [&](const GsVertex &v) {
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
} // namespace

bool screen_space(const GsDraw &draw) {
    return flat_to_screen(draw) && in_front(draw);
}

bool world_space(const GsDraw &draw) {
    return draw.kind == GsPrimitive::Triangle && !flat_to_screen(draw) && !in_front(draw);
}

bool covers_width(const FlatBox &box, const FlatFrame &frame) {
    return box.x0 <= frame.slack && box.x1 >= frame.width - frame.slack;
}

bool covers_height(const FlatBox &box, const FlatFrame &frame) {
    return box.y0 <= frame.slack && box.y1 >= frame.height - frame.slack;
}

std::vector<FlatPlace> place_flat(std::span<const FlatBox> boxes, const FlatFrame &frame) {
    std::vector<size_t> parent(boxes.size()), order(boxes.size());
    std::iota(parent.begin(), parent.end(), size_t{0});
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
    std::vector<FlatBox> whole(boxes.begin(), boxes.end());
    for (size_t i = 0; i < boxes.size(); ++i) {
        join(whole[root_of(parent, i)], boxes[i]);
    }
    std::vector<FlatPlace> placed(boxes.size());
    for (size_t i = 0; i < boxes.size(); ++i) {
        const size_t root = root_of(parent, i);
        const FlatBox &element = whole[root];
        placed[i] = {anchor_of(element, frame),
                     covers_width(element, frame) && covers_height(element, frame)};
    }
    return placed;
}
} // namespace bridge

float gs_2d_squeeze(float aspect_scale) {
    // 16 by 9 over 4 by 3, the widest view scale the guest 2D is laid out for.
    constexpr float kKept = 4.0f / 3.0f;
    // A mode such as 1366 by 768 is a 16 by 9 screen that is a hair wider.
    constexpr float kSameShape = 1.005f;
    return aspect_scale > kKept * kSameShape ? kKept / aspect_scale : 1.0f;
}
} // namespace dfs::renderer
