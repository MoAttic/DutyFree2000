// SPDX-License-Identifier: GPL-3.0-or-later
/** What the output backends of every platform share: the default device and the playable configs.
 */
#pragma once
#include "motech/audio_options.h"

namespace dfs::sys {
/** The key and the name of the device that follows the system. */
inline constexpr const char *kDefaultDevice = "default";
inline constexpr const char *kDefaultDeviceLabel = "System default";
/** The speaker layouts the game renders: its two channels, or whatever the system makes of them. */
inline constexpr uint32_t kPlayedSpeakers =
    (1u << MOTECH_SPEAKERS_AUTO) | (1u << MOTECH_SPEAKERS_STEREO);

/** MOTECH_OK for a config the game can play on a listed device. The game mixes stereo, so it has
 *  no spatial audio and no surround layout. */
inline int audio_config_status(const MoTechAudioOutputConfig &config) {
    if (config.device == nullptr || config.latency >= MOTECH_AUDIO_LATENCY_COUNT ||
        config.speakers >= MOTECH_SPEAKERS_COUNT) {
        return MOTECH_ERR_INVALID;
    }
    if (config.spatial || (kPlayedSpeakers & (1u << config.speakers)) == 0) {
        return MOTECH_ERR_UNSUPPORTED;
    }
    return MOTECH_OK;
}
} // namespace dfs::sys
