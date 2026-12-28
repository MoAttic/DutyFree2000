// SPDX-License-Identifier: GPL-3.0-or-later
// A target keeps the alpha of the last draw and never blends it. So the cursor is drawn twice: once
// in its colors, each times its cover, and once in white, which leaves the cover itself.
#include "r_cursor.h"
#include <algorithm>
#include <cmath>
#include <span>
#include <stdexcept>
#include <utility>

namespace dfs::renderer {
namespace {
/** The names of the targets and textures on the device, past those of the backdrop. */
constexpr uint32_t kPaintTarget = 0xFFFF0010u, kCanvasTarget = 0xFFFF0011u,
                   kSheetTarget = 0xFFFF0012u;
constexpr uint32_t kCanvasCopy = 0xFFFF0010u, kFirstArt = 0xFFFF0020u, kFirstGroup = 0xFFFF0030u;

constexpr int kSide = sys::kCursorSides.front();
constexpr int kSheetHigh = [] {
    int sum = 0;
    for (const int side : sys::kCursorSides) {
        sum += side;
    }
    return sum;
}();
/** The sheet holds the colors of both pictures and then their covers. */
constexpr int kColumns = 4, kCoverColumns = 2;
constexpr uint32_t kAllChannels = 0xFu, kByte = 255u;
constexpr uint32_t kGreenShift = 8u, kBlueShift = 16u, kAlphaShift = 24u;
constexpr uint32_t kOpaque = 0xFF000000u;

/** The blur of a texture: how far it reaches in texels, and its width. */
constexpr int kBlurReach = 4;
constexpr float kBlurWidth = 1.1f;

/** A blend of the fragment and the pixel below it. */
MoTechGpuBlend blend_of(MoTechGpuBlendFactor source, MoTechGpuBlendFactor destination) {
    return {1, MOTECH_GPU_BLEND_ADD, uint32_t(source), uint32_t(destination), 0.0f, 1.0f};
}

/** A draw without a texture, a depth test or a blend. */
MoTechGpuPipeline plain() {
    MoTechGpuPipeline p{};
    p.space = MOTECH_GPU_SPACE_CLIP;
    p.one = 1.0f;
    p.color_mask = kAllChannels;
    return p;
}

/** The same draw with a texture that repeats, times the vertex color. */
MoTechGpuPipeline textured(uint32_t texture) {
    MoTechGpuPipeline p = plain();
    p.textured = 1;
    p.sampler.texture = texture;
    p.sampler.linear = 1;
    p.sampler.wrap_u = p.sampler.wrap_v = MOTECH_GPU_WRAP_REPEAT;
    p.sampler.function = MOTECH_GPU_TEX_MODULATE;
    p.sampler.uv_scale = 1.0f;
    return p;
}

/** The pipeline of a layer of a model. */
MoTechGpuPipeline layer_pipeline(const PaintLayer &layer) {
    MoTechGpuPipeline p = layer.texture == PaintLayer::kPlain
                              ? plain()
                              : textured(kFirstArt + uint32_t(layer.texture));
    p.depth_test = 1;
    p.depth_compare = MOTECH_GPU_COMPARE_GREATER_EQUAL;
    switch (layer.blend) {
    case PaintBlend::Cover:
        p.depth_write = 1;
        break;
    case PaintBlend::Stain:
        p.sampler.alpha_from_texture = 1;
        [[fallthrough]];
    case PaintBlend::Over:
        p.blend =
            blend_of(MOTECH_GPU_FACTOR_SOURCE_ALPHA, MOTECH_GPU_FACTOR_ONE_MINUS_SOURCE_ALPHA);
        break;
    case PaintBlend::Add:
        p.blend = blend_of(MOTECH_GPU_FACTOR_ONE, MOTECH_GPU_FACTOR_ONE);
        break;
    }
    return p;
}

/** A rectangle of a target and the part of a texture it shows, both from 0 to 1 from the top left.
 */
struct Blit {
    float x, y, w, h;
    float s, t, sw, th;
};

/** The two triangles of a rectangle in one grey. */
std::vector<MoTechGpuVertex> corners_of(const Blit &blit, float level) {
    const auto at = [&](float across, float down) {
        MoTechGpuVertex v{};
        v.x = (blit.x + blit.w * across) * 2.0f - 1.0f;
        v.y = 1.0f - (blit.y + blit.h * down) * 2.0f;
        v.w = v.q = v.a = 1.0f;
        v.r = v.g = v.b = level;
        v.s = blit.s + blit.sw * across;
        v.t = blit.t + blit.th * down;
        return v;
    };
    return {at(0, 0), at(1, 0), at(1, 1), at(0, 0), at(1, 1), at(0, 1)};
}

/** Copies vertices in one grey, with their alpha. */
std::vector<MoTechGpuVertex> in_grey(std::vector<MoTechGpuVertex> vertices, float level) {
    for (MoTechGpuVertex &v : vertices) {
        v.r = v.g = v.b = level;
    }
    return vertices;
}

/** The draws of one pass. */
class Pass {
  public:
    /** Records into a list, which outlives it. */
    explicit Pass(sys::GpuList &list) : list_(list) {}
    /** Adds triangles, if there are any. */
    void add(const MoTechGpuPipeline &pipeline, std::span<const MoTechGpuVertex> vertices) {
        if (!vertices.empty()) {
            draws_.push_back(
                {pipeline, list_.add_vertices(vertices), static_cast<uint32_t>(vertices.size())});
        }
    }
    /** Records the pass. */
    void end(const MoTechGpuPassCommand &how) {
        list_.pass(how, draws_);
    }

