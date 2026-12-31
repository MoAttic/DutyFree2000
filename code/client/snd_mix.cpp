// SPDX-License-Identifier: GPL-3.0-or-later
// The host sound. One audio thread mixes the SPU2 voices, the STREAM .MSC music and the sounds of
// the engine into the final limiter. The guest thread only tells it about ticks, with the registers
// as they stood, and hands it the bytes written to SPU RAM. With a playback device the thread keeps
// the output ring full on the device clock. Without one it renders exactly the frames of every
// tick. An error on the thread silences the run and never ends the game.
#include "snd_engine.h"
#include "sys/sys_diagnostics.h"
#include "sys/sys_public.h"
#include "sys/sys_report.h"
#include "sys/sys_threads.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <variant>
#include <vector>

namespace {
using dfs::client::Command;
using dfs::client::Engine;
using dfs::client::kBusEngine;
using dfs::client::kBusMusic;
using dfs::client::kBusSpu;
using dfs::client::kChannels;
using dfs::client::kVolumeUnit;
using dfs::client::Rebase;
using dfs::client::Report;
using dfs::client::s15_gain;
using dfs::client::Segment;
using dfs::client::Snapshot;
using dfs::client::StereoLevel;
using dfs::client::Tick;
using dfs::client::Upload;

constexpr size_t kRenderFrames = 1024;
constexpr size_t kRingCapacityFrames = 32768;
/** The least the output ring is filled to, 40 ms. */
constexpr size_t kRingTargetFrames = kAudioRateHz / 25;
/** The most tick sound that may wait in the queue, 100 ms. */
constexpr size_t kBacklogFrames = kAudioRateHz / 10;
constexpr size_t kSecondsPerMinute = 60;
/** The most frames one tick or render call may ask for, one minute. */
constexpr size_t kMaxTickFrames = size_t{kAudioRateHz} * kSecondsPerMinute;
constexpr uint32_t kStatsTickInterval = 300u;
constexpr size_t kBytesPerFrame = 4;
constexpr uint32_t kHalfWordMask = 0xffffu;
constexpr unsigned kHalfWordBits = 16;
constexpr size_t kWavWordBytes = 4;
constexpr size_t kWavTagBytes = 8;

/** Passes the result of a MoTech audio call on, and throws when it is a refusal. */
int accepted(int status) {
    if (status < 0) {
        throw std::runtime_error(std::string("The audio mixer refused a call: ") +
                                 motech_status_name(status));
    }
    return status;
}

/** Frees a MoTech mixer. */
struct MixerDelete {
    /** Destroys the mixer with its voices. */
    void operator()(MoTechSoftMixer *mixer) const {
        motech_soft_mixer_destroy(mixer);
    }
};

/** Frees a cvar registry. */
struct RegistryDelete {
    /** Destroys the registry with its cvars. */
    void operator()(MoTechCvarRegistry *cvars) const {
        motech_cvar_registry_destroy(cvars);
    }
};

/**
 * The MoTech mixer the engine plays its own sounds through, behind a lock so that the guest thread
 * may start them while the audio thread mixes them. The options menu writes its volumes on the
 * guest thread without that lock, so the mixer reads a copy of them, which the guest thread brings
 * up to date under it.
 */
struct EnginePlugin {
    std::mutex mutex;
    std::unique_ptr<MoTechCvarRegistry, RegistryDelete> copies; /**< Outlives the mixer. */
    std::unique_ptr<MoTechSoftMixer, MixerDelete> mixer;
    MoTechAudioApi table{};
    /** The volumes and switches of the options menu. Guest thread only. */
    const MoTechCvar *master = nullptr, *music = nullptr, *sfx = nullptr;
    const MoTechCvar *music_on = nullptr, *sound_on = nullptr;
    /** A cvar of the options menu and the copy the mixer reads. */
    struct Followed {
        const MoTechCvar *from = nullptr, *copy = nullptr;
    };
    std::array<Followed, kAudioCvars.size()> followed{};
    const MoTechCvar *mixed_sound_on = nullptr; /**< The copy of the Sound switch. */

    /** True while the Sound switch is on. */
    bool heard() const {
        return mixed_sound_on == nullptr || mixed_sound_on->value != 0.0f;
    }

