// SPDX-License-Identifier: GPL-3.0-or-later
/** The software overlay and the headless presenter. The canvas rasterizes the same quads the GPU
 *  devices draw into a 0xAABBGGRR framebuffer, and the presenter wraps the soft GPU device for the
 *  headless run. A GPU host never uses either. */
#pragma once
#include "sys_gpu_soft.h"
#include "sys_overlay.h"
#include "sys_presenter.h"
#include "sys_public.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace dfs::sys {

/** The largest value of one color channel or of alpha, as a byte. */
inline constexpr uint32_t kChannelMax = 255u;
/** The same largest channel value as a float, for scaling a 0 to 1 vertex color. */
inline constexpr float kChannelMaxFloat = 255.0f;
/** The bit offset of the green channel in a packed pixel. */
inline constexpr uint32_t kGreenShiftBits = 8u;
/** The bit offset of the blue channel in a packed pixel. */
inline constexpr uint32_t kBlueShiftBits = 16u;
/** The bit offset of the alpha channel in a packed pixel. */
inline constexpr uint32_t kAlphaShiftBits = 24u;
/** The alpha bits of a packed pixel when it is fully opaque. */
inline constexpr uint32_t kOpaqueAlphaMask = 0xff000000u;
/** The brightness percent that leaves a pixel unchanged. */
inline constexpr int kFullBrightnessPercent = 100;

/** A quad placed in output pixels: the float edges it was placed at and the clipped pixel span. */
struct PlacedQuad {
    float fx0, fy0, fx1, fy1;
    int x0, y0, x1, y1;
};
/** The vertex color of a quad as four channels of 0 to 255. */
struct Tint {
    uint32_t r, g, b, a;
};

/** Rasterizes overlay quads into a framebuffer it borrows from the caller. */
struct SoftCanvas {
    uint32_t *pixels = nullptr;
    Size size{};

    /** Points the canvas at a framebuffer of the given size. The caller keeps it alive. */
    void bind(uint32_t *buffer, Size s) {
        pixels = buffer;
        size = s;
    }

    /** Blends one source pixel over a destination pixel with straight alpha. */
    static uint32_t blend_pixel(uint32_t dst, uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
        if (a == 0) {
            return dst;
        }
        if (a >= kChannelMax) {
            return kOpaqueAlphaMask | (b << kBlueShiftBits) | (g << kGreenShiftBits) | r;
        }
        const uint32_t inv = kChannelMax - a;
        const uint32_t dr = dst & kChannelMax;
        const uint32_t dg = (dst >> kGreenShiftBits) & kChannelMax;
        const uint32_t db = (dst >> kBlueShiftBits) & kChannelMax;
        const uint32_t or_ = (r * a + dr * inv) / kChannelMax;
        const uint32_t og = (g * a + dg * inv) / kChannelMax;
        const uint32_t ob = (b * a + db * inv) / kChannelMax;
        return kOpaqueAlphaMask | (ob << kBlueShiftBits) | (og << kGreenShiftBits) | or_;
    }

    /** Draws the frame with the design space placed over the whole bound buffer. Textured quads
     *  sample nearest and are tinted by the vertex color, and text reads its distance field.
     * Returns the number of quads that reached a pixel row. */
    size_t draw_overlay(const OverlayFrame &frame) {
        if (!pixels || size.w <= 0 || size.h <= 0 || frame.design.w <= 0 || frame.design.h <= 0) {
            return 0;
        }
        const float sx = float(size.w) / float(frame.design.w),
                    sy = float(size.h) / float(frame.design.h);
        size_t drawn = 0;
        for (const auto &run : frame.runs) {
            drawn += draw_run(run, sx, sy);
        }
        return drawn;
    }

    /** Turns a vertex color channel in 0 to 1 into a byte, clamped. */
    static uint32_t tint(float channel) {
        return uint32_t(std::lround(std::clamp(channel, 0.0f, 1.0f) * kChannelMaxFloat));
    }

