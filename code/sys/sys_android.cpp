// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_audio_lifecycle.h"
#include "sys_gpu.h"
#include "sys_gpu_gl.h"
#include "sys_overlay.h"
#include "sys_presenter.h"
#include "sys_public.h"
#include <aaudio/AAudio.h>
#include <android/log.h>
#include <android/native_window.h>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

namespace dfs::sys {
namespace {
/** Stereo output. */
constexpr int32_t kAudioChannels = 2;

/** The AAudio backend of the audio lifecycle. */
struct AndroidAudio {
    using Stream = AAudioStream;
    /** Opens and starts a low latency stereo stream that pulls from consume, null on failure. */
    static Stream *start(int rate, AudioPull *consume);
    /** Stops and closes a stream. */
    static void stop(Stream *stream) {
        AAudioStream_requestStop(stream);
        AAudioStream_close(stream);
    }
};

/** Hands the stream callback to the pull function and keeps the stream running. */
aaudio_data_callback_result_t pull_callback(AAudioStream *, void *context, void *bytes,
                                            int32_t count) {
    (*static_cast<AudioPull *>(context))(static_cast<int16_t *>(bytes), static_cast<size_t>(count));
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

/** Opens and starts a low latency stereo AAudio stream at a rate. */
AAudioStream *AndroidAudio::start(int rate, AudioPull *consume) {
    AAudioStreamBuilder *builder;
    if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK) {
        return nullptr;
    }
    AAudioStreamBuilder_setSampleRate(builder, rate);
    AAudioStreamBuilder_setChannelCount(builder, kAudioChannels);
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    // Close waits for callbacks. Never acquire the control mutex here.
    AAudioStreamBuilder_setDataCallback(builder, pull_callback, consume);
    AAudioStream *stream = nullptr;
    auto result = AAudioStreamBuilder_openStream(builder, &stream);
    AAudioStreamBuilder_delete(builder);
    if (result != AAUDIO_OK) {
        return nullptr;
    }
    if (AAudioStream_requestStart(stream) == AAUDIO_OK) {
        return stream;
    }
    stop(stream);
    return nullptr;
}

std::mutex audio_mutex;
AudioLifecycle<AndroidAudio> audio;

std::mutex surface_mutex;
std::condition_variable ready;
ANativeWindow *surface;
NativeInput input;
std::atomic<bool> paused_flag{false};
std::atomic<uint64_t> paused_ns{0};
std::filesystem::path prefs_dir;

/** The newest display the guest handed over, waiting for the presenter thread. */
struct PendingFrame {
    GpuDisplay display;
    Presentation presentation{};
    OverlayFrame overlay;
};
PendingFrame pending;
uint64_t pending_seq = 0;
bool presenter_started = false;
/** The GPU time of the last present in nanoseconds, and whether the device had a timer. */
std::atomic<uint64_t> gpu_ns{0};
std::atomic<bool> gpu_timer{false};

/** Says whether the window is missing or the activity paused, so presenting has to wait. The
 *  caller holds the surface lock. */
bool must_wait() {
    return surface == nullptr || paused_flag.load(std::memory_order_acquire);
}

/** Wakes the presenter thread after a list was queued. The lock closes the window between the
 *  presenter checking for work and going to sleep. */
void wake_presenter() {
    {
        const std::lock_guard lock(surface_mutex);
    }
    ready.notify_all();
}

/** What the presenter thread found to do after a wake. */
struct Work {
    ANativeWindow *window = nullptr;
    bool show = false;
    PendingFrame frame;
};

/** Moves the pending frame into local and leaves the pending overlay runs empty. The caller holds
 *  the surface lock. */
void take_pending(PendingFrame &local) {
    local.display = pending.display;
    local.presentation = pending.presentation;
    local.overlay.design = pending.overlay.design;
    local.overlay.runs.swap(pending.overlay.runs);
    pending.overlay.runs.clear();
}

/** Sleeps until lists are queued, the window changed, or a new display can be shown. */
Work wait_for_work(const ANativeWindow *attached, uint64_t &presented) {
    std::unique_lock lock(surface_mutex);
    ready.wait(lock, [&] {
        return gpu_pending() > 0 || surface != attached ||
               (!must_wait() && pending_seq != presented);
    });
    Work work;
    work.window = surface;
    if (work.window) {
        // The activity may drop the window while the thread draws, so the thread holds its own
        // reference until the work is done.
        ANativeWindow_acquire(work.window);
    }
    if (!must_wait() && pending_seq != presented) {
        take_pending(work.frame);
        presented = pending_seq;
        work.show = true;
    }
    return work;
}

/** Runs on the presenter thread: it owns the EGL context for the life of the process, replays the
 *  queued lists on every wake and shows each new display in the window. Targets and textures
 *  survive a pause, because the context outlives the window surface. */
void presenter_loop() {
    EglHost egl;
    GlHost host{[&egl] { return egl.output(); }, [&egl] { egl.swap(); }};
    GlDevice device(egl.api(), std::move(host));
    uint64_t presented = 0;
    for (;;) {
        Work work = wait_for_work(egl.window(), presented);
        egl.attach(work.window);
        (void)gpu_service(device);
        if (work.show && work.window) {
            const Size out = egl.output();
            device.show(work.frame.display, fit_output(out, work.frame.presentation.widescreen),
                        work.frame.presentation,
                        work.frame.overlay.empty() ? nullptr : &work.frame.overlay);
            const auto time = device.last_gpu_ns();
            gpu_timer.store(time.has_value(), std::memory_order_release);
            gpu_ns.store(time.value_or(0), std::memory_order_release);
        }
        if (work.window) {
            ANativeWindow_release(work.window);
        }
    }
}

/** Blocks the guest while the window is missing or the activity paused, and books the wait. The
 *  caller holds the surface lock. */
void wait_until_visible(std::unique_lock<std::mutex> &lock) {
    if (!must_wait()) {
        return;
    }
    const uint64_t start = monotonic_ns();
    ready.wait(lock, [] { return !must_wait(); });
    paused_ns.fetch_add(monotonic_ns() - start, std::memory_order_acq_rel);
}

/** Copies the display and overlay into the pending slot for the presenter thread. The caller holds
 *  the surface lock. */
void store_pending(const GpuDisplay &display, Presentation placement, const OverlayFrame *overlay) {
    pending.display = display;
    pending.presentation = placement;
    // The quads are copied. The texels stay with the registry, which keeps them until it is
    // cleared.
    if (overlay) {
        pending.overlay = *overlay;
    } else {
        pending.overlay.runs.clear();
    }
    ++pending_seq;
}

/** The Android presenter: it hands each display to the presenter thread and returns the pad state.
 */
class AndroidPresenter final : public Presenter {
  public:
    /** Waits for a visible window, hands over the display and reports the pad and window size. */
    NativeInput present(const GpuDisplay &display, Presentation placement,
                        const OverlayFrame *overlay) override {
        const uint64_t start = monotonic_ns();
        std::unique_lock lock(surface_mutex);
        wait_until_visible(lock);
        if (!presenter_started) {
            presenter_started = true;
            set_gpu_enqueue_hook(wake_presenter);
            std::thread(presenter_loop).detach();
        }
        store_pending(display, placement, overlay);
        ready.notify_all();
        NativeInput result = input;
        result.output = {ANativeWindow_getWidth(surface), ANativeWindow_getHeight(surface)};
        output_ = result.output;
        last_present_ns_ = monotonic_ns() - start;
        return result;
    }
    /** Reads the window size the last frame reported, zero before the first frame. */
    Size output() const override {
        return output_;
    }
    /** Reports what handing over the last display cost. */
    uint64_t last_present_ns() const override {
        return last_present_ns_;
    }
    /** Reports the GPU time of the last display the presenter thread showed. */
    std::optional<uint64_t> last_gpu_ns() const override {
        if (!gpu_timer.load(std::memory_order_acquire)) {
            return std::nullopt;
        }
        return gpu_ns.load(std::memory_order_acquire);
    }