    /** Copies the volumes the player moved since the last call. Guest thread only. */
    void follow_volumes() {
        for (const Followed &one : followed) {
            if (one.from == nullptr || one.from->value == one.copy->value) {
                continue;
            }
            const std::lock_guard<std::mutex> lock(mutex);
            accepted(motech_cvar_set(copies.get(), one.copy->name, one.from->string));
        }
    }

    /** Reads the volumes from a registry from now on, or plays all at one without it. The caller
     *  has declared the cvars and no mixer runs. */
    void follow(MoTechCvarRegistry *cvars) {
        followed = {};
        mixed_sound_on = nullptr;
        copies.reset();
        if (cvars == nullptr) {
            return;
        }
        copies.reset(motech_cvar_registry_create());
        audio_declare_cvars(copies.get());
        for (size_t i = 0; i < kAudioCvars.size(); ++i) {
            followed.at(i) = {motech_cvar_find(cvars, kAudioCvars.at(i)),
                              motech_cvar_find(copies.get(), kAudioCvars.at(i))};
        }
        mixed_sound_on = motech_cvar_find(copies.get(), kSoundSwitchCvar);
    }

    /** Mixes every voice, also those that fade out after a stop. With the Sound switch off they all
     *  move on in silence. No voice here is music. The caller holds the lock. */
    int mix(int16_t *out, size_t frames) {
        const MoTechAudioApi &api = *motech_soft_mixer_api(mixer.get());
        const int mixed = api.mix_frames(api.self, out, frames);
        if (mixed > 0 && !heard()) {
            std::fill_n(out, frames * kChannels, int16_t{0});
        }
        return mixed;
    }

    /** Runs a call on the mixer's own table under the lock. */
    template <class Call> int locked(Call &&call) {
        const std::lock_guard<std::mutex> lock(mutex);
        return call(*motech_soft_mixer_api(mixer.get()));
    }
};

/** Starts a sound of the engine. Music is refused, since only the music transport plays it. */
int plugin_play(void *self, const MoTechPlayDesc *desc) {
    if (desc == nullptr || desc->audio_class == MOTECH_AUDIO_MUSIC) {
        return MOTECH_ERR_INVALID;
    }
    return static_cast<EnginePlugin *>(self)->locked(
        [&](const MoTechAudioApi &api) { return api.play_pcm(api.self, desc); });
}

/** Stops a sound of the engine, which fades out over its release. */
int plugin_stop(void *self, int voice) {
    return static_cast<EnginePlugin *>(self)->locked(
        [&](const MoTechAudioApi &api) { return api.stop_voice(api.self, voice); });
}

/** Sets the gain of a sound of the engine. */
int plugin_gain(void *self, int voice, float gain) {
    return static_cast<EnginePlugin *>(self)->locked(
        [&](const MoTechAudioApi &api) { return api.set_gain(api.self, voice, gain); });
}

/** Holds or releases the gameplay sounds of the engine. */
int plugin_hold(void *self, bool held) {
    return static_cast<EnginePlugin *>(self)->locked(
        [&](const MoTechAudioApi &api) { return api.set_gameplay_hold(api.self, held); });
}

/** Mixes the sounds of the engine. */
int plugin_mix(void *self, int16_t *out, size_t frames) {
    auto &plugin = *static_cast<EnginePlugin *>(self);
    plugin.follow_volumes();
    return plugin.locked([&](const MoTechAudioApi &) { return plugin.mix(out, frames); });
}

/** Everything the sound owns: the audio thread, its queue, the output ring and the counters. */
struct AudioState {
    AudioState() = default;
    AudioState(const AudioState &) = delete;
    AudioState &operator=(const AudioState &) = delete;
    /** Ends the audio thread. */
    ~AudioState() {
        stop_thread();
    }

