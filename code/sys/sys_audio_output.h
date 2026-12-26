// SPDX-License-Identifier: GPL-3.0-or-later
/** What the output backends of every platform share: the default device, the playable configs and
 *  the MoTech output stage that the finished stereo mix passes before the device.
 */
#pragma once
#include "sys_motech.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>

extern "C" {
#include <motech/audio_spatial.h>
}

namespace dfs::sys {
/** The key and the name of the device that follows the system. */
inline constexpr const char *kDefaultDevice = "default";
inline constexpr const char *kDefaultDeviceLabel = "System default";
/** The channels of the mix, and of 5.1 and 7.1. */
inline constexpr uint32_t kMixChannels = 2;
inline constexpr uint32_t kSurround51Channels = 6;
inline constexpr uint32_t kSurround71Channels = 8;

/** The mask of the layouts a device of this many channels can play, where 0 is a device nobody
 *  asked yet. */
inline uint32_t layouts_for_channels(uint32_t device_channels) {
    uint32_t layouts = (1u << MOTECH_SPEAKERS_AUTO) | (1u << MOTECH_SPEAKERS_HEADPHONES) |
                       (1u << MOTECH_SPEAKERS_STEREO);
    if (device_channels == 0 || device_channels >= kSurround51Channels) {
        layouts |= 1u << MOTECH_SPEAKERS_SURROUND51;
    }
    if (device_channels == 0 || device_channels >= kSurround71Channels) {
        layouts |= 1u << MOTECH_SPEAKERS_SURROUND71;
    }
    return layouts;
}

/** The layout of the output stage for a valid config. Spatial audio off passes the stereo mix on.
 *  On, it feeds two channels across the head and spreads over 5.1 or 7.1. AUTO follows the device.
 *  MOTECH_SPEAKERS_COUNT when the device has a channel count that spatial audio cannot use. */
inline uint32_t audio_stage_layout(const MoTechAudioOutputConfig &config,
                                   uint32_t device_channels) {
    if (!config.spatial) {
        return MOTECH_SPEAKERS_STEREO;
    }
    if (config.speakers == MOTECH_SPEAKERS_SURROUND51 ||
        config.speakers == MOTECH_SPEAKERS_SURROUND71) {
        return config.speakers;
    }
    if (config.speakers != MOTECH_SPEAKERS_AUTO || device_channels == 0 ||
        device_channels == kMixChannels) {
        return MOTECH_SPEAKERS_HEADPHONES;
    }
    if (device_channels == kSurround51Channels) {
        return MOTECH_SPEAKERS_SURROUND51;
    }
    return device_channels == kSurround71Channels ? MOTECH_SPEAKERS_SURROUND71
                                                  : MOTECH_SPEAKERS_COUNT;
}

/** MOTECH_OK for a config the game can play on a device of this many channels. */
inline int audio_config_status(const MoTechAudioOutputConfig &config, uint32_t device_channels) {
    if (config.device == nullptr || config.latency >= MOTECH_AUDIO_LATENCY_COUNT ||
        config.speakers >= MOTECH_SPEAKERS_COUNT) {
        return MOTECH_ERR_INVALID;
    }
    if ((layouts_for_channels(device_channels) & (1u << config.speakers)) == 0 ||
        audio_stage_layout(config, device_channels) == MOTECH_SPEAKERS_COUNT) {
        return MOTECH_ERR_UNSUPPORTED;
    }
    return MOTECH_OK;
}

/** The MoTech output stage of one stream, over its 16 bit frames. Open it before the stream starts
 *  and close it after the stream stopped. */
class AudioStage {
  public:
    /** Makes a stage for a MoTechSpeakerLayout at a rate, and false when MoTech refuses it. */
    bool open(uint32_t layout, uint32_t rate) {
        MoTechSpatialOutput *made = nullptr;
        const int status = motech_spatial_output_create(layout, rate, &made);
        output_.reset(made);
        return status == MOTECH_OK;
    }
    /** Frees the stage. */
    void close() {
        output_.reset();
    }
    /** The channels of each frame the stage writes, 0 while it is closed. */
    size_t channels() const {
        return motech_spatial_output_channels(output_.get());
    }
    /** Shapes stereo frames into frames of channels() samples. False when MoTech refuses. */
    bool apply(const int16_t *stereo, int16_t *out, size_t frames) {
        const size_t wide = channels();
        for (size_t done = 0; done < frames;) {
            const size_t count = std::min(frames - done, kBlock);
            for (size_t i = 0; i < count * kMixChannels; ++i) {
                mix_[i] = static_cast<float>(stereo[done * kMixChannels + i]) / kScale;
            }
            if (motech_spatial_output_apply(output_.get(), mix_.data(), shaped_.data(), count) <
                0) {
                return false;
            }
            for (size_t i = 0; i < count * wide; ++i) {
                const auto sample = static_cast<int32_t>(std::lrintf(shaped_[i] * kScale));
                out[done * wide + i] = static_cast<int16_t>(std::clamp(sample, kLowest, kHighest));
            }
            done += count;
        }
        return true;
    }

  private:
    /** The frames shaped at a time. */
    static constexpr size_t kBlock = 512;
    /** Full scale of a 16 bit sample, so a mix passed on keeps every bit. */
    static constexpr float kScale = 32768.0f;
    static constexpr int32_t kLowest = INT16_MIN;
    static constexpr int32_t kHighest = INT16_MAX;
    /** Frees a MoTech stage. */
    struct Destroy {
        /** Destroys the stage and its delay. */
        void operator()(MoTechSpatialOutput *output) const {
            motech_spatial_output_destroy(output);
        }
    };
    std::unique_ptr<MoTechSpatialOutput, Destroy> output_;
    std::array<float, kBlock * kMixChannels> mix_{};
    std::array<float, kBlock * kSurround71Channels> shaped_{};
};
} // namespace dfs::sys
