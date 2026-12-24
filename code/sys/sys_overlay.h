// SPDX-License-Identifier: GPL-3.0-or-later
/** The native UI overlay as the presentation layer sees it: ordered runs of textured quads in a
 *  design space. A GPU device uploads each texture once under its key and draws triangles, so a
 * menu or the frame counter never composes pixels on the CPU. Pure code, no SDL or GL, so every
 * platform and the tests share it. */
#pragma once
#include "sys_public.h"
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace dfs::sys {
/** How many channels a vertex color has: red, green, blue and alpha. */
inline constexpr int kColorChannels = 4;
/** The index of the alpha channel in a color. */
inline constexpr int kAlphaChannel = 3;

/** One textured rectangle. Position and size are in the design space of the frame. Source
 *  coordinates are normalized to the texture. */
struct OverlayQuad {
    float x = 0, y = 0, width = 0, height = 0;
    float u0 = 0, v0 = 0, u1 = 0, v1 = 0;
    float color[kColorChannels] = {1, 1, 1, 1};
};

/** Quads drawn in order with one texture and blend. Key 0 draws untextured with the vertex color
 *  alone. */
struct OverlayRun {
    uint64_t key = 0;
    Size texture_size{};
    /** 0xAABBGGRR texels, row 0 on top. Read only when a device has not seen the key. The owner
     *  keeps them alive until the frame is presented. */
    const uint32_t *texels = nullptr;
    bool linear = false;
    /** How many texels lie between a glyph edge and the end of its distance field, when the alpha
     *  is a distance and no coverage. Zero for a plain texture. */
    float field_spread = 0.0f;
    std::vector<OverlayQuad> quads;
};

/** Everything the overlay draws over one frame, in draw order. */
struct OverlayFrame {
    Size design{}; /**< The space the quads are placed in. */
    std::vector<OverlayRun> runs;
    /** Says whether the frame draws nothing. */
    bool empty() const {
        return runs.empty();
    }
};

/** One corner of a triangle as a device draws it. */
struct OverlayVertex {
    float x, y, u, v;
    float r, g, b, a;
};

/** The device end of the overlay: it owns textures by key and draws vertex lists. */
class OverlayDevice {
  public:
    virtual ~OverlayDevice() = default;
    /** Says whether the device already holds a texture for the key. */
    virtual bool has(uint64_t key) const = 0;
    /** Creates the texture for a key from 0xAABBGGRR texels and returns false when it cannot. */
    virtual bool upload(uint64_t key, Size size, const uint32_t *texels, bool linear) = 0;
    /** Draws alpha blended triangles, three vertices each, in output pixels from the top left. A
     *  spread above zero reads the texture alpha as a distance field. */
    virtual void draw(uint64_t key, float field_spread,
                      std::span<const OverlayVertex> vertices) = 0;
};

/** Maps the design space of a frame onto a placed area of the output and hands each run to the
 *  device. Textures upload the first time their key is seen and are cached by the device after
 *  that. */
class OverlayPainter {
  public:
    /** Binds the painter to the device it draws on. */
    explicit OverlayPainter(OverlayDevice &device) : device_(device) {}
    /** Draws every run into target and returns how many runs were drawn. A run whose texture cannot
     *  upload is skipped. */
    size_t draw(const OverlayFrame &frame, Rect target) {
        if (frame.design.w <= 0 || frame.design.h <= 0 || target.w <= 0 || target.h <= 0) {
            return 0;
        }
        const Scale scale{float(target.w) / float(frame.design.w),
                          float(target.h) / float(frame.design.h)};
        size_t drawn = 0;
        for (const auto &run : frame.runs) {
            if (draw_run(run, target, scale)) {
                ++drawn;
            }
        }
        return drawn;
    }

  private:
    /** Design space to output pixels, per axis. */
    struct Scale {
        float x, y;
    };
    /** Makes sure the device holds the run texture, and false when the run cannot draw. */
    bool texture_ready(const OverlayRun &run) {
        if (run.key == 0 || device_.has(run.key)) {
            return true;
        }
        return run.texels && device_.upload(run.key, run.texture_size, run.texels, run.linear);
    }
    /** Appends the two triangles of one quad placed in the target. */
    void append_quad(const OverlayQuad &q, Rect target, Scale scale) {
        const float x0 = float(target.x) + q.x * scale.x, y0 = float(target.y) + q.y * scale.y;
        const float x1 = x0 + q.width * scale.x, y1 = y0 + q.height * scale.y;
        const float alpha = q.color[kAlphaChannel];
        const OverlayVertex a{x0, y0, q.u0, q.v0, q.color[0], q.color[1], q.color[2], alpha};
        const OverlayVertex b{x1, y0, q.u1, q.v0, q.color[0], q.color[1], q.color[2], alpha};
        const OverlayVertex c{x1, y1, q.u1, q.v1, q.color[0], q.color[1], q.color[2], alpha};
        const OverlayVertex d{x0, y1, q.u0, q.v1, q.color[0], q.color[1], q.color[2], alpha};
        vertices_.insert(vertices_.end(), {a, b, c, a, c, d});
    }
    /** Draws one run and returns false when it was empty or its texture could not upload. */
    bool draw_run(const OverlayRun &run, Rect target, Scale scale) {
        if (run.quads.empty() || !texture_ready(run)) {
            return false;
        }
        vertices_.clear();
        for (const auto &q : run.quads) {
            append_quad(q, target, scale);
        }
        device_.draw(run.key, run.field_spread, vertices_);
        return true;
    }

    OverlayDevice &device_;
    std::vector<OverlayVertex> vertices_;
};
} // namespace dfs::sys