  private:
    sys::GpuList &list_;
    std::vector<MoTechGpuDraw> draws_;
};

/** Records everything that draws one cursor sheet. */
class CursorRun {
  public:
    /** Draws a painting, which outlives it, with samples for each side of a pixel. */
    CursorRun(const CursorPainting &painting, int samples)
        : painting_(painting), side_(kSide * samples) {}

    /** The whole work up to the finished sheet. */
    sys::GpuList record() {
        list_.create_target(kPaintTarget, {side_, side_}, true);
        list_.create_target(kCanvasTarget, {side_, side_}, false);
        list_.create_target(kSheetTarget, {kColumns * kSide, kSheetHigh}, false);
        list_.create_texture(kCanvasCopy, {side_, side_}, 1);
        upload();
        for (size_t i = 0; i < painting_.groups.size(); ++i) {
            paint(painting_.groups[i], kFirstGroup + uint32_t(i));
        }
        for (int column = 0; column < kColumns; ++column) {
            compose(column % kCoverColumns == 1, column >= kCoverColumns);
            shrink(column);
        }
        return std::move(list_);
    }
    /** Drops everything the work made. */
    sys::GpuList clean_up() const {
        sys::GpuList list;
        for (const uint32_t target : {kPaintTarget, kCanvasTarget, kSheetTarget}) {
            list.destroy_target(target);
        }
        list.destroy_texture(kCanvasCopy);
        for (size_t i = 0; i < painting_.textures.size(); ++i) {
            list.destroy_texture(kFirstArt + uint32_t(i));
        }
        for (size_t i = 0; i < painting_.groups.size(); ++i) {
            list.destroy_texture(kFirstGroup + uint32_t(i));
        }
        return list;
    }