    /** Starts the audio thread with a fresh engine unless it runs. */
    void start_thread();
    /** Ends the audio thread and drops what waited for it. */
    void stop_thread();
    /** Queues a command and wakes the thread. The caller holds the lock. */
    void queue_locked(Command command);
    /** The audio thread: serves until the end, and falls silent for good on an error. */
    void run();
    /** The loop of the audio thread. */
    void serve(std::unique_lock<std::mutex> &lock);
    /** Applies the next command when its time has come. */
    bool apply_next(std::unique_lock<std::mutex> &lock);
    /** Renders into the ring when it is below its target. */
    bool fill_ring(std::unique_lock<std::mutex> &lock);
    /** Applies one command without the lock. */
    void execute(Command &command, std::unique_lock<std::mutex> &lock);
    /** Renders frames without the lock and publishes the counters. With wait set it waits for a
     *  song that still loads. */
    void render(int16_t *out, size_t frames, bool wait, std::unique_lock<std::mutex> &lock);
    /** Appends a rendered block to the dump file, opening the file on first use. */
    void dump_block(const int16_t *stereo, size_t frames);
    /** Finishes the dump file with its final header and closes it. */
    void close_wav();

    // Guarded by the lock.
    std::mutex mutex;
    std::condition_variable work, settled_cv;
    std::deque<Command> queue;
    size_t queued_frames = 0;
    bool stopping = false, settled = false, device = false;
    /** Set when an error ended the audio thread. The next start clears it. */
    bool failed = false;
    dfs::client::AudioRing ring{kRingCapacityFrames, kAudioRateHz};
    Report published{};
    uint64_t host_queued = 0, host_played = 0;
    // Owned by the audio thread while it runs.
    std::unique_ptr<Engine> engine;
    Report tally{};
    dfs::client::MixMeter meter{};
    dfs::client::TickTimeline timeline{kBacklogFrames};
    FILE *wav_file = nullptr;
    uint32_t wav_data_bytes = 0;
    std::vector<int16_t> scratch, engine_bus;
    // Set up by the guest thread while the audio thread is stopped.
    std::thread thread;
    AudioDisc disc{};
    EnginePlugin plugin{};
    std::string wav_path;
    bool dumping = false;
    /** True for a headless or dumped run, whose ticks wait for each song. */
    bool repeatable = false;
    /** The device that was asked for, empty before that. */
    AudioHostDevice host{};
    bool inited = false, atexit_registered = false, stats_logging = false, report_due = false;
    AudioStats view{};
};

/** The one sound state, built on first use so its construction cannot throw during start up. */
AudioState &audio() {
    static AudioState state;
    return state;
}

/** Writes bytes to the dump file and answers false on a short write. */
[[nodiscard]] bool put_bytes(FILE *f, const void *data, size_t size) {
    return std::fwrite(data, 1, size, f) == size;
}

/** Rewrites the 44 byte RIFF header of the dump for the data size so far. False when the file
 *  refuses a part of it. */
[[nodiscard]] bool write_wav_header(FILE *f, uint32_t data_bytes) {
    constexpr uint32_t riff_overhead = 36u;
    constexpr uint16_t channels = 2u;
    constexpr uint16_t bits = 16u;
    constexpr uint16_t block_align = channels * bits / 8u;
    constexpr uint16_t pcm = 1u;
    constexpr uint32_t fmt_size = 16u;
    constexpr uint32_t sample_rate = kAudioRateHz;
    constexpr uint32_t byte_rate = kAudioRateHz * block_align;
    const uint32_t riff_size = riff_overhead + data_bytes;
    bool ok = std::fseek(f, 0, SEEK_SET) == 0 && put_bytes(f, "RIFF", kWavWordBytes);
    ok = ok && put_bytes(f, &riff_size, kWavWordBytes) && put_bytes(f, "WAVEfmt ", kWavTagBytes);
    ok = ok && put_bytes(f, &fmt_size, kWavWordBytes) && put_bytes(f, &pcm, 2);
    ok = ok && put_bytes(f, &channels, 2) && put_bytes(f, &sample_rate, kWavWordBytes);
    ok = ok && put_bytes(f, &byte_rate, kWavWordBytes) && put_bytes(f, &block_align, 2);
    ok = ok && put_bytes(f, &bits, 2) && put_bytes(f, "data", kWavWordBytes);
    return ok && put_bytes(f, &data_bytes, kWavWordBytes);
}

/** Prints the counters of a report to stderr under a tag. */
void print_report(const char *tag, const Report &report) {
    using ull = unsigned long long;
    const AudioStats &s = report.stats;
    const Segment &seg = report.segment;
    const double n = s.frames > 0 ? static_cast<double>(s.frames) : 1.0;
    dfs_write_text(
        stderr,
        "audio: tag=%s track=%s state=%u frames=%llu spu2_nz=%llu spu2_peak=%d spu2_rms=%.1f "
        "stream_nz=%llu stream_peak=%d stream_rms=%.1f mixed_nz=%llu mixed_peak=%d mixed_rms=%.1f "
        "seg_frames=%llu seg_spu2_nz=%llu seg_spu2_peak=%d seg_stream_nz=%llu seg_stream_peak=%d "
        "host_open=%d host_queued=%llu host_played=%llu\n",
        tag, report.track.c_str(), report.stream_state, static_cast<ull>(s.frames),
        static_cast<ull>(s.spu2_nonzero_frames), s.spu2_peak, std::sqrt(s.spu2_sum_sq / n),
        static_cast<ull>(s.stream_nonzero_frames), s.stream_peak, std::sqrt(s.stream_sum_sq / n),
        static_cast<ull>(s.mixed_nonzero_frames), s.mixed_peak, std::sqrt(s.mixed_sum_sq / n),
        static_cast<ull>(seg.frames), static_cast<ull>(seg.spu2_nz), seg.spu2_peak,
        static_cast<ull>(seg.stream_nz), seg.stream_peak, s.host_open ? 1 : 0,
        static_cast<ull>(s.host_frames_queued), static_cast<ull>(s.host_frames_played));
    dfs_write_text(
        stderr,
        "audio: tag=%s sum_peak=%d limiter_touches=%llu underruns=%llu silent_frames=%llu "
        "longest_hole=%llu lowest_fill=%llu clipped_spu=%llu/%llu clipped_music=%llu/%llu "
        "clipped_engine=%llu/%llu clipped_mix=%llu/%llu\n",
        tag, s.sum_peak, static_cast<ull>(s.limiter_touches), static_cast<ull>(s.host_underruns),
        static_cast<ull>(s.silent_frames), static_cast<ull>(s.longest_hole_frames),
        static_cast<ull>(s.lowest_fill_frames), static_cast<ull>(s.bus_clipped[kBusSpu][0]),
        static_cast<ull>(s.bus_clipped[kBusSpu][1]), static_cast<ull>(s.bus_clipped[kBusMusic][0]),
        static_cast<ull>(s.bus_clipped[kBusMusic][1]),
        static_cast<ull>(s.bus_clipped[kBusEngine][0]),
        static_cast<ull>(s.bus_clipped[kBusEngine][1]), static_cast<ull>(s.mix_clipped[0]),
        static_cast<ull>(s.mix_clipped[1]));
}

/** The published report with what the ring and the device count. */
Report collect() {
    AudioState &a = audio();
    const std::lock_guard<std::mutex> lock(a.mutex);
    Report report = a.published;
    AudioStats &s = report.stats;
    s.host_open = a.device;
    s.host_frames_queued = a.host_queued;
    s.host_frames_played = a.host_played;
    s.host_underruns = a.ring.underruns();
    s.silent_frames = a.ring.silent_frames();
    s.longest_hole_frames = a.ring.longest_hole();
    s.lowest_fill_frames = a.ring.lowest_fill();
    return report;
}

/** Builds the engine and starts the thread, which then takes up the whole tick clock. */
void AudioState::start_thread() {
    if (thread.joinable()) {
        return;
    }
    engine = std::make_unique<Engine>(disc, tally, meter, stats_logging);
    timeline = dfs::client::TickTimeline{kBacklogFrames};
    sound_clock().rebased = true;
    {
        // An open device pulls meanwhile and writes one of these.
        const std::lock_guard<std::mutex> lock(mutex);
        stopping = settled = failed = false;
    }
    thread = std::thread([this] { run(); });
}

/** Joins the thread and frees the engine with its reader. */
void AudioState::stop_thread() {
    {
        const std::lock_guard<std::mutex> lock(mutex);
        stopping = true;
        work.notify_all();
    }
    if (thread.joinable()) {
        thread.join();
    }
    engine.reset();
    queue.clear();
    queued_frames = 0;
}

/** Counts the frames of a tick as waiting and wakes the thread. A thread that failed takes none. */
void AudioState::queue_locked(Command command) {
    if (failed) {
        return;
    }
    if (const auto *tick = std::get_if<std::unique_ptr<Tick>>(&command)) {
        queued_frames += (*tick)->frames;
    }
    queue.push_back(std::move(command));
    settled = false;
    work.notify_all();
}

void AudioState::run() {
    const dfs::sys::ThreadRole role(dfs::sys::kAudioRole);
    std::unique_lock<std::mutex> lock(mutex);
    try {
        serve(lock);
    } catch (const std::exception &error) {
        // Most of the work runs without the lock, so an error may come from either side of it.
        if (!lock.owns_lock()) {
            lock.lock();
        }
        failed = true;
        queue.clear();
        queued_frames = 0;
        settled_cv.notify_all();
        dfs_write_text(stderr, "audio: the sound stops after an error: %s\n", error.what());
    }
}

/** Applies what is due and fills the ring, then sleeps until there is more to do. */
void AudioState::serve(std::unique_lock<std::mutex> &lock) {
    while (!stopping) {
        if (apply_next(lock) || fill_ring(lock)) {
            continue;
        }
        settled = true;
        settled_cv.notify_all();
        work.wait(lock, [this] { return !settled || stopping; });
    }
}

/** Takes the front command unless it is a tick the timeline still holds back. */
bool AudioState::apply_next(std::unique_lock<std::mutex> &lock) {
    if (queue.empty()) {
        return false;
    }
    const auto *tick = std::get_if<std::unique_ptr<Tick>>(&queue.front());
    if (tick != nullptr) {
        const size_t behind = queued_frames - (*tick)->frames;
        if (device && !timeline.ready((*tick)->stamp, behind)) {
            return false;
        }
        queued_frames = behind;
    }
    Command command = std::move(queue.front());
    queue.pop_front();
    execute(command, lock);
    return true;
}

/** Hands a command to the engine. Without a device a tick renders its frames at once. The memory of
 *  a jump is copied and freed without the lock, which the device callback needs. */
void AudioState::execute(Command &command, std::unique_lock<std::mutex> &lock) {
    lock.unlock();
    if (const auto *upload = std::get_if<Upload>(&command)) {
        engine->apply(*upload);
        lock.lock();
        return;
    }
    if (auto *rebase = std::get_if<std::unique_ptr<Rebase>>(&command)) {
        engine->apply(**rebase);
        rebase->reset();
        lock.lock();
        return;
    }
    const Tick &tick = *std::get<std::unique_ptr<Tick>>(command);
    engine->apply(tick.regs, print_report);
    lock.lock();
    if (device) {
        timeline.apply(tick.stamp, tick.frames);
        return;
    }
    for (size_t done = 0; done < tick.frames;) {
        const size_t block = std::min(tick.frames - done, kRenderFrames);
        render(tick.capture != nullptr ? tick.capture + done * kChannels : nullptr, block,
               tick.wait, lock);
        if (tick.dump) {
            dump_block(scratch.data(), block);
        }
        done += block;
    }
}

/** Keeps the ring at its target of twice the device block, at least 40 ms, and a fade. */
bool AudioState::fill_ring(std::unique_lock<std::mutex> &lock) {
    if (!device) {
        return false;
    }
    const size_t target = std::max(ring.block() * 2, kRingTargetFrames) + ring.fade_frames();
    if (ring.count() >= target) {
        return false;
    }
    size_t block = std::min(target - ring.count(), kRenderFrames);
    if (!queue.empty() && timeline.remaining() > 0) {
        block = std::min(block, timeline.remaining());
    }
    render(nullptr, block, false, lock);
    timeline.rendered(block);
    ring.push(scratch.data(), block);
    host_queued += block;
    lock.unlock();
    dump_block(scratch.data(), block); // the file write stays off the device callback's lock
    lock.lock();
    return true;
}

void AudioState::render(int16_t *out, size_t frames, bool wait,
                        std::unique_lock<std::mutex> &lock) {
    lock.unlock();
    scratch.assign(frames * kChannels, 0);
    engine_bus.assign(frames * kChannels, 0);
    {
        const std::lock_guard<std::mutex> engine_lock(plugin.mutex);
        // A stopped voice fades out without an id, so the count of live voices does not show it.
        if (plugin.mixer) {
            accepted(plugin.mix(engine_bus.data(), frames));
        }
    }
    engine->render(scratch.data(), frames, engine_bus.data(), wait);
    if (out != nullptr) {
        std::copy(scratch.begin(), scratch.end(), out);
    }
    lock.lock();
    tally.stats.bus_clipped = meter.bus_clipped;
    tally.stats.mix_clipped = meter.mix_clipped;
    tally.stats.limiter_touches = meter.limiter_touches;
    tally.stats.sum_peak = static_cast<int32_t>(std::lround(meter.sum_peak));
    published = tally;
}

/** Stops dumping for good, with a line, when the file cannot be opened or written. */
void AudioState::dump_block(const int16_t *stereo, size_t frames) {
    if (!dumping) {
        return;
    }
    bool ready = wav_file != nullptr;
    if (!ready) {
        wav_file = std::fopen(wav_path.c_str(), "wb");
        wav_data_bytes = 0;
        ready = wav_file != nullptr && write_wav_header(wav_file, 0);
    }
    if (!ready || std::fwrite(stereo, kBytesPerFrame, frames, wav_file) != frames) {
        dfs_write_text(stderr, "audio: cannot write the dump %s, so it stops\n", wav_path.c_str());
        dumping = false;
        return;
    }
    wav_data_bytes += static_cast<uint32_t>(frames * kBytesPerFrame);
}

/** Writes the header with the final size, then closes the file. */
void AudioState::close_wav() {
    if (wav_file == nullptr) {
        return;
    }
    const bool headed = write_wav_header(wav_file, wav_data_bytes);
    if (std::fclose(wav_file) != 0 || !headed) {
        dfs_write_text(stderr, "audio: the dump %s is not complete\n", wav_path.c_str());
    }
    wav_file = nullptr;
    wav_data_bytes = 0;
}

/** Arranges for the host audio to close at process exit, once. Fails fast when it cannot. */
void register_atexit() {
    AudioState &a = audio();
    if (a.atexit_registered) {
        return;
    }
    if (std::atexit(audio_shutdown) != 0) {
        std::abort();
    }
    a.atexit_registered = true;
}

/** The device callback: fills the block from the ring and wakes the audio thread. */
void pull_audio(int16_t *dst, size_t want_frames) {
    AudioState &a = audio();
    const std::lock_guard<std::mutex> lock(a.mutex);
    a.host_played += a.ring.pull(dst, want_frames);
    a.settled = false;
    a.work.notify_all();
}

/** The gain a volume cvar stands for, one without a registry. */
float cvar_gain(const MoTechCvar *cvar) {
    return cvar != nullptr ? std::clamp(cvar->value, 0.0f, 1.0f) : 1.0f;
}

/** The gain of a volume under its switch. */
float switched_gain(const MoTechCvar *on, const MoTechCvar *volume) {
    return on != nullptr && on->value == 0.0f ? 0.0f : cvar_gain(volume);
}

/** Reads the cores' master volume registers as gains. */
StereoLevel read_master_gain(unsigned core) {
    int16_t left = 0;
    int16_t right = 0;
    sound_core_master_volume(core, left, right);
    return {static_cast<float>(left) / kVolumeUnit, static_cast<float>(right) / kVolumeUnit};
}

/** The registers, the track and the volumes as they stand now. */
Snapshot take_snapshot() {
    Snapshot regs;
    for (unsigned c = 0; c < kSoundCores; ++c) {
        for (unsigned v = 0; v < kSoundVoices; ++v) {
            regs.voices[c][v] = sound_voice(c, v);
        }
        regs.master[c] = read_master_gain(c);
    }
    const StreamCursor &music = sound_clock().stream;
    const uint32_t volume = sound_stream_volume();
    regs.stream_state = sound_stream_state();
    regs.stream_epoch = music.seen_epoch;
    regs.stream_lsn = music.disc_lsn;
    regs.stream_size = music.file_size;
    regs.track = music.track;
    regs.stream_gain = {s15_gain(static_cast<uint16_t>(volume & kHalfWordMask)),
                        s15_gain(static_cast<uint16_t>(volume >> kHalfWordBits))};
    const EnginePlugin &plugin = audio().plugin;
    regs.volumes = {switched_gain(plugin.sound_on, plugin.sfx),
                    switched_gain(plugin.music_on, plugin.music), cvar_gain(plugin.master)};
    return regs;
}

/** The positions on the tick clock and all of SPU RAM. */
std::unique_ptr<Rebase> take_rebase() {
    const SoundClock &clock = sound_clock();
    auto rebase = std::make_unique<Rebase>();
    rebase->voices = clock.voices;
    rebase->stream_frames = clock.stream.frames;
    rebase->stream_epoch = clock.stream.seen_epoch;
    const uint8_t *ram = sound_spu_ram();
    rebase->ram.assign(ram, ram + kSpuRamBytes);
    return rebase;
}

/** Moves the tick clock by a tick and, when the tick is heard, sends it to the audio thread. */
void advance(std::unique_ptr<Tick> tick, bool heard) {
    AudioState &a = audio();
    a.start_thread();
    a.plugin.follow_volumes();
    SoundClock &clock = sound_clock();
    sound_clock_sync_stream(a.disc);
    const size_t frames = tick->frames;
    if (heard) {
        std::unique_ptr<Rebase> rebase = clock.rebased ? take_rebase() : nullptr;
        clock.rebased = false;
        tick->regs = take_snapshot();
        const std::lock_guard<std::mutex> lock(a.mutex);
        if (rebase) {
            a.queue_locked(std::move(rebase));
        }
        a.queue_locked(std::move(tick));
        a.report_due = true;
    }
    sound_clock_run(frames);
}

/** True while a playback device pulls from the ring. */
bool device_open() {
    AudioState &a = audio();
    const std::lock_guard<std::mutex> lock(a.mutex);
    return a.device;
}

/** Changes whether a device pulls from the ring. The engine renders every tick either way, so its
 *  voices stand where the tick clock has them when a device comes or goes. */
void set_device(bool open) {
    AudioState &a = audio();
    const std::lock_guard<std::mutex> lock(a.mutex);
    if (a.device == open) {
        return;
    }
    a.device = open;
    a.ring.clear();
    a.settled = false;
    a.work.notify_all();
}

/** Takes up a device that came back or was lost since the last call. */
void follow_host() {
    const AudioHostDevice &host = audio().host;
    if (host.poll != nullptr) {
        set_device(host.poll());
    }
}
} // namespace