    /** Scales every pixel by a brightness percent, leaving alpha alone. */
    static void apply_brightness(uint32_t *buffer, size_t count, int brightness) {
        if (!buffer || brightness >= kFullBrightnessPercent) {
            return;
        }
        const uint32_t scale = uint32_t(std::clamp(brightness, 0, kFullBrightnessPercent));
        constexpr uint32_t percent = uint32_t(kFullBrightnessPercent);
        for (size_t i = 0; i < count; ++i) {
            const uint32_t px = buffer[i];
            const uint32_t r = (px & kChannelMax) * scale / percent;
            const uint32_t g = ((px >> kGreenShiftBits) & kChannelMax) * scale / percent;
            const uint32_t b = ((px >> kBlueShiftBits) & kChannelMax) * scale / percent;
            buffer[i] =
                (px & kOpaqueAlphaMask) | (b << kBlueShiftBits) | (g << kGreenShiftBits) | r;
        }
    }

    /** Scales every pixel by a shader brightness factor of 0 to 255, leaving alpha alone. */
    static void apply_brightness_byte(uint32_t *buffer, size_t count, uint8_t factor) {
        if (!buffer || factor == kChannelMax) {
            return;
        }
        for (size_t i = 0; i < count; ++i) {
            const uint32_t px = buffer[i];
            const uint32_t r = (px & kChannelMax) * factor / kChannelMax;
            const uint32_t g = ((px >> kGreenShiftBits) & kChannelMax) * factor / kChannelMax;
            const uint32_t b = ((px >> kBlueShiftBits) & kChannelMax) * factor / kChannelMax;
            buffer[i] =
                (px & kOpaqueAlphaMask) | (b << kBlueShiftBits) | (g << kGreenShiftBits) | r;
        }
    }

  private:
    /** Places a quad in output pixels and returns false when it covers no pixel. */
    bool place(const OverlayQuad &q, float sx, float sy, PlacedQuad &out) const {
        out.fx0 = q.x * sx, out.fy0 = q.y * sy;
        out.fx1 = (q.x + q.width) * sx, out.fy1 = (q.y + q.height) * sy;
        if (!(out.fx1 > out.fx0) || !(out.fy1 > out.fy0)) {
            return false;
        }
        out.x0 = std::max(0, int(std::lround(out.fx0)));
        out.y0 = std::max(0, int(std::lround(out.fy0)));
        out.x1 = std::min(size.w, int(std::lround(out.fx1)));
        out.y1 = std::min(size.h, int(std::lround(out.fy1)));
        return out.x0 < out.x1 && out.y0 < out.y1;
    }

    /** Draws the quads of one run and returns how many reached a pixel row. */
    size_t draw_run(const OverlayRun &run, float sx, float sy) {
        const bool textured = run.key != 0;
        if (textured && (!run.texels || run.texture_size.w <= 0 || run.texture_size.h <= 0)) {
            return 0;
        }
        size_t drawn = 0;
        for (const auto &q : run.quads) {
            PlacedQuad placed{};
            if (!place(q, sx, sy, placed)) {
                continue;
            }
            ++drawn;
            const Tint color{tint(q.color[0]), tint(q.color[1]), tint(q.color[2]),
                             tint(q.color[kAlphaChannel])};
            for (int y = placed.y0; y < placed.y1; ++y) {
                draw_row(run, q, placed, y, color);
            }
        }
        return drawn;
    }

    /** Draws one pixel row of a quad, sampling the run texture when it has one. */
    void draw_row(const OverlayRun &run, const OverlayQuad &q, const PlacedQuad &p, int y,
                  const Tint &color) {
        uint32_t *out = pixels + size_t(y) * size_t(size.w);
        const bool textured = run.key != 0;
        int ty = 0;
        if (textured) {
            const float v = q.v0 + (q.v1 - q.v0) * ((float(y) + 0.5f - p.fy0) / (p.fy1 - p.fy0));
            ty = std::clamp(int(v * float(run.texture_size.h)), 0, run.texture_size.h - 1);
        }
        for (int x = p.x0; x < p.x1; ++x) {
            Tint px = color;
            if (run.field_spread > 0.0f) {
                px = field_tint(run, q, p, {x, y}, color);
            } else if (textured) {
                px = texel_tint(run, q, p, {x, ty}, color);
            }
            out[x] = blend_pixel(out[x], px.r, px.g, px.b, px.a);
        }
    }

    /** The distance of a texel from 0 to 255. A column or row outside the texture reads its edge.
     */
    static float distance_at(const OverlayRun &run, int x, int y) {
        const int tx = std::clamp(x, 0, run.texture_size.w - 1);
        const int ty = std::clamp(y, 0, run.texture_size.h - 1);
        return float(run.texels[size_t(ty) * size_t(run.texture_size.w) + size_t(tx)] >>
                     kAlphaShiftBits);
    }

