// SPDX-License-Identifier: GPL-3.0-or-later
// The split of a sound chip voice through the MoTech voice render: its levels apply at once, keep
// their phase and add onto the bus.
#include "client/snd_voice.h"
#include "dfs_check.h"
#include <array>
#include <span>

namespace {
using dfs::client::StereoLevel;
using dfs::client::VoiceSplit;
constexpr std::array<float, 4> kMono = {1000.0f, -2000.0f, 0.5f, 32767.0f};
using Bus = std::array<StereoLevel, kMono.size()>;

/** True when every frame of a bus is the mono samples at these levels, to the bit. */
bool holds(const Bus &bus, float left, float right) {
    for (size_t f = 0; f < bus.size(); ++f) {
        if (bus[f].left != kMono[f] * left || bus[f].right != kMono[f] * right) {
            return false;
        }
    }
    return true;
}

void levels_split_a_voice_and_keep_their_phase() {
    VoiceSplit split;
    Bus bus{};
    split.add(kMono, {0.5f, -0.25f}, bus);
    CHECK(holds(bus, 0.5f, -0.25f));
    bus = {};
    split.add(kMono, {-1.5f, 0.0f}, bus);
    CHECK(holds(bus, -1.5f, 0.0f));
}

void new_levels_apply_at_once() {
    VoiceSplit split;
    Bus first{}, second{};
    split.add(kMono, {1.0f, 1.0f}, first);
    split.add(kMono, {0.25f, 0.125f}, second);
    CHECK(holds(second, 0.25f, 0.125f));
}

void voices_add_up_on_the_bus() {
    VoiceSplit split;
    Bus bus{};
    split.add(kMono, {0.5f, 0.25f}, bus);
    split.add(kMono, {0.25f, 0.25f}, bus);
    CHECK(holds(bus, 0.75f, 0.5f));
}

void blocks_join_as_one() {
    VoiceSplit split;
    Bus bus{};
    const std::span<const float> mono{kMono};
    const std::span<StereoLevel> whole{bus};
    split.add(mono.first(1), {0.5f, 0.75f}, whole.first(1));
    split.add(mono.subspan(1), {0.5f, 0.75f}, whole.subspan(1));
    CHECK(holds(bus, 0.5f, 0.75f));
    split.add({}, {1.0f, 1.0f}, {});
    CHECK(holds(bus, 0.5f, 0.75f));
}
} // namespace

int main() {
    test_begin();
    levels_split_a_voice_and_keep_their_phase();
    new_levels_apply_at_once();
    voices_add_up_on_the_bus();
    blocks_join_as_one();
    return test_finish();
}
