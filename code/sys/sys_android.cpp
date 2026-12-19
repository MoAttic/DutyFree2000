// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_audio_lifecycle.h"
#include "sys_gles.h"
#include "sys_overlay.h"
#include "sys_public.h"
#include <aaudio/AAudio.h>
#include <android/log.h>
#include <android/native_window.h>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace dfs::sys {
struct AndroidAudio {
    using Stream = AAudioStream;
    static Stream *start(int rate, AudioPull *consume);
    static void stop(Stream *stream) {
        AAudioStream_requestStop(stream);
        AAudioStream_close(stream);
    }
};

AAudioStream *AndroidAudio::start(int rate, AudioPull *consume) {
    AAudioStreamBuilder *builder;
    if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK)
        return nullptr;
    AAudioStreamBuilder_setSampleRate(builder, rate);
    AAudioStreamBuilder_setChannelCount(builder, 2);
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    // Close waits for callbacks. Never acquire the control mutex here.
    AAudioStreamBuilder_setDataCallback(
        builder,
        [](AAudioStream *, void *context, void *bytes,
           int32_t count) -> aaudio_data_callback_result_t {
            (*static_cast<AudioPull *>(context))(static_cast<int16_t *>(bytes), count);
            return AAUDIO_CALLBACK_RESULT_CONTINUE;
        },
        consume);
    AAudioStream *stream = nullptr;
    auto result = AAudioStreamBuilder_openStream(builder, &stream);
    AAudioStreamBuilder_delete(builder);
    if (result != AAUDIO_OK)
        return nullptr;
    if (AAudioStream_requestStart(stream) == AAUDIO_OK)
        return stream;
    stop(stream);
    return nullptr;
}

static std::mutex audio_mutex;
static AudioLifecycle<AndroidAudio> audio;

bool audio_open(int rate, AudioPull pull) {
    std::lock_guard lock(audio_mutex);
    return audio.open(rate, pull);
}

void audio_suspend() {
    std::lock_guard lock(audio_mutex);
    audio.suspend();
}

void audio_resume() {
    std::lock_guard lock(audio_mutex);
    if (!audio.resume())
        __android_log_print(ANDROID_LOG_ERROR, "DutyFree2000",
                            "AAudio restart failed. Resume the game to retry.");
}

void audio_close() {
    std::lock_guard lock(audio_mutex);
    audio.close();
}

static std::mutex surface_mutex;
static std::condition_variable ready;
static ANativeWindow *surface;
static NativeInput input;
static std::vector<uint32_t> pending_pixels;
static Size pending_size{};
static Presentation pending_presentation{};
static OverlayFrame pending_overlay;
static uint64_t pending_seq = 0;
static bool presenter_started = false;
static std::atomic<bool> paused_flag{false};
static std::atomic<uint64_t> paused_ns{0};
static std::filesystem::path prefs_dir;

void android_preferences(std::filesystem::path directory) {
    std::lock_guard lock(surface_mutex);
    prefs_dir = std::move(directory);
}

std::filesystem::path preferences() {
    std::lock_guard lock(surface_mutex);
    if (!prefs_dir.empty())
        return prefs_dir;
    std::error_code ec;
    auto current = std::filesystem::current_path(ec);
    return ec ? std::filesystem::path{} : current;
}

static void android_presenter_loop() {
    std::vector<uint32_t> local;
    Size local_size{};
    Presentation local_presentation{};
    OverlayFrame local_overlay;
    uint64_t presented = 0;
    GlesPresenter gles;
    for (;;) {
        ANativeWindow *win = nullptr;
        {
            std::unique_lock lock(surface_mutex);
            if (surface == nullptr || paused_flag.load(std::memory_order_acquire)) {
                // Nothing to show, so give the EGL surface and context back until the window
                // returns.
                lock.unlock();
                gles.release();
                lock.lock();
            }
            ready.wait(lock, [&] {
                return surface != nullptr && !paused_flag.load(std::memory_order_acquire) &&
                       pending_seq != presented;
            });
            win = surface;
            ANativeWindow_acquire(win);
            local.swap(pending_pixels);
            local_size = pending_size;
            local_presentation = pending_presentation;
            local_overlay.design = pending_overlay.design;
            local_overlay.runs.swap(pending_overlay.runs);
            pending_overlay.runs.clear();
            presented = pending_seq;
        }
        // The frame is uploaded straight from the handed over pixels as a texture. Nothing is
        // written into a locked window buffer. A failed present drops the context and the next
        // frame builds a new one.
        if (win && local_size.w > 0 && local_size.h > 0 &&
            local.size() == size_t(local_size.w) * local_size.h)
            gles.present(win, local.data(), local_size, local_presentation,
                         local_overlay.empty() ? nullptr : &local_overlay);
        if (win)
            ANativeWindow_release(win);
    }
}

void android_paused(bool paused) {
    {
        std::lock_guard lock(surface_mutex);
        paused_flag.store(paused, std::memory_order_release);
    }
    ready.notify_all();
}

uint64_t android_wait_resumed() {
    if (!paused_flag.load(std::memory_order_acquire))
        return paused_ns.exchange(0, std::memory_order_acq_rel);
    const uint64_t start = monotonic_ns();
    {
        std::unique_lock lock(surface_mutex);
        ready.wait(lock, [] { return !paused_flag.load(std::memory_order_acquire); });
    }
    paused_ns.fetch_add(monotonic_ns() - start, std::memory_order_acq_rel);
    return paused_ns.exchange(0, std::memory_order_acq_rel);
}

void android_surface(ANativeWindow *window) {
    ANativeWindow *previous = nullptr;
    {
        std::lock_guard lock(surface_mutex);
        previous = surface;
        surface = window;
        if (surface)
            ANativeWindow_acquire(surface);
        input = {};
    }
    ready.notify_all();
    if (previous)
        ANativeWindow_release(previous);
}

void android_input(NativeInput value) {
    std::lock_guard lock(surface_mutex);
    input = value;
}

NativeInput native_frame(const uint32_t *pixels, Size size, Presentation presentation,
                         const OverlayFrame *overlay) {
    std::unique_lock lock(surface_mutex);
    if (surface == nullptr || paused_flag.load(std::memory_order_acquire)) {
        const uint64_t start = monotonic_ns();
        ready.wait(lock, [] {
            return surface != nullptr && !paused_flag.load(std::memory_order_acquire);
        });
        paused_ns.fetch_add(monotonic_ns() - start, std::memory_order_acq_rel);
    }
    if (!presenter_started) {
        presenter_started = true;
        std::thread(android_presenter_loop).detach();
    }
    const size_t count = size_t(size.w) * size.h;
    if (pending_pixels.size() != count)
        pending_pixels.resize(count);
    std::memcpy(pending_pixels.data(), pixels, count * sizeof(uint32_t));
    pending_size = size;
    pending_presentation = presentation;
    // The quads are copied. The texels stay with the registry, which keeps them until it is
    // cleared.
    if (overlay)
        pending_overlay = *overlay;
    else
        pending_overlay.runs.clear();
    ++pending_seq;
    ready.notify_one();
    NativeInput result = input;
    result.output = {ANativeWindow_getWidth(surface), ANativeWindow_getHeight(surface)};
    return result;
}
} // namespace dfs::sys
