// SPDX-License-Identifier: GPL-3.0-or-later
/** The display of a run without a window. It replays every list on the software device of MoTech,
 * so the guest reads real pixels back, and it checks every show. The picture itself is computed
 * only when something reads it. */
#pragma once
#include "sys_backdrop.h"
#include "sys_presenter.h"
#include <memory>

namespace dfs::sys {
/** The presenter over one software device. It reports no input. */
class HeadlessPresenter final : public Presenter {
  public:
    /** Creates the device, failing fast when memory is out. */
    HeadlessPresenter();
    /** Replays the queued lists and shows the display in an output of its own size. */
    NativeInput present(const GpuDisplay &display, Presentation placement,
                        const OverlayFrame *overlay) override;
    /** Each display is shown inside its present, so every moment is a turn. */
    uint64_t await_turn(uint64_t) override {
        return monotonic_ns();
    }
    /** The size of the last display, zero before the first. */
    Size output() const override {
        return output_;
    }
    /** A show without a window costs nothing the telemetry should count. */
    uint64_t last_present_ns() const override {
        return 0;
    }
    /** The software device has no timer. */
    std::optional<uint64_t> last_gpu_ns() const override {
        return std::nullopt;
    }
    /** The device the lists replay on. */
    const MoTechGpuApi &device() const {
        return *motech_gpu_soft_api(soft_.get());
    }
    /** How many displays were shown. */
    uint64_t presented() const override {
        return presents_;
    }

  private:
    BackdropCache backdrop_;
    std::unique_ptr<MoTechGpuSoft, void (*)(MoTechGpuSoft *)> soft_;
    Size output_{0, 0};
    uint64_t presents_ = 0;
};
} // namespace dfs::sys
