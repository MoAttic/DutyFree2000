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
/** Stereo 16 bit frames take this many bytes each. */
constexpr int kBytesPerFrame = 4;
/** The most frames one pull fills, which sizes the stack buffer. */
constexpr int kPullFrames = 1024;
constexpr int kChannels = 2;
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
};

/** The one output of the process. The main thread alone changes it. */
struct Output {
    std::vector<Listed> listed;
    bool stale = true;
    std::string key = kDefaultDevice;
    uint32_t speakers = MOTECH_SPEAKERS_AUTO;
    uint32_t latency = MOTECH_AUDIO_LATENCY_BALANCED;
    int rate = 0;
    SDL_AudioStream *stream = nullptr;
    /** The device the stream was asked for. */
    SDL_AudioDeviceID asked = 0;
};

/** Built on first use and never destroyed, so the close at exit always finds it. */
Output &output() {
    static Output *const instance = new Output;
    return *instance;
}

std::atomic<void (*)(int16_t *, size_t)> consume{nullptr};
std::atomic<bool> muted{false};

/** Feeds the SDL stream from the pull function in chunks until the request is met. A muted output
 *  still pulls, so every voice keeps playing. */
void SDLCALL fill_stream(void *, SDL_AudioStream *stream, int bytes, int) {
    auto fn = consume.load(std::memory_order_acquire);
    if (!fn) {
        return;
    }
    int16_t samples[kPullFrames * kChannels];
    while (bytes > 0) {
        const int frames = std::min(kPullFrames, (bytes + kBytesPerFrame - 1) / kBytesPerFrame);
        fn(samples, static_cast<size_t>(frames));
        if (muted.load(std::memory_order_acquire)) {
            std::memset(samples, 0, static_cast<size_t>(frames) * kBytesPerFrame);
        }
        if (!SDL_PutAudioStreamData(stream, samples, frames * kBytesPerFrame)) {
            break;
        }
        bytes -= frames * kBytesPerFrame;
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

/** Lists the default device and then every output the system names now. A process without a
 *  window or an open output, such as the settings read of the boot, gets the default alone and
 *  starts no sound system for it. */
const std::vector<Listed> &listed() {
    Output &out = output();
    if (!out.stale) {
        return out.listed;
    }
    out.listed = {{SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, kDefaultDevice}};
    const bool hosted = SDL_WasInit(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0;
    if (hosted && SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        int count = 0;
        SDL_AudioDeviceID *ids = SDL_GetAudioPlaybackDevices(&count);
        for (int i = 0; ids != nullptr && i < count; ++i) {
            const std::string name = key_of(SDL_GetAudioDeviceName(ids[i]));
            std::string key = name;
            for (int twin = 2; used(out.listed, key); ++twin) {
                key = name + " #" + std::to_string(twin);
            }
            out.listed.push_back({ids[i], std::move(key)});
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
}

/** Opens and starts a stream on the chosen device with the block of the chosen buffer mode. */
bool start_stream() {
    Output &out = output();
    const Listed *device = find(out.key);
    if (device == nullptr) {
        return false;
    }
    const std::string frames = std::to_string(kBlockFrames[out.latency]);
    (void)SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, frames.c_str());
    const SDL_AudioSpec spec{SDL_AUDIO_S16, kChannels, out.rate};
    out.asked = device->id;
    out.stream = SDL_OpenAudioDeviceStream(out.asked, &spec, fill_stream, nullptr);
    if (out.stream == nullptr) {
        return false;
    }
    if (SDL_ResumeAudioStreamDevice(out.stream)) {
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

/** The layouts the game renders. */
uint32_t speaker_layouts(void *) {
    return kPlayedSpeakers;
}

/** Takes a config, and opens a running output anew when its device or block changed. A refused
 *  config leaves the previous output playing. */
int apply(void *, const MoTechAudioOutputConfig *config) {
    if (config == nullptr) {
        return MOTECH_ERR_INVALID;
    }
    if (const int status = audio_config_status(*config); status != MOTECH_OK) {
        return status;
    }
    if (find(config->device) == nullptr) {
        return MOTECH_ERR_NOT_FOUND;
    }
    Output &out = output();
    const std::string prior_key = out.key;
    const uint32_t prior_latency = out.latency;
    const bool reopen =
        out.stream != nullptr && (prior_key != config->device || prior_latency != config->latency);
    out.speakers = config->speakers;
    out.key = config->device;
    out.latency = config->latency;
    if (!reopen) {
        return MOTECH_OK;
    }
    stop_stream();
    if (start_stream()) {
        return MOTECH_OK;
    }
    out.key = prior_key;
    out.latency = prior_latency;
    (void)start_stream();
    return MOTECH_ERR_IO;
}

/** Silences the output or lets it be heard. */
int set_muted(void *, bool on) {
    muted.store(on, std::memory_order_release);
    return MOTECH_OK;
}

/** Moves a running output to the default device. */
void follow_default() {
    stop_stream();
    output().key = kDefaultDevice;
    (void)start_stream();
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
    if (find(out.key) == nullptr) {
        out.key = kDefaultDevice;
    }
    return {out.key.c_str(), out.speakers, false, out.latency};
}

/** Closes the stream and drops the pull function so no callback runs after it returns. */
void audio_close() {
    stop_stream();
    if (consume.exchange(nullptr, std::memory_order_acq_rel) != nullptr) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
}

/** Opens the chosen device at a rate with the pull function, and false when it cannot. */
bool audio_open(int rate, void (*pull)(int16_t *, size_t)) {
    if (rate <= 0 || !pull) {
        return false;
    }
    audio_close();
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        return false;
    }
    Output &out = output();
    out.rate = rate;
    out.stale = true;
    (void)audio_opened();
    consume.store(pull, std::memory_order_release);
    if (start_stream()) {
        return true;
    }
    audio_close();
    return false;
}

/** Lists the devices anew after a change, and moves off a chosen device that was removed. */
void audio_event(const SDL_Event &event) {
    if ((event.type != SDL_EVENT_AUDIO_DEVICE_ADDED &&
         event.type != SDL_EVENT_AUDIO_DEVICE_REMOVED) ||
        event.adevice.recording) {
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
