// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_audio_lifecycle.h"
#include "sys_gles.h"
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

/** The newest frame the guest handed over, waiting for the presenter thread. */
struct PendingFrame {
    std::vector<uint32_t> pixels;
    Size size{};
    Presentation presentation{};
    OverlayFrame overlay;
};
PendingFrame pending;
uint64_t pending_seq = 0;
bool presenter_started = false;

/** Says whether the window is missing or the activity paused, so presenting has to wait. The
 *  caller holds the surface lock. */
bool must_wait() {
    return surface == nullptr || paused_flag.load(std::memory_order_acquire);
}

/** Moves the pending frame into local and leaves the pending overlay runs empty. The caller holds
 *  the surface lock. */
void take_pending(PendingFrame &local) {
    local.pixels.swap(pending.pixels);
    local.size = pending.size;
    local.presentation = pending.presentation;
    local.overlay.design = pending.overlay.design;
    local.overlay.runs.swap(pending.overlay.runs);
    pending.overlay.runs.clear();
}

/** Waits for a new frame while a window is up and the activity runs, giving the EGL objects back
 *  while there is nothing to show. Returns the window with a reference taken. */
ANativeWindow *wait_for_frame(GlesPresenter &gles, PendingFrame &local, uint64_t &presented) {
    std::unique_lock lock(surface_mutex);
    if (must_wait()) {
        // Nothing to show, so give the EGL surface and context back until the window returns.
        lock.unlock();
        gles.release();
        lock.lock();
    }
    ready.wait(lock, [&] { return !must_wait() && pending_seq != presented; });
    ANativeWindow *win = surface;
    ANativeWindow_acquire(win);
    take_pending(local);
    presented = pending_seq;
    return win;
}

/** Runs on the presenter thread: waits for each frame and draws it through GLES. The frame is
 *  uploaded straight from the handed over pixels as a texture. Nothing is written into a locked
 *  window buffer. A failed present drops the context and the next frame builds a new one. */
void presenter_loop() {
    PendingFrame local;
    uint64_t presented = 0;
    GlesPresenter gles;
    for (;;) {
        ANativeWindow *win = wait_for_frame(gles, local, presented);
        const size_t count = size_t(local.size.w) * size_t(local.size.h);
        if (local.size.w > 0 && local.size.h > 0 && local.pixels.size() == count) {
            (void)gles.present(win, local.pixels.data(), local.size, local.presentation,
                               local.overlay.empty() ? nullptr : &local.overlay);
        }
        ANativeWindow_release(win);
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

/** Copies the guest frame and overlay into the pending slot for the presenter thread. The caller
 *  holds the surface lock. */
void store_pending(std::span<const uint32_t> pixels, Size size, Presentation placement,
                   const OverlayFrame *overlay) {
    pending.pixels.assign(pixels.begin(), pixels.end());
    pending.size = size;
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

/** The Android presenter: it hands each frame to the presenter thread and returns the pad state. */
class AndroidPresenter final : public Presenter {
  public:
    /** Waits for a visible window, hands over the frame and reports the pad and window size. */
    NativeInput present(std::span<const uint32_t> pixels, Size size, Presentation placement,
                        const OverlayFrame *overlay) override {
        if (size.w <= 0 || size.h <= 0 || pixels.size() != size_t(size.w) * size_t(size.h)) {
            throw std::invalid_argument("Frame size does not match its pixels");
        }
        const uint64_t start = monotonic_ns();
        std::unique_lock lock(surface_mutex);
        wait_until_visible(lock);
        if (!presenter_started) {
            presenter_started = true;
            std::thread(presenter_loop).detach();
        }
        store_pending(pixels, size, placement, overlay);
        ready.notify_one();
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
    /** Reports what handing over the last frame cost. */
    uint64_t last_present_ns() const override {
        return last_present_ns_;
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