void audio_declare_cvars(MoTechCvarRegistry *cvars) {
    for (const char *name : kAudioCvars) {
        if (motech_cvar_register(cvars, name, "1", MOTECH_CVAR_ARCHIVE) == nullptr) {
            throw std::runtime_error(std::string("Cannot register ") + name);
        }
    }
}

void audio_retune() {
    follow_host();
    AudioState &a = audio();
    const std::lock_guard<std::mutex> lock(a.mutex);
    a.ring.retune();
}

const MoTechAudioApi &audio_plugin(MoTechCvarRegistry *cvars) {
    AudioState &a = audio();
    a.stop_thread();
    EnginePlugin &plugin = a.plugin;
    plugin.master = plugin.music = plugin.sfx = plugin.music_on = plugin.sound_on = nullptr;
    if (cvars != nullptr) {
        // First, so the mixer keeps the defaults of the game over its own.
        audio_declare_cvars(cvars);
    }
    plugin.mixer.reset();
    plugin.follow(cvars);
    // Full scale, since the game's own limiter holds the ceiling of the whole mix after this bus.
    constexpr float kFullScale = 1.0f;
    plugin.mixer.reset(motech_soft_mixer_create(kAudioRateHz, plugin.copies.get(), kFullScale));
    if (!plugin.mixer) {
        throw std::runtime_error("Cannot create the audio mixer");
    }
    if (cvars != nullptr) {
        plugin.master = motech_cvar_find(cvars, MOTECH_CVAR_S_VOLUME);
        plugin.sfx = motech_cvar_find(cvars, MOTECH_CVAR_S_SFXVOLUME);
        plugin.music = motech_cvar_find(cvars, MOTECH_CVAR_S_MUSICVOLUME);
        plugin.music_on = motech_cvar_find(cvars, kMusicSwitchCvar);
        plugin.sound_on = motech_cvar_find(cvars, kSoundSwitchCvar);
    }
    plugin.table = {&plugin, plugin_play, plugin_stop, plugin_gain, plugin_mix, plugin_hold};
    if (device_open()) {
        a.start_thread();
    }
    return plugin.table;
}

