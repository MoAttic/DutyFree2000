// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_audio_output.h"
#include "sys_internal.h"
#include "sys_public.h"
#ifdef TS_WITH_SDL
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <string>
#include <vector>

namespace dfs::sys {
namespace {
/** The most frames one pull fills, which sizes the stack buffer. */
constexpr int kPullFrames = 1024;
/** The device block of each buffer mode in frames, from low delay to safe. The middle one is what
 *  SDL picks by itself at the rate of the game. */
constexpr std::array<int, MOTECH_AUDIO_LATENCY_COUNT> kBlockFrames = {256, 1024, 2048};
/** The bytes kept free in a device key for the number of a second device of one name. */
constexpr size_t kNumberBytes = 8;
/** The most bytes of the name in a device key. */
constexpr size_t kKeyBytes = MOTECH_AUDIO_OPTION_TEXT_MAX - kNumberBytes;

/** One listed output. */
struct Listed {
    SDL_AudioDeviceID id;
    std::string key;
    /** The channels of the device, 0 while no sound system ran to ask. */
    uint32_t channels;
};

/** The one output of the process. The main thread alone changes it. */
struct Output {
    std::vector<Listed> listed;
    bool stale = true;
    std::string key = kDefaultDevice;
    uint32_t speakers = MOTECH_SPEAKERS_AUTO;
    bool spatial = false;
    uint32_t latency = MOTECH_AUDIO_LATENCY_BALANCED;
    int rate = 0;
    /** True while the output holds the sound system open, which then tells of new devices. */
    bool system = false;
    SDL_AudioStream *stream = nullptr;
    /** The device the stream was asked for. */
    SDL_AudioDeviceID asked = 0;
    /** Shapes what the stream plays. The device callback alone uses it while the stream lives. */
    AudioStage stage;
};

/** Built on first use and never destroyed, so the close at exit always finds it. */
Output &output() {
    static Output *const instance = new Output;
    return *instance;
}

/** The pull function from open to close. It says that the game wants to play, stream or not. */
std::atomic<void (*)(int16_t *, size_t)> consume{nullptr};
/** True while a stream plays. */
std::atomic<bool> live{false};
std::atomic<bool> muted{false};

/** Feeds the SDL stream from the pull function through the output stage in chunks until the
 *  request is met. A muted output still pulls, so every voice keeps playing. */
void SDLCALL fill_stream(void *context, SDL_AudioStream *stream, int bytes, int) {
    auto fn = consume.load(std::memory_order_acquire);
    if (!fn) {
        return;
    }
    AudioStage &stage = *static_cast<AudioStage *>(context);
    int16_t samples[kPullFrames * kMixChannels];
    int16_t shaped[kPullFrames * kSurround71Channels];
    const int frame_bytes = static_cast<int>(stage.channels() * sizeof(int16_t));
    while (bytes > 0) {
        const int frames = std::min(kPullFrames, (bytes + frame_bytes - 1) / frame_bytes);
        fn(samples, static_cast<size_t>(frames));
        if (!stage.apply(samples, shaped, static_cast<size_t>(frames))) {
            break;
        }
        if (muted.load(std::memory_order_acquire)) {
            std::memset(shaped, 0, static_cast<size_t>(frames) * static_cast<size_t>(frame_bytes));
        }
        if (!SDL_PutAudioStreamData(stream, shaped, frames * frame_bytes)) {
            break;
        }
        bytes -= frames * frame_bytes;
    }
}

/** Turns the name of a device into a key that the settings file can hold. */
std::string key_of(const char *name) {
    std::string key = name != nullptr && name[0] != '\0' ? name : "Unnamed output";
    std::replace_if(
        key.begin(), key.end(), [](char c) { return c == '"' || c == '\r' || c == '\n'; }, '\'');
    key.resize(std::min(key.size(), kKeyBytes));
    return key;
}

/** True when a listed output already has the key. */
bool used(const std::vector<Listed> &listed, const std::string &key) {
    return std::any_of(listed.begin(), listed.end(),
                       [&](const Listed &one) { return one.key == key; });
}

/** The channels a device plays, 0 when the system does not say. */
uint32_t channels_of(SDL_AudioDeviceID id) {
    SDL_AudioSpec spec{};
    return SDL_GetAudioDeviceFormat(id, &spec, nullptr) ? static_cast<uint32_t>(spec.channels) : 0;
}

/** Lists the default device and then every output the system names now. A process without a
 *  window or an open output, such as the settings read of the boot, gets the default alone and
 *  starts no sound system for it. */
const std::vector<Listed> &listed() {
    Output &out = output();
    if (!out.stale) {
        return out.listed;
    }
    out.listed = {{SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, kDefaultDevice, 0}};
    const bool hosted = SDL_WasInit(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0;
    if (hosted && SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        out.listed.front().channels = channels_of(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
        int count = 0;
        SDL_AudioDeviceID *ids = SDL_GetAudioPlaybackDevices(&count);
        for (int i = 0; ids != nullptr && i < count; ++i) {
            const std::string name = key_of(SDL_GetAudioDeviceName(ids[i]));
            std::string key = name;
            for (int twin = 2; used(out.listed, key); ++twin) {
                key = name + " #" + std::to_string(twin);
            }
            out.listed.push_back({ids[i], std::move(key), channels_of(ids[i])});
        }
        SDL_free(ids);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
    out.stale = !hosted;
    return out.listed;
}

/** The listed output of a key, or null when it is gone. */
const Listed *find(const std::string &key) {
    const auto &all = listed();
    const auto at =
        std::find_if(all.begin(), all.end(), [&](const Listed &one) { return one.key == key; });
    return at == all.end() ? nullptr : &*at;
}

/** Destroys the stream, after which no callback runs. */
void stop_stream() {
    Output &out = output();
    if (out.stream != nullptr) {
        SDL_DestroyAudioStream(out.stream);
    }
    out.stream = nullptr;
    out.stage.close();
    live.store(false, std::memory_order_release);
}

/** Opens the sound system once, and false when the host has none now. */
bool start_system() {
    Output &out = output();
    if (!out.system && SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        out.system = true;
        out.stale = true;
    }
    return out.system;
}

/** How the chosen output is to be opened. */
MoTechAudioOutputConfig chosen() {
    const Output &out = output();
    return {out.key.c_str(), out.speakers, out.spatial, out.latency};
}

/** Opens and starts a stream on the chosen device with the block of the chosen buffer mode and the
 *  output stage of the chosen layout. */
bool start_stream() {
    Output &out = output();
    const Listed *device = start_system() ? find(out.key) : nullptr;
    if (device == nullptr) {
        return false;
    }
    out.asked = device->id;
    if (!out.stage.open(audio_stage_layout(chosen(), device->channels),
                        static_cast<uint32_t>(out.rate))) {
        return false;
    }
    const std::string frames = std::to_string(kBlockFrames[out.latency]);
    (void)SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, frames.c_str());
    const SDL_AudioSpec spec{SDL_AUDIO_S16, static_cast<int>(out.stage.channels()), out.rate};
    out.stream = SDL_OpenAudioDeviceStream(out.asked, &spec, fill_stream, &out.stage);
    if (out.stream == nullptr) {
        out.stage.close();
        return false;
    }
    if (SDL_ResumeAudioStreamDevice(out.stream)) {
        live.store(true, std::memory_order_release);
        return true;
    }
    stop_stream();
    return false;
}

/** The number of listed outputs. */
size_t device_count(void *) {
    return listed().size();
}

/** The saved key of one output. */
const char *device_key(void *, size_t index) {
    const auto &all = listed();
    return index < all.size() ? all[index].key.c_str() : nullptr;
}

/** The shown name of one output, which is its key but for the default. */
const char *device_label(void *, size_t index) {
    return index == 0 ? kDefaultDeviceLabel : device_key(nullptr, index);
}

/** The layouts the chosen device can play. */
uint32_t speaker_layouts(void *) {
    const Listed *device = find(output().key);
    return layouts_for_channels(device != nullptr ? device->channels : 0);
}

/** Takes a config, and opens a wanted output anew when anything about the stream changed or when
 *  none plays. A refused config leaves the previous output playing. */
int apply(void *, const MoTechAudioOutputConfig *config) {
    if (config == nullptr || config->device == nullptr) {
        return MOTECH_ERR_INVALID;
    }
    const Listed *device = find(config->device);
    const uint32_t channels = device != nullptr ? device->channels : 0;
    if (const int status = audio_config_status(*config, channels); status != MOTECH_OK) {
        return status;
    }
    if (device == nullptr) {
        return MOTECH_ERR_NOT_FOUND;
    }
    Output &out = output();
    const std::string prior_key = out.key;
    const uint32_t prior_speakers = out.speakers;
    const bool prior_spatial = out.spatial;
    const uint32_t prior_latency = out.latency;
    const bool layout_changed = prior_speakers != config->speakers ||
                                prior_spatial != config->spatial ||
                                prior_latency != config->latency;
    const bool changed = prior_key != config->device || layout_changed;
    const bool wanted = consume.load(std::memory_order_acquire) != nullptr;
    const bool stale = changed || out.stream == nullptr;
    const bool reopen = wanted && stale;
    out.speakers = config->speakers;
    out.spatial = config->spatial;
    out.key = config->device;
    out.latency = config->latency;
    if (!reopen) {
        return MOTECH_OK;
    }
    stop_stream();
    // The config as it was is no refusal, even while no device can play it.
    if (start_stream() || !changed) {
        return MOTECH_OK;
    }
    out.key = prior_key;
    out.speakers = prior_speakers;
    out.spatial = prior_spatial;
    out.latency = prior_latency;
    (void)start_stream();
    return MOTECH_ERR_IO;
}

/** Silences the output or lets it be heard. */
int set_muted(void *, bool on) {
    muted.store(on, std::memory_order_release);
    return MOTECH_OK;
}
} // namespace

const MoTechAudioOutputApi &audio_output() {
    static const MoTechAudioOutputApi api{nullptr,         device_count, device_key, device_label,
                                          speaker_layouts, apply,        set_muted};
    return api;
}

MoTechAudioOutputConfig audio_opened() {
    Output &out = output();
    // A device that is gone plays nowhere, so the next open uses the default.
    const Listed *device = find(out.key);
    if (device == nullptr) {
        out.key = kDefaultDevice;
        device = find(out.key);
    }
    // A layout the device cannot play goes back to plain stereo. The options table still holds the
    // saved value and reports why it is not live.
    if (audio_config_status(chosen(), device->channels) != MOTECH_OK) {
        out.speakers = MOTECH_SPEAKERS_AUTO;
        out.spatial = false;
    }
    return chosen();
}

/** Closes the stream and drops the pull function so no callback runs after it returns. */
void audio_close() {
    stop_stream();
    consume.store(nullptr, std::memory_order_release);
    Output &out = output();
    if (out.system) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
    out.system = false;
}

/** Asks for the chosen device at a rate with the pull function, and false when it plays nothing
 * yet. The sound system stays open then, so it tells of a device that comes. */
bool audio_open(int rate, void (*pull)(int16_t *, size_t)) {
    if (rate <= 0 || !pull) {
        return false;
    }
    audio_close();
    output().rate = rate;
    consume.store(pull, std::memory_order_release);
    if (!start_system()) {
        return false;
    }
    (void)audio_opened();
    return start_stream();
}

/** SDL tells of new devices by events, so there is nothing to try here. */
bool audio_poll() {
    return live.load(std::memory_order_acquire);
}

namespace {
/** Moves a wanted output to the default device, which may play fewer layouts. */
void follow_default() {
    stop_stream();
    output().key = kDefaultDevice;
    (void)audio_opened();
    (void)start_stream();
}
} // namespace

/** Lists the devices anew after a change, moves off a chosen device that was removed, and starts an
 *  output that is wanted and does not play. */
void audio_event(const SDL_Event &event) {
    const bool unrelated =
        event.type != SDL_EVENT_AUDIO_DEVICE_ADDED && event.type != SDL_EVENT_AUDIO_DEVICE_REMOVED;
    if (unrelated || event.adevice.recording) {
        return;
    }
    Output &out = output();
    out.stale = true;
    if (!consume.load(std::memory_order_acquire)) {
        return;
    }
    const bool lost =
        event.type == SDL_EVENT_AUDIO_DEVICE_REMOVED && event.adevice.which == out.asked;
    if (lost || out.stream == nullptr) {
        follow_default();
    }
}
} // namespace dfs::sys
#endif
