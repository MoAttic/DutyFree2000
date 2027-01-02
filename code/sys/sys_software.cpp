// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_software.h"
#include <stdexcept>
#include <utility>

namespace dfs::sys {
/** Makes the device. */
SoftwareDevice::SoftwareDevice(Put put, uint32_t workers)
    : put_(std::move(put)), workers_(workers),
      soft_(motech_gpu_soft_create(), motech_gpu_soft_destroy) {
    if (!soft_) {
        throw std::runtime_error("No memory for the software renderer");
    }
    const MoTechWorkers table = workers_.table();
    if (motech_gpu_soft_set_workers(soft_.get(), &table) != MOTECH_OK) {
        throw std::runtime_error("The software renderer refuses its threads");
    }
}

/** Reads the table. */
const MoTechGpuApi &SoftwareDevice::api() {
    return *motech_gpu_soft_api(soft_.get());
}

/** The software device computes only the pixels a show captures, so the capture is the picture. */
MoTechGpuApi SoftwareDevice::capturing_table() {
    MoTechGpuApi table = api();
    table.self = this;
    table.show = [](void *self, const MoTechGpuShow *asked) {
        auto &device = *static_cast<SoftwareDevice *>(self);
        MoTechGpuShow with = *asked;
        with.capture = &device.capture_;
        return device.api().show(device.api().self, &with);
    };
    table.replay = [](void *self, const MoTechGpuList *list) {
        const MoTechGpuApi &soft = static_cast<SoftwareDevice *>(self)->api();
        return soft.replay(soft.self, list);
    };
    table.error = [](void *self) {
        const MoTechGpuApi &soft = static_cast<SoftwareDevice *>(self)->api();
        return soft.error(soft.self);
    };
    return table;
}

/** Draws, then hands the picture over. */
uint64_t SoftwareDevice::show(const GpuDisplay &display, Size output, Presentation placement,
                              const OverlayFrame *overlay) {
    if (output.w < 1 || output.h < 1) {
        return monotonic_ns();
    }
    const Size glass = turned_size(output, placement.turns);
    if (motech_gpu_soft_set_output(soft_.get(), glass.w, glass.h) != MOTECH_OK) {
        throw std::invalid_argument("The software renderer refuses the size of the output");
    }
    picture_.resize(size_t(glass.w) * size_t(glass.h));
    // A refused show throws below with the words of the device, so the capture has nothing to add.
    capture_ = {.target = MOTECH_GPU_NO_NAME,
                .rect = {0, 0, glass.w, glass.h},
                .pixels = picture_.data(),
                .pixel_count = picture_.size(),
                .done = [](void *, int) {},
                .user = nullptr};
    backdrop_.show(capturing_table(), display, output, placement, overlay);
    const uint64_t drawn = monotonic_ns();
    put_(picture_, glass);
    return drawn;
}
} // namespace dfs::sys