  private:
    Size output_{0, 0};
    uint64_t last_present_ns_ = 0;
};
} // namespace

/** Opens host audio under the control lock. */
bool audio_open(int rate, AudioPull pull) {
    std::lock_guard lock(audio_mutex);
    return audio.open(rate, pull);
}

/** Suspends host audio under the control lock. */
void audio_suspend() {
    std::lock_guard lock(audio_mutex);
    audio.suspend();
}

/** Resumes host audio and logs when the stream would not restart. */
void audio_resume() {
    std::lock_guard lock(audio_mutex);
    if (!audio.resume()) {
        __android_log_print(ANDROID_LOG_ERROR, "DutyFree2000",
                            "AAudio restart failed. Resume the game to retry.");
    }
}

/** Closes host audio under the control lock. */
void audio_close() {
    std::lock_guard lock(audio_mutex);
    audio.close();
}

/** Stores the settings folder the activity chose. */
void android_preferences(std::filesystem::path directory) {
    std::lock_guard lock(surface_mutex);
    prefs_dir = std::move(directory);
}

/** Returns the chosen settings folder, else the working directory, else empty. */
std::filesystem::path preferences() {
    std::lock_guard lock(surface_mutex);
    if (!prefs_dir.empty()) {
        return prefs_dir;
    }
    std::error_code ec;
    auto current = std::filesystem::current_path(ec);
    return ec ? std::filesystem::path{} : current;
}

/** Records the pause state and wakes every waiter. */
void android_paused(bool paused) {
    {
        std::lock_guard lock(surface_mutex);
        paused_flag.store(paused, std::memory_order_release);
    }
    ready.notify_all();
}

/** Blocks while paused and returns the paused time not yet reported. */
uint64_t android_wait_resumed() {
    if (!paused_flag.load(std::memory_order_acquire)) {
        return paused_ns.exchange(0, std::memory_order_acq_rel);
    }
    const uint64_t start = monotonic_ns();
    {
        std::unique_lock lock(surface_mutex);
        ready.wait(lock, [] { return !paused_flag.load(std::memory_order_acquire); });
    }
    paused_ns.fetch_add(monotonic_ns() - start, std::memory_order_acq_rel);
    return paused_ns.exchange(0, std::memory_order_acq_rel);
}

/** Swaps the window to draw into, releasing the old one and clearing the pad state. */
void android_surface(ANativeWindow *window) {
    ANativeWindow *previous = nullptr;
    {
        std::lock_guard lock(surface_mutex);
        previous = surface;
        surface = window;
        if (surface) {
            ANativeWindow_acquire(surface);
        }
        input = {};
    }
    ready.notify_all();
    if (previous) {
        ANativeWindow_release(previous);
    }
}

/** Stores the pad state the next frame reports. */
void android_input(NativeInput value) {
    std::lock_guard lock(surface_mutex);
    input = value;
}

/** Returns the Android presenter, or the one a test installed. */
Presenter &presenter() {
    if (auto *replacement = replacement_presenter()) {
        return *replacement;
    }
    static AndroidPresenter instance;
    return instance;
}
} // namespace dfs::sys
