// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_headless.h"
#include <stdexcept>

namespace dfs::sys {
/** Creates the device. */
HeadlessPresenter::HeadlessPresenter() : soft_(motech_gpu_soft_create(), motech_gpu_soft_destroy) {
    if (!soft_) {
        throw std::runtime_error("No memory for the software GPU");
    }
}

/** Replays, sizes the output by the display and shows it. */
NativeInput HeadlessPresenter::present(const GpuDisplay &display, Presentation placement,
                                       const OverlayFrame *overlay) {
    (void)gpu_service(device());
    if (display.source.w != output_.w || display.source.h != output_.h) {
        output_ = {display.source.w, display.source.h};
        if (motech_gpu_soft_set_output(soft_.get(), output_.w, output_.h) != MOTECH_OK) {
            throw std::invalid_argument("The display has no size");
        }
    }
    gpu_show(device(), display, output_, placement, overlay, &backdrop_);
    ++presents_;
    NativeInput input;
    input.output = output_;
    return input;
}
} // namespace dfs::sys
