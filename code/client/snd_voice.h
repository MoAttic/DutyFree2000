// SPDX-License-Identifier: GPL-3.0-or-later
// The left and right of one sound chip voice, through the MoTech voice render.
#pragma once
#include "snd_public.h"
#include "snd_ring.h"
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <span>
#include <vector>

extern "C" {
#include <motech/audio_spatial.h>
}

namespace dfs::client {
/** Splits mono voices over a stereo bus at the levels of their volume registers. */
class VoiceSplit {
  public:
    /** Adds a voice to the bus, which holds as many frames as the mono samples. The gains apply at
     *  once, as the registers of the chip do, and a gain below zero turns the phase of its side. */
    void add(std::span<const float> mono, const StereoLevel &gain, std::span<StereoLevel> bus) {
        split_.assign(mono.size() * kSides, 0.0f);
        // MoTech takes magnitudes, so each side takes its sign back below.
        const float left = std::abs(gain.left), right = std::abs(gain.right);
        const MoTechSpatialPlacement placement{.listener = 0,
                                               .distance = 0.0f,
                                               .azimuth = 0.0f,
                                               .elevation = 0.0f,
                                               .focus = 1.0f,
                                               .attenuation = 1.0f,
                                               .cutoff_hz = INFINITY,
                                               .left = left,
                                               .right = right,
                                               .gain = 0.0f,
                                               .pan = 0.0f};
        const MoTechSpatialBlock block{.mono = mono.data(),
                                       .bus = split_.data(),
                                       .frames = mono.size(),
                                       .sample_rate = kAudioRateHz,
                                       .layout = MOTECH_SPEAKERS_STEREO};
        // A fresh voice starts at its placement with no glide.
        MoTechSpatialVoice voice{};
        if (motech_spatial_voice_render(&voice, &placement, &block, nullptr) !=
            static_cast<int>(mono.size())) {
            std::abort();
        }
        const float left_sign = std::copysign(1.0f, gain.left);
        const float right_sign = std::copysign(1.0f, gain.right);
        for (size_t f = 0; f < bus.size() && f < mono.size(); ++f) {
            bus[f].left += split_[f * kSides] * left_sign;
            bus[f].right += split_[f * kSides + 1] * right_sign;
        }
    }

  private:
    static constexpr size_t kSides = 2;
    std::vector<float> split_;
};
} // namespace dfs::client
