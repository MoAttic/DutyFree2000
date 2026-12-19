// SPDX-License-Identifier: GPL-3.0-or-later
// The native UI overlay as the presentation layer sees it: ordered runs of textured quads in a
// design space. A GPU device uploads each texture once under its key and draws triangles, so a menu
// or the frame counter never composes pixels on the CPU. Pure code, no SDL or GL, so every platform
// and the tests share it.
#pragma once
#include "sys_public.h"
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace dfs::sys {
// Position and size are in the design space of the frame. Source coordinates are normalized to the
// texture.
struct OverlayQuad {
    float x = 0, y = 0, width = 0, height = 0;
    float u0 = 0, v0 = 0, u1 = 0, v1 = 0;
    float color[4] = {1, 1, 1, 1};
};

// Quads drawn in order with one texture and blend. Key 0 draws untextured with the vertex color
// alone.
struct OverlayRun {
    uint64_t key = 0;
    Size texture_size{};
    // 0xAABBGGRR texels, row 0 on top. Read only when a device has not seen the key. The owner
    // keeps them alive until the frame is presented.
    const uint32_t *texels = nullptr;
    bool linear = false;
    std::vector<OverlayQuad> quads;
};

struct OverlayFrame {
    Size design{}; // the space the quads are placed in
    std::vector<OverlayRun> runs;
    bool empty() const {
        return runs.empty();
    }
};

struct OverlayVertex {
    float x, y, u, v;
    float r, g, b, a;
};

class OverlayDevice {
  public:
    virtual ~OverlayDevice() = default;
    virtual bool has(uint64_t key) const = 0;
    virtual bool upload(uint64_t key, Size size, const uint32_t *texels, bool linear) = 0;
    // Three vertices per triangle, alpha blended. Positions are in output pixels from the top left.
    virtual void draw(uint64_t key, std::span<const OverlayVertex> vertices) = 0;
};

// Maps the design space of a frame onto a placed area of the output and hands each run to the
// device. Textures upload the first time their key is seen and are cached by the device after that.
class OverlayPainter {
  public:
    explicit OverlayPainter(OverlayDevice &device) : device_(device) {}
    // Returns how many runs were drawn. A run whose texture cannot upload is skipped.
    size_t draw(const OverlayFrame &frame, Rect target) {
        if (frame.design.w <= 0 || frame.design.h <= 0 || target.w <= 0 || target.h <= 0)
            return 0;
        const float sx = float(target.w) / float(frame.design.w),
                    sy = float(target.h) / float(frame.design.h);
        size_t drawn = 0;
        for (const auto &run : frame.runs) {
            if (run.quads.empty())
                continue;
            if (run.key != 0 && !device_.has(run.key) &&
                (!run.texels || !device_.upload(run.key, run.texture_size, run.texels, run.linear)))
                continue;
            vertices_.clear();
            for (const auto &q : run.quads) {
                const float x0 = float(target.x) + q.x * sx, y0 = float(target.y) + q.y * sy;
                const float x1 = x0 + q.width * sx, y1 = y0 + q.height * sy;
                const OverlayVertex a{x0,         y0,         q.u0,       q.v0,
                                      q.color[0], q.color[1], q.color[2], q.color[3]};
                const OverlayVertex b{x1,         y0,         q.u1,       q.v0,
                                      q.color[0], q.color[1], q.color[2], q.color[3]};
                const OverlayVertex c{x1,         y1,         q.u1,       q.v1,
                                      q.color[0], q.color[1], q.color[2], q.color[3]};
                const OverlayVertex d{x0,         y1,         q.u0,       q.v1,
                                      q.color[0], q.color[1], q.color[2], q.color[3]};
                vertices_.insert(vertices_.end(), {a, b, c, a, c, d});
            }
            device_.draw(run.key, vertices_);
            ++drawn;
        }
        return drawn;
    }

  private:
    OverlayDevice &device_;
    std::vector<OverlayVertex> vertices_;
};
} // namespace dfs::sys