    /** Covers an output pixel by the distance field of the run, as the overlay shader does. */
    static Tint field_tint(const OverlayRun &run, const OverlayQuad &q, const PlacedQuad &p,
                           Size at, const Tint &color) {
        constexpr float half = 0.5f, edge = 128.0f;
        const float texels_w = (q.u1 - q.u0) * float(run.texture_size.w);
        const float texels_h = (q.v1 - q.v0) * float(run.texture_size.h);
        const float step_x = texels_w / (p.fx1 - p.fx0), step_y = texels_h / (p.fy1 - p.fy0);
        const float x =
            q.u0 * float(run.texture_size.w) + (float(at.w) + half - p.fx0) * step_x - half;
        const float y =
            q.v0 * float(run.texture_size.h) + (float(at.h) + half - p.fy0) * step_y - half;
        const float left = std::floor(x), top = std::floor(y);
        const int tx = int(left), ty = int(top);
        const auto row = [&](int line) {
            return std::lerp(distance_at(run, tx, line), distance_at(run, tx + 1, line), x - left);
        };
        const float distance = std::lerp(row(ty), row(ty + 1), y - top);
        const float range = 2.0f * run.field_spread / std::max(step_x, step_y);
        const float cover = std::clamp(
            (distance - edge) / kChannelMaxFloat * std::max(range, 1.0f) + half, 0.0f, 1.0f);
        return {color.r, color.g, color.b, uint32_t(std::lround(float(color.a) * cover))};
    }

    /** Samples the run texture at column x and row ty and tints the texel by the quad color. */
    static Tint texel_tint(const OverlayRun &run, const OverlayQuad &q, const PlacedQuad &p,
                           Size at, const Tint &color) {
        const float u = q.u0 + (q.u1 - q.u0) * ((float(at.w) + 0.5f - p.fx0) / (p.fx1 - p.fx0));
        const int tx = std::clamp(int(u * float(run.texture_size.w)), 0, run.texture_size.w - 1);
        const uint32_t px = run.texels[size_t(at.h) * size_t(run.texture_size.w) + size_t(tx)];
        return {(px & kChannelMax) * color.r / kChannelMax,
                ((px >> kGreenShiftBits) & kChannelMax) * color.g / kChannelMax,
                ((px >> kBlueShiftBits) & kChannelMax) * color.b / kChannelMax,
                (px >> kAlphaShiftBits) * color.a / kChannelMax};
    }
};

/** The headless presenter: it owns a soft GPU device, replays the queued lists on it and keeps the
 *  shown picture in memory with the overlay composited over it, so tests read the picture without
 *  a window. It reports no input. */
class SoftCanvasPresenter final : public Presenter {
  public:
    /** Sets the output size. Without it the first display names the size of the canvas. */
    void set_output(Size output) {
        output_ = output;
    }
    /** Replays the queued lists, shows the display and counts the present. */
    NativeInput present(const GpuDisplay &display, Presentation placement,
                        const OverlayFrame *overlay) override {
        if (output_.w <= 0 || output_.h <= 0) {
            // A display names the size, else the design space of the overlay does.
            output_ = display.target != kNoGpuName || !overlay
                          ? Size{display.source.w, display.source.h}
                          : overlay->design;
        }
        if (device_.output().w != output_.w || device_.output().h != output_.h) {
            device_.set_output(output_);
        }
        (void)gpu_service(device_);
        device_.show(display, fit_output(output_, placement.widescreen), placement, overlay);
        ++presents_;
        NativeInput input;
        input.output = output_;
        return input;
    }
    /** The size of the canvas, zero before the first present. */
    Size output() const override {
        return output_;
    }
    /** Software presents cost nothing the telemetry should count. */
    uint64_t last_present_ns() const override {
        return 0;
    }
    /** The soft device has no timer. */
    std::optional<uint64_t> last_gpu_ns() const override {
        return std::nullopt;
    }
    /** The last presented frame with brightness and overlay applied. */
    const std::vector<uint32_t> &frame() const {
        return device_.canvas();
    }
    /** The device the lists replay on, for tests that read its targets. */
    SoftGpuDevice &device() {
        return device_;
    }
    /** How many frames reached the canvas. */
    uint64_t presents() const {
        return presents_;
    }

  private:
    SoftGpuDevice device_;
    Size output_{0, 0};
    uint64_t presents_ = 0;
};

} // namespace dfs::sys
