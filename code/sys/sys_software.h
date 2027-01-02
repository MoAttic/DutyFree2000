// SPDX-License-Identifier: GPL-3.0-or-later
/** The present device of a host without a GPU. It draws every list and every show on the processor
 *  and hands the finished picture over as pixels. */
#pragma once
#include "sys_gpu.h"
#include "sys_presenter.h"
#include "sys_workers.h"
#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace dfs::sys {
/** The software device of MoTech with the whole output read back at every show. */
class SoftwareDevice final : public PresentDevice {
  public:
    /** Takes a finished picture, 0xAABBGGRR from the top row. The pixels are lent for the call. */
    using Put = std::function<void(std::span<const uint32_t> pixels, Size size)>;
    /** Makes the device and the threads that share its rows, failing fast when memory is out. The
     *  picture is the same on any number of them. */
    explicit SoftwareDevice(Put put, uint32_t workers = processor_workers());
    /** The table of the software device. */
    const MoTechGpuApi &api() override;
    /** Draws the display into the picture and hands it over. An output without pixels is skipped.
     *  Fails fast with the words of the device when it refuses the show. */
    uint64_t show(const GpuDisplay &display, Size output, Presentation placement,
                  const OverlayFrame *overlay) override;
    /** The picture is done when show returns. */
    void finish() override {}

  private:
    /** The table that adds the read of the picture to each show. */
    MoTechGpuApi capturing_table();

    Put put_;
    WorkerPool workers_;
    std::unique_ptr<MoTechGpuSoft, void (*)(MoTechGpuSoft *)> soft_;
    std::vector<uint32_t> picture_;
    MoTechGpuReadback capture_{};
};
} // namespace dfs::sys
