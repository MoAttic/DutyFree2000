// SPDX-License-Identifier: GPL-3.0-or-later
/** The software GPU. It replays the same command lists the GL device does, on the CPU, and keeps
 *  targets and textures as vectors. It is the headless device, the frame timing harness device and
 *  the reference of the parity tests, and it is never chosen because a GL device failed. */
#pragma once
#include "sys_gpu.h"
#include <map>
#include <span>
#include <vector>

namespace dfs::sys {
/** A color target with an optional float depth plane of the same size. */
struct SoftSurface {
    Size size{};
    std::vector<uint32_t> color;
    std::vector<float> depth;
};
/** A texture of one or more mip levels, level zero first, 0xAABBGGRR texels. */
struct SoftTexture {
    Size size{};
    std::vector<std::vector<uint32_t>> levels;
};

/** Replays command lists into CPU memory and composes shows into a canvas of the output size. */
class SoftGpuDevice final : public GpuDevice {
  public:
    /** Runs one list in order and fails fast on an unknown name or a bad rectangle. */
    void replay(GpuCommandList &list) override;
    /** Composes the display into dest of the canvas with the overlay over it. */
    void show(const GpuDisplay &display, Rect dest, Presentation placement,
              const OverlayFrame *overlay) override;
    /** The soft device has no size limit beyond memory. */
    int max_size() const override;
    /** The soft device has no timer. */
    std::optional<uint64_t> last_gpu_ns() const override {
        return std::nullopt;
    }
    /** Sets the size of the canvas every show composes into. */
    void set_output(Size output);
    /** The size of the canvas, zero before set_output. */
    Size output() const {
        return output_;
    }
    /** The last shown picture, black borders and overlay included. */
    const std::vector<uint32_t> &canvas() const {
        return canvas_;
    }
    /** How many shows ran. */
    uint64_t shows() const {
        return shows_;
    }
    /** The size of a target, failing fast when the name is unknown. */
    Size target_size(GpuTarget target) const;
    /** The color pixels of a target, 0xAABBGGRR rows from the top. */
    std::span<const uint32_t> target_pixels(GpuTarget target) const;
    /** The depth plane of a target, empty when it has none. */
    std::span<const float> target_depth(GpuTarget target) const;

  private:
    /** Creates a target, failing fast on a name already held. */
    void create_target(const GpuCommand &c);
    /** Resizes a target and keeps the overlapping content. */
    void resize_target(const GpuCommand &c);
    /** Creates a texture and its mip levels. */
    void create_texture(const GpuCommand &c);
    /** Writes texels into a texture level. */
    void upload_texture(const GpuCommand &c);
    /** Writes guest pixels into a target by nearest resize. */
    void upload_target(const GpuCommand &c);
    /** Copies a target region into the top left of a texture. */
    void copy_to_texture(const GpuCommand &c);
    /** Copies a target region out for a waiting thread. */
    void read_back(const GpuCommand &c);
    /** Runs the clears and draws of one pass. */
    void run_pass(const GpuCommand &c, const std::vector<GpuVertex> &vertices);
    /** Fills the color and depth planes with the clear values a pass asks for. */
    static void clear_pass(const GpuPass &pass, SoftSurface &color, SoftSurface *depth);
    /** Finds a target or fails fast. */
    SoftSurface &surface(GpuTarget target);
    /** Finds a target for a reader or fails fast. */
    const SoftSurface &known_target(GpuTarget target) const;
    /** Finds a texture or fails fast. */
    SoftTexture &texture(GpuTexture name);
    /** Samples the display target into the placed area of the canvas. */
    void draw_display(const GpuDisplay &display, Rect dest, const Presentation &placement);
    /** Draws the overlay quads into the placed area of the canvas. */
    void compose_overlay(const OverlayFrame &frame, Rect dest);

    std::map<GpuTarget, SoftSurface> targets_;
    std::map<GpuTexture, SoftTexture> textures_;
    std::vector<uint32_t> canvas_;
    Size output_{};
    uint64_t shows_ = 0;
};
} // namespace dfs::sys
