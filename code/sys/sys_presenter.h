// SPDX-License-Identifier: GPL-3.0-or-later
/** The one host display seam. SDL, Android and the headless soft canvas each implement it. */
#pragma once
#include "sys_gpu.h"
#include "sys_overlay.h"
#include "sys_public.h"
#include <optional>

namespace dfs::sys {
/** One host display. It takes the display the GS names and an overlay, and reports output and
 *  input. */
class Presenter {
  public:
    virtual ~Presenter() = default;
    /** Replays the queued lists, shows one display placed by the presentation with the overlay over
     *  it, and returns what the host heard since the last frame. */
    virtual NativeInput present(const GpuDisplay &display, Presentation placement,
                                const OverlayFrame *overlay) = 0;
    /** The output in pixels, zero before the first frame. */
    virtual Size output() const = 0;
    /** Host time the display cost in the last present, for the telemetry. */
    virtual uint64_t last_present_ns() const = 0;
    /** GPU time of the last present, none when the device has no timer. */
    virtual std::optional<uint64_t> last_gpu_ns() const = 0;
};
/** The one presenter of the process. Fails fast before the host opened it. */
Presenter &presenter();
/** Holds the replacement presenter a test installed, null when the host presenter is in use. */
inline Presenter *&replacement_presenter() {
    static Presenter *replacement = nullptr;
    return replacement;
}
/** Replaces the presenter of the process with another, so a test can run the present loop against
 *  the soft canvas. Null puts the host presenter back. */
inline void install_presenter(Presenter *replacement) {
    replacement_presenter() = replacement;
}
} // namespace dfs::sys