void audio_init(AudioDisc source) {
    AudioState &a = audio();
    a.stop_thread();
    a.disc = source;
    a.inited = true;
    a.stats_logging = dfs::sys::diagnostics().audio_stats;
    a.wav_path = dfs::sys::diagnostics().audio_dump;
    a.dumping = !a.wav_path.empty();
    a.repeatable = a.dumping || dfs::sys::diagnostics().headless;
    register_atexit();
    if (device_open()) {
        a.start_thread();
    }
}

void audio_reset() {
    AudioState &a = audio();
    a.stop_thread();
    a.close_wav();
    sound_clock_reset();
    a.tally = Report{};
    a.published = Report{};
    a.meter = {};
    a.report_due = false;
    {
        // An open device pulls from the ring meanwhile.
        const std::lock_guard<std::mutex> lock(a.mutex);
        a.ring.clear();
        a.ring.reset_counters();
        a.host_queued = a.host_played = 0;
    }
    if (device_open()) {
        a.start_thread();
    }
}

void audio_upload(uint32_t spu_addr, const void *src, size_t size) {
    AudioState &a = audio();
    const std::lock_guard<std::mutex> lock(a.mutex);
    if (!a.thread.joinable()) {
        return; // the next start takes all of SPU RAM
    }
    Upload upload{spu_addr, size, {}};
    if (src != nullptr) {
        const auto *bytes = static_cast<const uint8_t *>(src);
        upload.bytes.assign(bytes, bytes + size);
    }
    a.queue_locked(std::move(upload));
}

