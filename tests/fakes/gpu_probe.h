// SPDX-License-Identifier: GPL-3.0-or-later
/** Probes recorded triangles the way a rasterizer would: which pixel centers a draw covers, with no
 *  pixel stored. */
#pragma once
#include "fake_gpu.h"
#include <cmath>
#include <cstdint>
#include <vector>

namespace dfs::test {
/** Where a vertex lands in a target of w by h pixels, and z over w for the depth range. */
struct Screen {
    double x, y, z;
};

/** Places a vertex of a draw in target pixels. A clip vertex divides by w first. */
inline Screen to_screen(const MoTechGpuVertex &v, uint32_t space, int w, int h) {
    if (space == MOTECH_GPU_SPACE_TARGET) {
        return {double(v.x), double(v.y), double(v.z)};
    }
    const double iw = 1.0 / double(v.w);
    return {(double(v.x) * iw * 0.5 + 0.5) * w, (0.5 - double(v.y) * iw * 0.5) * h,
            double(v.z) * iw};
}

/** Says whether the center of pixel px, py lies inside a triangle of the draw and inside the depth
 *  range. */
inline bool covers(const RecordedDraw &draw, int w, int h, int px, int py) {
    const double cx = px + 0.5, cy = py + 0.5;
    for (size_t i = 0; i + 2 < draw.vertices.size(); i += 3) {
        const Screen a = to_screen(draw.vertices[i], draw.pipeline.space, w, h);
        const Screen b = to_screen(draw.vertices[i + 1], draw.pipeline.space, w, h);
        const Screen c = to_screen(draw.vertices[i + 2], draw.pipeline.space, w, h);
        const double area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
        if (area == 0 || !std::isfinite(area)) {
            continue;
        }
        const double w0 = ((b.x - cx) * (c.y - cy) - (c.x - cx) * (b.y - cy)) / area;
        const double w1 = ((c.x - cx) * (a.y - cy) - (a.x - cx) * (c.y - cy)) / area;
        const double w2 = 1.0 - w0 - w1;
        const double z = w0 * a.z + w1 * b.z + w2 * c.z;
        if (w0 >= 0 && w1 >= 0 && w2 >= 0 && z >= 0.0 && z <= 1.0) {
            return true;
        }
    }
    return false;
}

/** Says whether any draw covers the pixel center. */
inline bool any_covers(const std::vector<RecordedDraw> &draws, int w, int h, int px, int py) {
    for (const RecordedDraw &d : draws) {
        if (covers(d, w, h, px, py)) {
            return true;
        }
    }
    return false;
}

/** Hashes the bytes of every recorded vertex, so two scenes compare equal or not. */
inline uint32_t hash_draws(const std::vector<RecordedDraw> &draws) {
    uint32_t hash = 2166136261u;
    for (const RecordedDraw &d : draws) {
        const auto *bytes = reinterpret_cast<const uint8_t *>(d.vertices.data());
        for (size_t i = 0; i < d.vertices.size() * sizeof(MoTechGpuVertex); ++i) {
            hash = (hash ^ bytes[i]) * 16777619u;
        }
    }
    return hash;
}
} // namespace dfs::test
