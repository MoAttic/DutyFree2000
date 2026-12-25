// SPDX-License-Identifier: GPL-3.0-or-later
/** The one host display seam. SDL and Android each implement it. */
#pragma once
#include "sys_frame.h"
#include "sys_gpu.h"
#include "sys_overlay.h"
#include "sys_public.h"
#include <functional>
#include <memory>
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
/** Replaces the presenter of the process with another, so a test can run the present loop without
 *  a window. Null puts the host presenter back. */
inline void install_presenter(Presenter *replacement) {
    replacement_presenter() = replacement;
}

/** The device a presenter thread drives. It is made, used and destroyed on that thread only. */
class PresentDevice {
  public:
    PresentDevice() = default;
    PresentDevice(const PresentDevice &) = delete;
    PresentDevice &operator=(const PresentDevice &) = delete;
    virtual ~PresentDevice() = default;
    /** The table that drives the device. */
    virtual const MoTechGpuApi &api() = 0;
    /** Shows a display in an output. */
    virtual void show(const GpuDisplay &display, Size output, Presentation placement,
                      const OverlayFrame *overlay) {
        gpu_show(api(), display, output, placement, overlay);
    }
};

/** A thread that owns the device. It replays the queued lists on every wake and shows the newest
 *  display it was handed. A producer only copies its frame into a slot, so a slow or blocked show
 *  never stalls it, and a frame nobody got to is replaced by the next one. A device failure after
 *  the start ends the process with the words of the device. */
class PresenterThread {
  public:
    /** Makes the device, on the presenter thread. */
    using Open = std::function<std::unique_ptr<PresentDevice>()>;
    /** Starts the thread and waits until the device is open. Rethrows what open threw. */
    explicit PresenterThread(Open open);
    PresenterThread(const PresenterThread &) = delete;
    PresenterThread &operator=(const PresenterThread &) = delete;
    /** Stops the thread. */
    ~PresenterThread();
    /** Hands over a frame and returns at once. The overlay quads are copied. */
    void submit(const GpuDisplay &display, Size output, Presentation placement,
                const OverlayFrame *overlay);
    /** Wakes the thread after a list was queued. Any thread. */
    void wake();
    /** Runs a call on the presenter thread between two frames and waits for it. */
    void call(const std::function<void()> &work);
    /** Finishes the frame at hand, destroys the device and joins. Later frames are dropped. */
    void stop();
    /** Counts the displays shown. */
    uint64_t shown() const;
    /** GPU time of the last finished show, none while the device has none. */
    std::optional<uint64_t> gpu_ns() const;
    /** A copy of the timing ring. */
    FrameRing frames() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace dfs::sys