bool audio_host_open(const AudioHostDevice *host) {
    if (dfs::sys::diagnostics().headless) {
        return false;
    }
    AudioState &a = audio();
    if (device_open()) {
        return true;
    }
    if (!a.inited) {
        audio_init();
    }
    a.start_thread();
    a.host = host != nullptr ? *host : AudioHostDevice{dfs::sys::audio_open, dfs::sys::audio_poll};
    set_device(a.host.open(static_cast<int>(kAudioRateHz), pull_audio));
    return device_open();
}

bool audio_host_is_open() {
    return device_open();
}

void audio_sync() {
    AudioState &a = audio();
    std::unique_lock<std::mutex> lock(a.mutex);
    if (!a.thread.joinable()) {
        return;
    }
    a.settled_cv.wait(lock, [&] { return a.settled || a.failed; });
}

void audio_shutdown() {
    AudioState &a = audio();
    const bool open = device_open();
    if (a.host.open != nullptr) {
        dfs::sys::audio_close();
        a.host = {};
    }
    if (!open) {
        audio_sync();
    }
    a.stop_thread();
    Report report = collect();
    report.stats.host_open = open;
    set_device(false);
    if (a.report_due && report.stats.frames > 0) {
        print_report("shutdown", report);
        a.report_due = false;
    }
    a.close_wav();
}

