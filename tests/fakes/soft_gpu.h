// SPDX-License-Identifier: GPL-3.0-or-later
/** The software device of MoTech for tests that need pixels. No window and no GL. */
#pragma once
#include "sys/sys_backdrop.h"
#include "sys/sys_gpu.h"
#include "sys/sys_overlay.h"
#include <memory>
#include <new>
#include <stdexcept>
#include <vector>

namespace dfs::test {
/** Owns one software device. */
class SoftGpu {
  public:
    SoftGpu() : soft_(motech_gpu_soft_create(), motech_gpu_soft_destroy) {
        if (!soft_) {
            throw std::bad_alloc();
        }
    }
    /** The table that drives the device. */
    const MoTechGpuApi &api() const {
        return *motech_gpu_soft_api(soft_.get());
    }
    /** Shows a display in an output and returns a rectangle of the output, 0xAABBGGRR. */
    std::vector<uint32_t> show(const sys::GpuDisplay &display, sys::Size output, sys::Rect part,
                               sys::Presentation placement = {},
                               const sys::OverlayFrame *overlay = nullptr) {
        if (motech_gpu_soft_set_output(soft_.get(), output.w, output.h) != MOTECH_OK) {
            throw std::invalid_argument("The output has no size");
        }
        std::vector<uint32_t> pixels(size_t(part.w) * size_t(part.h));
        int status = MOTECH_ERR_IO;
        capture_ = {MOTECH_GPU_NO_NAME,
                    sys::gpu_rect(part),
                    pixels.data(),
                    pixels.size(),
                    [](void *user, int got) { *static_cast<int *>(user) = got; },
                    &status};
        // The game asks for no capture, so this table adds one on the way to the device.
        MoTechGpuApi capturing = api();
        capturing.self = this;
        capturing.show = [](void *self, const MoTechGpuShow *shown) {
            const auto &gpu = *static_cast<const SoftGpu *>(self);
            MoTechGpuShow with = *shown;
            with.capture = &gpu.capture_;
            return gpu.api().show(gpu.api().self, &with);
        };
        capturing.replay = [](void *self, const MoTechGpuList *list) {
            const auto &gpu = *static_cast<const SoftGpu *>(self);
            return gpu.api().replay(gpu.api().self, list);
        };
        capturing.error = [](void *self) {
            const auto &gpu = *static_cast<const SoftGpu *>(self);
            return gpu.api().error(gpu.api().self);
        };
        sys::gpu_show(capturing, display, output, placement, overlay, &backdrop_);
        if (status != MOTECH_OK) {
            throw std::runtime_error("The show was not captured");
        }
        return pixels;
    }
    /** Shows a display in an output and returns all of it. */
    std::vector<uint32_t> show(const sys::GpuDisplay &display, sys::Size output,
                               sys::Presentation placement = {},
                               const sys::OverlayFrame *overlay = nullptr) {
        return show(display, output, sys::Rect{0, 0, output.w, output.h}, placement, overlay);
    }

  private:
    std::unique_ptr<MoTechGpuSoft, void (*)(MoTechGpuSoft *)> soft_;
    MoTechGpuReadback capture_{};
    sys::BackdropCache backdrop_;
};
} // namespace dfs::test
