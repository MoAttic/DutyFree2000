// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_public.h"
#include "sys_audio_lifecycle.h"
#include <aaudio/AAudio.h>
#include <android/log.h>
#include <android/native_window.h>
#include <condition_variable>
#include <mutex>
#include <cstring>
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
    if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK) return nullptr;
    AAudioStreamBuilder_setSampleRate(builder, rate);
    AAudioStreamBuilder_setChannelCount(builder, 2);
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    // Close waits for callbacks. Never acquire the control mutex here.
    AAudioStreamBuilder_setDataCallback(builder, [](AAudioStream *, void *context, void *bytes,
                                                   int32_t count) -> aaudio_data_callback_result_t {
        (*static_cast<AudioPull *>(context))(static_cast<int16_t *>(bytes), count);
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }, consume);
    AAudioStream *stream = nullptr;
    auto result = AAudioStreamBuilder_openStream(builder, &stream);
    AAudioStreamBuilder_delete(builder);
    if (result != AAUDIO_OK) return nullptr;
    if (AAudioStream_requestStart(stream) == AAUDIO_OK) return stream;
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
        __android_log_print(ANDROID_LOG_ERROR, "DutyFree2000", "AAudio restart failed. Resume the game to retry.");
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
static uint64_t pending_seq = 0;
static bool presenter_started = false;
static bool presenter_busy = false;
static std::condition_variable presenter_idle;

static void android_presenter_loop() {
    std::vector<uint32_t> local;
    Size local_size{};
    uint64_t presented = 0;
    for (;;) {
        ANativeWindow *win = nullptr;
        {
            std::unique_lock lock(surface_mutex);
            ready.wait(lock, [&] { return surface != nullptr && pending_seq != presented; });
            win = surface;
            local.swap(pending_pixels);
            local_size = pending_size;
            presented = pending_seq;
            presenter_busy = true;
        }
        if (win && local_size.w > 0 && local_size.h > 0 && local.size() == size_t(local_size.w) * local_size.h) {
            if (ANativeWindow_getWidth(win) != local_size.w || ANativeWindow_getHeight(win) != local_size.h)
                ANativeWindow_setBuffersGeometry(win, local_size.w, local_size.h, WINDOW_FORMAT_RGBA_8888);
            ANativeWindow_Buffer buffer{};
            if (ANativeWindow_lock(win, &buffer, nullptr) == 0) {
                if (buffer.width == local_size.w && buffer.height == local_size.h && buffer.format == WINDOW_FORMAT_RGBA_8888) {
                    if (buffer.stride == local_size.w) {
                        std::memcpy(buffer.bits, local.data(), local.size() * sizeof(uint32_t));
                    } else {
                        for (int y = 0; y < local_size.h; ++y)
                            std::memcpy(static_cast<uint32_t *>(buffer.bits) + y * buffer.stride,
                                        local.data() + y * local_size.w, local_size.w * sizeof(uint32_t));
                    }
                }
                ANativeWindow_unlockAndPost(win);
            }
        }
        {
            std::lock_guard lock(surface_mutex);
            presenter_busy = false;
            presenter_idle.notify_all();
        }
    }
}

void android_surface(ANativeWindow *window) {
    std::unique_lock lock(surface_mutex);
    surface = window;
    input = {};
    if (!window) presenter_idle.wait(lock, [] { return !presenter_busy; });
    ready.notify_all();
}

void android_input(NativeInput value) {
    std::lock_guard lock(surface_mutex);
    input = value;
}

NativeInput native_frame(const uint32_t *pixels, Size size) {
    std::unique_lock lock(surface_mutex);
    ready.wait(lock, [] { return surface != nullptr; });
    if (!presenter_started) {
        presenter_started = true;
        std::thread(android_presenter_loop).detach();
    }
    const size_t count = size_t(size.w) * size.h;
    pending_pixels.assign(pixels, pixels + count);
    pending_size = size;
    ++pending_seq;
    ready.notify_one();
    return input;
}
}