  private:
    /** Puts the textures on the device and softens those that ask for it. */
    void upload() {
        for (size_t i = 0; i < painting_.textures.size(); ++i) {
            const PaintTexture &from = painting_.textures[i];
            const uint32_t name = kFirstArt + uint32_t(i);
            const sys::Size size{from.image.width, from.image.height};
            list_.create_texture(name, size, 1);
            list_.upload_texture(name, 0, size, from.image.texels);
            if (from.soften) {
                soften(name, size, {1.0f / float(size.w), 0.0f});
                soften(name, size, {0.0f, 1.0f / float(size.h)});
            }
        }
    }
    /** A step from one texel to the next. */
    struct Step {
        float s, t;
    };
    /** Blurs a texture along one axis: the sum of its copies, each moved by whole texels. */
    void soften(uint32_t name, sys::Size size, Step step) {
        const auto weight = [](int texels) {
            const float far = float(texels) / kBlurWidth;
            return std::exp(-0.5f * far * far);
        };
        float sum = 0.0f;
        for (int i = -kBlurReach; i <= kBlurReach; ++i) {
            sum += weight(i);
        }
        const float wide = float(size.w) / float(side_), high = float(size.h) / float(side_);
        MoTechGpuPipeline adds = textured(name);
        adds.sampler.linear = 0;
        adds.blend = blend_of(MOTECH_GPU_FACTOR_ONE, MOTECH_GPU_FACTOR_ONE);
        Pass pass(list_);
        for (int i = -kBlurReach; i <= kBlurReach; ++i) {
            pass.add(adds,
                     corners_of({0, 0, wide, high, float(i) * step.s, float(i) * step.t, 1, 1},
                                weight(i) / sum));
        }
        MoTechGpuPassCommand how{};
        how.color = kCanvasTarget;
        how.clears_color = 1;
        how.clear_color = kOpaque;
        pass.end(how);
        list_.copy_target(kCanvasTarget, name, {0, 0, size.w, size.h});
    }
    /** Draws one side of the model and keeps it as a texture. */
    void paint(const PaintGroup &group, uint32_t name) {
        Pass pass(list_);
        for (const PaintLayer &layer : group.layers) {
            pass.add(layer_pipeline(layer), layer.vertices);
        }
        MoTechGpuPassCommand how{};
        how.color = how.depth = kPaintTarget;
        how.clears_color = how.clears_depth = 1;
        how.clear_color = painting_.ink | kOpaque;
        pass.end(how);
        list_.create_texture(name, {side_, side_}, 1);
        list_.copy_target(kPaintTarget, name, {0, 0, side_, side_});
    }
    /** Draws the whole cursor on the canvas, in its colors or as its cover. */
    void compose(bool over_button, bool cover) {
        Pass pass(list_);
        MoTechGpuPipeline over = plain();
        over.blend =
            blend_of(MOTECH_GPU_FACTOR_SOURCE_ALPHA, MOTECH_GPU_FACTOR_ONE_MINUS_SOURCE_ALPHA);
        const auto add_line = [&](const std::vector<MoTechGpuVertex> &line) {
            pass.add(over, cover ? in_grey(line, 1.0f) : line);
        };
        if (over_button) {
            add_line(painting_.halo);
        }
        for (size_t i = 0; i < painting_.groups.size(); ++i) {
            const float share = painting_.groups[i].cover;
            MoTechGpuPipeline laid = cover ? plain() : textured(kFirstGroup + uint32_t(i));
            laid.blend = blend_of(MOTECH_GPU_FACTOR_ONE, MOTECH_GPU_FACTOR_ONE_MINUS_CONSTANT);
            laid.blend.constant = share;
            laid.blend.source_scale = cover ? 1.0f : 1.0f / kPaintRange;
            laid.sampler.linear = 0;
            pass.add(laid, in_grey(painting_.body, share));
        }
        add_line(painting_.contour);
        if (over_button) {
            if (!cover) {
                MoTechGpuPipeline lifts = plain();
                lifts.blend = blend_of(MOTECH_GPU_FACTOR_DESTINATION_COLOR, MOTECH_GPU_FACTOR_ONE);
                pass.add(lifts, in_grey(painting_.body, painting_.lift));
            }
            add_line(painting_.rim);
        }
        MoTechGpuPassCommand how{};
        how.color = kCanvasTarget;
        how.clears_color = 1;
        how.clear_color = kOpaque;
        pass.end(how);
    }
    /** Draws a copy of the top left of the canvas onto a target. */
    void draw_copy(uint32_t target, const Blit &blit, bool linear) {
        MoTechGpuPipeline copies = textured(kCanvasCopy);
        copies.sampler.linear = linear ? 1 : 0;
        Pass pass(list_);
        pass.add(copies, corners_of(blit, 1.0f));
        MoTechGpuPassCommand how{};
        how.color = target;
        pass.end(how);
    }
    /** Halves the canvas until it has the smallest size, and puts every size of the sheet into a
     *  column of it. A pixel lies on the corner of four, so a linear read is their mean. */
    void shrink(int column) {
        const float whole = float(side_), wide = float(kColumns * kSide), high = float(kSheetHigh);
        int top = 0;
        for (int side = side_;; side /= 2) {
            const float part = float(side) / whole;
            list_.copy_target(kCanvasTarget, kCanvasCopy, {0, 0, side, side});
            if (side <= kSide) {
                draw_copy(kSheetTarget,
                          {float(column * kSide) / wide, float(top) / high, float(side) / wide,
                           float(side) / high, 0, 0, part, part},
                          false);
                top += side;
            }
            if (side == sys::kCursorSides.back()) {
                return;
            }
            draw_copy(kCanvasTarget, {0, 0, part / 2, part / 2, 0, 0, part, part}, true);
        }
    }

    const CursorPainting &painting_;
    int side_;
    sys::GpuList list_;
};

/** The texel of a color that was stored times its cover. A clear texel keeps the ink, so that a
 *  filter finds no other color beside the edge. */
uint32_t straight(uint32_t color, uint32_t cover, uint32_t ink) {
    const uint32_t alpha = cover & kByte;
    if (alpha == 0) {
        return ink;
    }
    uint32_t out = alpha << kAlphaShift;
    for (const uint32_t shift : {0u, kGreenShift, kBlueShift}) {
        const uint32_t value = ((color >> shift & kByte) * kByte + alpha / 2) / alpha;
        out |= std::min(value, kByte) << shift;
    }
    return out;
}
} // namespace

sys::MenuImage render_cursor(const CursorPainting &painting, int samples) {
    if (samples < 1 || kSide * samples > sys::gpu_surface_side()) {
        throw std::invalid_argument("The device cannot hold the canvas of a cursor");
    }
    CursorRun run(painting, samples);
    sys::gpu_enqueue(run.record());
    const std::vector<uint32_t> drawn =
        sys::gpu_readback(kSheetTarget, {0, 0, kColumns * kSide, kSheetHigh}, sys::GpuWait::Serve);
    sys::gpu_enqueue(run.clean_up());
    sys::MenuImage out{kCoverColumns * kSide, kSheetHigh, {}};
    out.texels.reserve(size_t(out.width) * size_t(out.height));
    for (int y = 0; y < out.height; ++y) {
        for (int x = 0; x < out.width; ++x) {
            const size_t at = size_t(y) * size_t(kColumns * kSide) + size_t(x);
            out.texels.push_back(straight(drawn[at], drawn[at + size_t(out.width)], painting.ink));
        }
    }
    return out;
}
} // namespace dfs::renderer
