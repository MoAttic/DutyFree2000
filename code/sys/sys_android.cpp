// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_audio_lifecycle.h"
#include "sys_audio_output.h"
#include "sys_backdrop.h"
#include "sys_egl.h"
#include "sys_gpu.h"
#include "sys_overlay.h"
#include "sys_presenter.h"
#include "sys_public.h"
#include "sys_redraw.h"
#include "sys_threads.h"
#include <aaudio/AAudio.h>
#include <algorithm>
#include <android/log.h>
#include <android/native_window.h>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>
#include <vector>

namespace dfs::sys {
namespace {
/** Stereo output. */
constexpr int32_t kAudioChannels = kMixChannels;
/** The most frames one pull fills, which sizes the stack buffer. */
constexpr int32_t kPullFrames = 1024;

/** The AAudio backend of the audio lifecycle. */
struct AndroidAudio {
    using Stream = AAudioStream;
    /** Opens and starts a stereo stream that pulls from consume, null on failure. */
    static Stream *start(int rate, AudioPull *consume);
    /** Stops and closes a stream. */
    static void stop(Stream *stream) {
        AAudioStream_requestStop(stream);
        AAudioStream_close(stream);
    }
};

/** The buffer mode the next stream opens with. */
std::atomic<uint32_t> latency_mode{MOTECH_AUDIO_LATENCY_LOW};
/** The speaker layout and spatial audio the next stream opens with. */
std::atomic<uint32_t> speaker_choice{MOTECH_SPEAKERS_AUTO};
std::atomic<bool> spatial_audio{false};
/** The pull function of the running stream and the stage it feeds. The stream callback alone uses
 *  them while a stream lives. */
struct Feed {
    AudioPull *consume = nullptr;
    AudioStage stage;
};
Feed feed;
/** True while the output is silenced. */
std::atomic<bool> muted{false};
/** The stream that ended by itself, such as when headphones come or go. A callback names it here
 * and the next poll replaces it, since a callback may not close its own stream. */
std::atomic<AAudioStream *> lost_stream{nullptr};
/** The refresh rate of the display in millihertz, zero until the activity reads it. */
std::atomic<uint32_t> g_refresh_mhz{0};

/** The AAudio performance mode of each buffer mode, from low delay to safe. */
constexpr std::array<aaudio_performance_mode_t, MOTECH_AUDIO_LATENCY_COUNT> kModes = {
    AAUDIO_PERFORMANCE_MODE_LOW_LATENCY, AAUDIO_PERFORMANCE_MODE_NONE,
    AAUDIO_PERFORMANCE_MODE_POWER_SAVING};

/** Pulls the mix through the output stage and keeps the stream running. A muted output still
 *  pulls, so every voice keeps playing. */
aaudio_data_callback_result_t pull_callback(AAudioStream *stream, void *context, void *bytes,
                                            int32_t count) {
    Feed &from = *static_cast<Feed *>(context);
    int16_t stereo[kPullFrames * kAudioChannels];
    auto *out = static_cast<int16_t *>(bytes);
    for (int32_t done = 0; done < count;) {
        const int32_t frames = std::min(kPullFrames, count - done);
        (*from.consume)(stereo, static_cast<size_t>(frames));
        if (!from.stage.apply(stereo, out + done * kAudioChannels, static_cast<size_t>(frames))) {
            lost_stream.store(stream, std::memory_order_release);
            return AAUDIO_CALLBACK_RESULT_STOP;
        }
        done += frames;
    }
    if (muted.load(std::memory_order_acquire)) {
        std::memset(bytes, 0, static_cast<size_t>(count) * kAudioChannels * sizeof(int16_t));
    }
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

/** Hears that the system ended a stream. It runs on a thread of AAudio. */
void lost_callback(AAudioStream *stream, void *, aaudio_result_t) {
    lost_stream.store(stream, std::memory_order_release);
}

/** The config the next stream opens with. */
MoTechAudioOutputConfig chosen() {
    return {kDefaultDevice, speaker_choice.load(std::memory_order_acquire),
            spatial_audio.load(std::memory_order_acquire),
            latency_mode.load(std::memory_order_acquire)};
}

/** Opens and starts a stereo AAudio stream at a rate in the chosen buffer mode. */
AAudioStream *AndroidAudio::start(int rate, AudioPull *consume) {
    if (!feed.stage.open(audio_stage_layout(chosen(), kAudioChannels),
                         static_cast<uint32_t>(rate))) {
        return nullptr;
    }
    feed.consume = consume;
    AAudioStreamBuilder *builder;
    if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK) {
        return nullptr;
    }
    AAudioStreamBuilder_setSampleRate(builder, rate);
    AAudioStreamBuilder_setChannelCount(builder, kAudioChannels);
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setPerformanceMode(builder,
                                           kModes[latency_mode.load(std::memory_order_acquire)]);
    // Close waits for callbacks. Never acquire the control mutex here.
    AAudioStreamBuilder_setDataCallback(builder, pull_callback, &feed);
    AAudioStreamBuilder_setErrorCallback(builder, lost_callback, nullptr);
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

/** Android routes the sound itself, so the one device is the default. */
size_t device_count(void *) {
    return 1;
}

/** The saved key of the one device. */
const char *device_key(void *, size_t index) {
    return index == 0 ? kDefaultDevice : nullptr;
}

/** The shown name of the one device. */
const char *device_label(void *, size_t index) {
    return index == 0 ? kDefaultDeviceLabel : nullptr;
}

/** The layouts the stereo stream of this platform can play. */
uint32_t speaker_layouts(void *) {
    return layouts_for_channels(kAudioChannels);
}

/** Takes a config, and opens a running stream anew when anything about it changed. A refused
 *  config leaves the previous output playing. */
int apply(void *, const MoTechAudioOutputConfig *config) {
    if (config == nullptr) {
        return MOTECH_ERR_INVALID;
    }
    if (const int status = audio_config_status(*config, kAudioChannels); status != MOTECH_OK) {
        return status;
    }
    if (std::strcmp(config->device, kDefaultDevice) != 0) {
        return MOTECH_ERR_NOT_FOUND;
    }
    const std::lock_guard lock(audio_mutex);
    const MoTechAudioOutputConfig prior = chosen();
    speaker_choice.store(config->speakers, std::memory_order_release);
    spatial_audio.store(config->spatial, std::memory_order_release);
    latency_mode.store(config->latency, std::memory_order_release);
    const bool same = prior.speakers == config->speakers && prior.spatial == config->spatial &&
                      prior.latency == config->latency;
    if (same || audio.restart()) {
        return MOTECH_OK;
    }
    speaker_choice.store(prior.speakers, std::memory_order_release);
    spatial_audio.store(prior.spatial, std::memory_order_release);
    latency_mode.store(prior.latency, std::memory_order_release);
    // The failed restart left no stream, so this opens the previous one again.
    (void)audio.resume();
    return MOTECH_ERR_IO;
}

/** Silences the output or lets it be heard. */
int set_muted(void *, bool on) {
    muted.store(on, std::memory_order_release);
    return MOTECH_OK;
}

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
    uint64_t lists = 0; /**< The lists queued when the frame was handed over. */
};
PendingFrame pending;
uint64_t pending_seq = 0;
bool presenter_started = false;
/** The shows a new window size still asks for. The surface lock guards it. */
ResizeRedraw redraw;
/** When the presenter takes the next display and the guest makes an extra one. The surface lock
 *  guards it. */
PresentPacer pacer;
/** Told after each take and each show. */
std::condition_variable turn;
/** The GPU time of the last present in nanoseconds, and whether the device had a timer. */
std::atomic<uint64_t> gpu_ns{0};
std::atomic<bool> gpu_timer{false};
/** The displays swapped onto the window since the process started. */
std::atomic<uint64_t> swaps{0};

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
    uint64_t lists = 0; /**< The count of lists to stop the replay at. */
};

/** Moves the pending frame into local and leaves the pending overlay runs empty. The caller holds
 *  the surface lock. */
void take_pending(PendingFrame &local) {
    local.display = pending.display;
    local.presentation = pending.presentation;
    local.lists = pending.lists;
    local.overlay.design = pending.overlay.design;
    local.overlay.runs.swap(pending.overlay.runs);
    pending.overlay.runs.clear();
}

/** What a look at the shared state found. The caller holds the surface lock. */
struct Found {
    bool fresh = false;            /**< A new display whose time has come. */
    bool repeat = false;           /**< A new window size asks for the last display again. */
    uint64_t lists = 0;            /**< The count of lists to stop the replay at. */
    std::optional<uint64_t> due{}; /**< When the display that waits is to be taken. */
};

/** Looks for a display to show. Lists queued after a frame may clear what it shows, so they wait
 *  until it is on screen. Without a frame the replay stops at the lists of now, since one can come
 *  once the lock is open. */
Found look_for_work(uint64_t now, uint64_t presented, uint64_t replayed,
                    const PendingFrame &frame) {
    Found found;
    const bool visible = !must_wait();
    found.repeat = visible && redraw.due(replayed);
    if (visible && pending_seq != presented) {
        found.due = pacer.take_at(now);
        found.fresh = *found.due <= now;
    }
    if (found.repeat && !found.fresh) {
        found.lists = frame.lists; // the targets of the last display stay as they are
    } else {
        found.lists = found.due ? pending.lists : gpu_enqueued();
    }
    return found;
}

/** Sleeps until lists are queued, the window changed, or a display can be shown. A new display
 * moves into frame. Without one, frame keeps the last, which a new window size shows again. */
Work wait_for_work(const ANativeWindow *attached, uint64_t &presented, uint64_t replayed,
                   PendingFrame &frame) {
    std::unique_lock lock(surface_mutex);
    Found found;
    for (;;) {
        const uint64_t now = monotonic_ns();
        found = look_for_work(now, presented, replayed, frame);
        const bool show = found.fresh || found.repeat;
        if (show || surface != attached || found.lists > replayed) {
            break;
        }
        if (found.due) {
            ready.wait_for(lock, std::chrono::nanoseconds(*found.due - now));
        } else {
            ready.wait(lock);
        }
    }
    Work work;
    work.window = surface;
    if (work.window) {
        // The activity may drop the window while the thread draws, so the thread holds its own
        // reference until the work is done.
        ANativeWindow_acquire(work.window);
    }
    if (found.fresh) {
        take_pending(frame);
        presented = pending_seq;
    }
    work.show = found.fresh || found.repeat;
    work.lists = found.lists;
    if (work.show) {
        pacer.taken(monotonic_ns());
        turn.notify_all();
    }
    return work;
}

/** Runs on the presenter thread: it owns the EGL context for the life of the process, replays the
 *  queued lists on every wake and shows each new display in the window. Targets and textures
 *  survive a pause, because the context outlives the window surface. */
void presenter_loop() {
    const ThreadRole role(kPresenterRole);
    EglHost egl;
    const GlDevice gl = create_gl_device(egl.table());
    const MoTechGpuApi &device = *motech_gpu_gl_api(gl.get());
    BackdropCache backdrop;
    uint64_t presented = 0;
    uint64_t replayed = 0;
    PendingFrame frame;
    for (;;) {
        const Work work = wait_for_work(egl.window(), presented, replayed, frame);
        egl.attach(work.window);
        (void)gpu_service(device, work.lists);
        replayed = std::max(replayed, work.lists);
        if (work.show && work.window) {
            const Size out = turned_size(egl.output(), frame.presentation.turns);
            backdrop.show(device, frame.display, out, frame.presentation,
                          frame.overlay.empty() ? nullptr : &frame.overlay);
            egl.require_shown();
            swaps.fetch_add(1, std::memory_order_release);
            {
                const std::lock_guard lock(surface_mutex);
                redraw.shown(work.lists);
                pacer.shown(egl.drawn_ns(), monotonic_ns());
            }
            turn.notify_all();
            const auto time = gpu_time(device);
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
    pacer.set_period(display_refresh_mhz() != 0 ? cap_period_ns(display_refresh_mhz()) : 0);
    pacer.handed_over(monotonic_ns());
    pending.display = display;
    pending.presentation = placement;
    pending.lists = gpu_enqueued();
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
        result.output = turned_size(
            {ANativeWindow_getWidth(surface), ANativeWindow_getHeight(surface)}, placement.turns);
        output_ = result.output;
        last_present_ns_ = monotonic_ns() - start;
        return result;
    }
    /** Waits for the presenter thread, which runs until the process ends. */
    uint64_t await_turn(uint64_t until_ns) override {
        constexpr bool kEnded = false;
        std::unique_lock lock(surface_mutex);
        return await_present_turn(pacer, lock, turn, kEnded, until_ns);
    }
    /** Reads the window size the last frame reported, zero before the first frame. */
    Size output() const override {
        return output_;
    }
    /** Counts the displays the presenter thread swapped. */
    uint64_t presented() const override {
        return swaps.load(std::memory_order_acquire);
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

const MoTechAudioOutputApi &audio_output() {
    static const MoTechAudioOutputApi api{nullptr,         device_count, device_key, device_label,
                                          speaker_layouts, apply,        set_muted};
    return api;
}

MoTechAudioOutputConfig audio_opened() {
    return chosen();
}

/** Opens host audio under the control lock. */
bool audio_open(int rate, AudioPull pull) {
    std::lock_guard lock(audio_mutex);
    return audio.open(rate, pull);
}

/** Replaces a stream that AAudio ended, under the control lock. */
bool audio_poll() {
    std::lock_guard lock(audio_mutex);
    return audio.poll(lost_stream.exchange(nullptr, std::memory_order_acq_rel));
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
                            "AAudio restart failed. The game tries again every second.");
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
            redraw.resized();
        }
        input = {};
    }
    ready.notify_all();
    if (previous) {
        ANativeWindow_release(previous);
    }
}

/** Owes the last frame a show at the new size and wakes the presenter. */
void android_resized() {
    {
        const std::lock_guard lock(surface_mutex);
        redraw.resized();
    }
    ready.notify_all();
}

/** Stores the refresh rate the activity read. */
void android_refresh(uint32_t refresh_mhz) {
    g_refresh_mhz.store(refresh_mhz, std::memory_order_release);
}

/** Returns the rate the activity stored. */
uint32_t display_refresh_mhz() {
    return g_refresh_mhz.load(std::memory_order_acquire);
}

/** See the header: the activity reads the refresh rate alone and lists no modes. */
std::vector<MoTechDisplayMode> display_modes() {
    return {};
}

/** Stores the pad state the next frame reports. */
namespace {
/** How the activity of the process is asked for an orientation. */
std::mutex orientation_mutex;
std::function<bool(int)> orientation_request;
} // namespace

void android_orientation_host(std::function<bool(int)> request) {
    const std::lock_guard lock(orientation_mutex);
    orientation_request = std::move(request);
}

bool android_request_orientation(int request) {
    const std::lock_guard lock(orientation_mutex);
    return orientation_request && orientation_request(request);
}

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