void audio_render_frames(int16_t *out_stereo, size_t frames) {
    if (frames > kMaxTickFrames) {
        throw std::invalid_argument("Too many audio frames in one call");
    }
    if (device_open()) {
        throw std::logic_error("Audio frames belong to the playback device while one is open");
    }
    if (!audio().inited) {
        audio_init();
    }
    if (out_stereo != nullptr) {
        std::fill_n(out_stereo, frames * kChannels, int16_t{0}); // what a failed thread leaves
    }
    auto tick = std::make_unique<Tick>();
    tick->frames = frames;
    tick->wait = true;
    tick->capture = out_stereo;
    advance(std::move(tick), true);
    audio_sync();
}

void audio_tick(bool heard) {
    AudioState &a = audio();
    if (!a.inited) {
        audio_init();
    }
    follow_host();
    // The frames this tick owes come from the exact rational cadence, never from a device or wall
    // clock.
    SoundClock &clock = sound_clock();
    auto tick = std::make_unique<Tick>();
    tick->frames = clock.cadence.next();
    if (tick->frames == 0) {
        return;
    }
    tick->stamp = clock.vblank_count + 1;
    tick->dump = true;
    tick->wait = a.repeatable;
    advance(std::move(tick), heard);
    if (!device_open()) {
        audio_sync();
    }
    ++clock.vblank_count;
    if (a.stats_logging && (clock.vblank_count % kStatsTickInterval) == 0u) {
        audio_log_stats("tick");
    }
}

void audio_log_stats(const char *tag) {
    print_report(tag != nullptr ? tag : "stats", collect());
}

const AudioStats &audio_stats() {
    audio().view = collect().stats;
    return audio().view;
}
