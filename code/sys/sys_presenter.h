// SPDX-License-Identifier: GPL-3.0-or-later
/** The one host display seam. SDL and Android each implement it. */
#pragma once
#include "sys_frame.h"
#include "sys_backdrop.h"
#include "sys_gpu.h"
#include "sys_overlay.h"
#include "sys_public.h"
#include "sys_report.h"
#include <atomic>
#include <csignal>
#include <cstdio>
#include <functional>
#include <memory>
#include <optional>
#include <string>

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
    /** Displays swapped onto the screen since the presenter opened. A handed over display that a
     *  newer one replaced before its swap is not counted. */
    virtual uint64_t presented() const = 0;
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
        gpu_show(api(), display, output, placement, overlay, &backdrop_);
    }
    /** Returns once the device has done the frame it showed last. The presenter thread calls it
     *  after every show and only then takes the next frame, so no frame waits in the driver behind
     *  the one on its way to the screen. */
    virtual void finish() = 0;

  protected:
    BackdropCache backdrop_; /**< What the device holds for the menu backdrop. */
};

/** Set by the signal of a status report and taken at a safe boundary. */
inline std::atomic<bool> g_report_requested{false};
static_assert(std::atomic<bool>::is_always_lock_free, "a signal handler sets the report flag");

/** Takes a pending status report request. The caller writes the report on its own thread. */
inline bool take_report_request() {
    return g_report_requested.exchange(false, std::memory_order_acq_rel);
}

#ifdef SIGUSR1
/** The whole handler of the report signal. It runs in signal context, so it only sets a flag. */
extern "C" inline void on_report_signal(int) {
    g_report_requested.store(true, std::memory_order_release);
}

/** Makes SIGUSR1 ask for a status report. Calls it interrupts start again. False when the host
 *  refuses the handler, after telling so. */
[[nodiscard]] inline bool install_report_signal() {
    struct sigaction action{};
    action.sa_handler = on_report_signal;
    action.sa_flags = SA_RESTART;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGUSR1, &action, nullptr) != 0) {
        dfs_write_text(stderr, "Cannot handle SIGUSR1\n");
        return false;
    }
    return true;
}
#endif

/** Keeps the report signal off the calling thread and off the threads it starts later, so it never
 *  interrupts a driver call. */
inline void block_report_signal() {
#ifdef SIGUSR1
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGUSR1);
    (void)pthread_sigmask(SIG_BLOCK, &signals, nullptr);
#endif
}

/** The log line of a frame that came late, with the count of late frames so far. A frame without a
 *  GPU time says unavailable. */
std::string present_spike_line(const FrameRecord &record, uint64_t spikes);

/** What the startup line tells about the GL context of the window. A string the driver does not
 *  give is null. */
struct GlContextReport {
    MoTechGlProfile profile = MOTECH_GL_CORE_33;
    const char *version = nullptr;
    const char *renderer = nullptr;
    const char *vendor = nullptr;
    bool gpu_timer = false;
};
/** The startup log line of the GL context. */
std::string gl_context_line(const GlContextReport &report);
/** Says whether a device has timer queries. A device that has them but no result yet does. */
bool gpu_timer_available(const MoTechGpuApi &device);
/** Opens the context of a desktop with the first profile that works and returns it, none when no
 *  profile does. Desktop OpenGL 3.3 comes first, since timer queries are part of it, while OpenGL
 *  ES 3.0 has them only where the driver has GL_EXT_disjoint_timer_query. */
std::optional<MoTechGlProfile>
open_desktop_profile(const std::function<bool(MoTechGlProfile)> &open);

/** A thread that owns the device. It replays the queued lists on every wake and shows the newest
 *  display it was handed, before any list queued after that hand over. A display no list has drawn
 *  is not shown, so the last picture stays instead of a black one.
 *
 *  A producer only copies its frame into a slot, so a slow or blocked show never stalls it, and a
 *  frame nobody got to is replaced by the next one. The thread waits for the device to finish each
 *  show before it takes the slot again, so the frame it takes is the newest one. A device failure
 * after the start ends the process with the words of the device. */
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
