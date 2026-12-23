// SPDX-License-Identifier: GPL-3.0-or-later
/** A recording device for the tests of the GS bridge. It keeps every list it replays with its
 *  vertices, which the plain recording fake drops, and probes the recorded triangles the way a
 *  rasterizer would: which pixel centers a draw covers, with no pixel stored. */
#pragma once
#include "sys/sys_gpu.h"
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

namespace dfs::test {
/** One draw of a recorded pass with the vertices it indexes. */
struct RecordedDraw {
    sys::GpuTarget target = sys::kNoGpuName;
    sys::GpuPipeline pipeline;
    std::vector<sys::GpuVertex> vertices;
};

/** Replays nothing and remembers every list and show. */
class RecordingGpu final : public sys::GpuDevice {
  public:
    std::vector<sys::GpuCommandList> lists;
    std::vector<sys::GpuDisplay> shows;

    /** Keeps the list and serves its readbacks with zeros. */
    void replay(sys::GpuCommandList &list) override {
        for (const auto &c : list.commands) {
            if (c.kind == sys::GpuCommand::Kind::Readback && c.readback) {
                const std::lock_guard lock(c.readback->lock);
                c.readback->pixels.assign(size_t(c.rect.w) * size_t(c.rect.h), 0);
                c.readback->done = true;
                c.readback->ready.notify_all();
            }
        }
        lists.push_back(list);
    }
    /** Keeps the display. */
    void show(const sys::GpuDisplay &display, sys::Rect, sys::Presentation,
              const sys::OverlayFrame *) override {
        shows.push_back(display);
    }
    /** A recording has no size limit worth testing. */
    int max_size() const override {
        return 16384;
    }
    /** A recording has no timer. */
    std::optional<uint64_t> last_gpu_ns() const override {
        return std::nullopt;
    }
    /** Forgets what was recorded. */
    void clear() {
        lists.clear();
        shows.clear();
    }
    /** Lists every pass draw in order with the vertices it indexes. */
    std::vector<RecordedDraw> draws() const {
        std::vector<RecordedDraw> out;
        for (const auto &list : lists) {
            for (const auto &c : list.commands) {
                if (c.kind != sys::GpuCommand::Kind::Pass) {
                    continue;
                }
                for (const auto &d : c.pass.draws) {
                    RecordedDraw recorded;
                    recorded.target = c.pass.color;
                    recorded.pipeline = d.pipeline;
                    recorded.vertices.assign(list.vertices.begin() + d.first_vertex,
                                             list.vertices.begin() + d.first_vertex +
                                                 d.vertex_count);
                    out.push_back(std::move(recorded));
                }
            }
        }
        return out;
    }
};

/** Where a vertex lands in a target of w by h pixels, and its depth in 0 to 1. */
struct Screen {
    double x, y, depth;
};

/** Places a vertex of a draw in target pixels. A clip vertex divides by w first. */
inline Screen to_screen(const sys::GpuVertex &v, sys::GpuSpace space, int w, int h) {
    if (space == sys::GpuSpace::Target) {
        return {double(v.x), double(v.y), double(v.z)};
    }
    const double iw = 1.0 / double(v.w);
    return {(double(v.x) * iw * 0.5 + 0.5) * w, (0.5 - double(v.y) * iw * 0.5) * h,
            double(v.z) * iw};
}

/** Says whether the center of pixel px, py lies inside a triangle of the draw and, for clip space,
 *  inside the depth range of the clip volume. */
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
        if (w0 < 0 || w1 < 0 || w2 < 0) {
            continue;
        }
        const double depth = w0 * a.depth + w1 * b.depth + w2 * c.depth;
        if (draw.pipeline.space == sys::GpuSpace::Clip && (depth < 0.0 || depth > 1.0)) {
            continue;
        }
        return true;
    }
    return false;
}

/** Says whether any draw covers the pixel center. */
inline bool any_covers(const std::vector<RecordedDraw> &draws, int w, int h, int px, int py) {
    for (const auto &d : draws) {
        if (covers(d, w, h, px, py)) {
            return true;
        }
    }
    return false;
}

/** Hashes the bytes of every recorded vertex, so two scenes compare equal or not. */
inline uint32_t hash_draws(const std::vector<RecordedDraw> &draws) {
    uint32_t hash = 2166136261u;
    for (const auto &d : draws) {
        const auto *bytes = reinterpret_cast<const uint8_t *>(d.vertices.data());
        for (size_t i = 0; i < d.vertices.size() * sizeof(sys::GpuVertex); ++i) {
            hash = (hash ^ bytes[i]) * 16777619u;
        }
    }
    return hash;
}
} // namespace dfs::test
