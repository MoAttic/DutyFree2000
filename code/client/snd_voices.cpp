// SPDX-License-Identifier: GPL-3.0-or-later
#include "snd_public.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {
constexpr size_t kSpuRamSize = 2u << 20;
constexpr uint32_t kSpuRamMask = static_cast<uint32_t>(kSpuRamSize - 1);

struct State {
    std::array<std::array<uint32_t, 0x2000>, 2> regs{};
    std::array<std::array<uint32_t, 0x2000>, 2> core_attr{};
    std::array<std::array<uint8_t, 64>, 2> eff_attr{};
    std::array<std::array<SoundVoiceState, 24>, 2> voices{};
    std::array<uint32_t, 2> key_on{}, key_off{}, endx{};
    std::vector<uint8_t> spu_ram = std::vector<uint8_t>(kSpuRamSize, 0);
    uint32_t spu_addr = 0, transfer_size = 0;
    uint32_t stream_volume = 0x3fff3fffu;
    uint32_t stream_position = 0;
    uint64_t stream_epoch = 1;
    std::string stream_track;
    unsigned stream_state = 0; // 0 stopped, 1 paused, 2 playing
} g;

void log_state(const char *scene) {
    if (g.stream_track.find("1027.MSC") != std::string::npos)
        scene = "front-end";
    else if (g.stream_track.find("1015.MSC") != std::string::npos)
        scene = "1935-tomb";
    std::fprintf(stderr,
                 "sound: scene=%s voices=%u spu_addr=0x%x transfer=%u stream=%s state=%u "
                 "volume=0x%x position=%u\n",
                 scene,
                 (unsigned)__builtin_popcount(g.key_on[0]) +
                     (unsigned)__builtin_popcount(g.key_on[1]),
                 g.spu_addr, g.transfer_size, g.stream_track.c_str(), g.stream_state,
                 g.stream_volume, g.stream_position);
}

void set_key_on(unsigned core, uint32_t mask) {
    g.key_on[core] |= mask;
    g.key_off[core] &= ~mask;
    g.endx[core] &= ~mask;
    for (unsigned v = 0; v < 24; ++v) {
        if (mask & (1u << v)) {
            SoundVoiceState &vs = g.voices[core][v];
            vs.active = true;
            ++vs.key_on_seq;
        }
    }
}

void set_key_off(unsigned core, uint32_t mask) {
    g.key_off[core] |= mask;
    g.key_on[core] &= ~mask;
    for (unsigned v = 0; v < 24; ++v) {
        if (mask & (1u << v)) {
            SoundVoiceState &vs = g.voices[core][v];
            vs.active = false;
            ++vs.key_off_seq;
        }
    }
}

void apply_reg_write(uint32_t reg, uint32_t value) {
    unsigned core = reg & 1;
    g.regs[core][(reg & 0x3ffe) >> 1] = value;
    unsigned voice = (reg >> 1) & 31;
    if (voice >= 24)
        return;
    SoundVoiceState &vs = g.voices[core][voice];
    if ((reg & 0xf8c0) == 0x0000) {
        switch ((reg >> 8) & 7) {
        case 0:
            vs.voll = static_cast<uint16_t>(value);
            break;
        case 1:
            vs.volr = static_cast<uint16_t>(value);
            break;
        case 2:
            vs.pitch = static_cast<uint16_t>(value);
            break;
        case 3:
            vs.adsr1 = static_cast<uint16_t>(value);
            break;
        case 4:
            vs.adsr2 = static_cast<uint16_t>(value);
            break;
        default:
            break;
        }
    } else if ((reg & 0xf0c0) == 0x2040) {
        switch ((reg >> 8) & 15) {
        case 0:
            vs.ssa = value & 0x1ffff0u;
            break;
        case 1:
            vs.lsa = value & 0x1ffff0u;
            vs.lsa_set = true;
            break;
        default:
            break;
        }
    }
}

} // namespace

void sound_spu_reset() {
    g.regs = {};
    g.core_attr = {};
    g.eff_attr = {};
    g.voices = {};
    g.key_on = {};
    g.key_off = {};
    g.endx = {};
    g.spu_addr = 0;
    g.transfer_size = 0;
    std::fill(g.spu_ram.begin(), g.spu_ram.end(), 0);
}

void sound_command(uint16_t command, uint16_t reg, uint32_t value) {
    if (command != 2) {
        apply_reg_write(reg, value);
        return;
    }
    const unsigned core = reg & 1;
    g.regs[core][(reg & 0x3ffe) >> 1] = value;
    if ((reg & 0xfffe) == 0x1500)
        set_key_on(core, value);
    if ((reg & 0xfffe) == 0x1600)
        set_key_off(core, value);
}

uint32_t sound_switch(uint16_t reg) {
    const unsigned core = reg & 1;
    switch (reg & 0xfffe) {
    case 0x1500:
        return g.key_on[core];
    case 0x1600:
        return g.key_off[core];
    case 0x1700:
        return g.endx[core];
    default:
        return sound_register(core, reg & 0x3ffe);
    }
}

void sound_set_attr(uint16_t reg, uint32_t value) {
    g.core_attr[reg & 1][(reg & 0x3ffe) >> 1] = value;
}
uint32_t sound_attr(uint16_t reg) {
    return g.core_attr[reg & 1][(reg & 0x3ffe) >> 1];
}
void sound_set_effect(unsigned core, const SoundEffect &effect) {
    g.eff_attr.at(core) = effect;
}
const SoundEffect &sound_effect(unsigned core) {
    return g.eff_attr.at(core);
}
void sound_transfer(uint32_t address, uint32_t size) {
    g.spu_addr = address + size;
    g.transfer_size = size;
}
void sound_transfer_size(uint32_t size) {
    g.transfer_size = size;
}

void sound_track(const char *track) {
    if (track)
        g.stream_track = track;
    g.stream_position = 0;
    g.stream_state = 0;
    ++g.stream_epoch;
}
void sound_play(bool playing) {
    g.stream_state = playing ? 2 : 1;
}
bool sound_volume(uint32_t value) {
    if (g.stream_volume == value)
        return false;
    g.stream_volume = value;
    return true;
}
uint32_t sound_advance() {
    if (!sound_stream_playing())
        return 0;
    ++g.stream_position;
    return 20480;
}

void sound_spu_write(uint32_t spu_addr, const void *src, uint32_t size) {
    if (!src || !size)
        return;
    const uint8_t *p = static_cast<const uint8_t *>(src);
    uint32_t addr = spu_addr & kSpuRamMask;
    uint32_t left = size;
    while (left > 0) {
        uint32_t chunk = std::min<uint32_t>(left, static_cast<uint32_t>(kSpuRamSize - addr));
        std::memcpy(g.spu_ram.data() + addr, p, chunk);
        p += chunk;
        left -= chunk;
        addr = 0;
    }
}

void sound_reset() {
    g = State{};
}
uint32_t sound_voice_keys(unsigned c) {
    return c < 2 ? g.key_on[c] : 0;
}
uint32_t sound_voice_endx(unsigned c) {
    return c < 2 ? g.endx[c] : 0;
}
uint32_t sound_register(unsigned c, unsigned r) {
    return c < 2 && r < 0x4000 ? g.regs[c][(r & 0x3ffe) >> 1] : 0;
}
uint32_t sound_spu_address() {
    return g.spu_addr;
}
bool sound_stream_playing() {
    return g.stream_state == 2;
}
unsigned sound_stream_state() {
    return g.stream_state;
}
uint32_t sound_stream_volume() {
    return g.stream_volume;
}
const char *sound_stream_track() {
    return g.stream_track.c_str();
}
uint64_t sound_stream_epoch() {
    return g.stream_epoch;
}
const uint8_t *sound_spu_ram() {
    return g.spu_ram.data();
}

const SoundVoiceState &sound_voice(unsigned c, unsigned v) {
    static const SoundVoiceState kEmpty{};
    return (c < 2 && v < 24) ? g.voices[c][v] : kEmpty;
}

void sound_voice_ended(unsigned c, unsigned v) {
    if (c >= 2 || v >= 24)
        return;
    g.endx[c] |= (1u << v);
    g.key_on[c] &= ~(1u << v);
    g.voices[c][v].active = false;
}

void sound_core_master_volume(unsigned c, int16_t &left, int16_t &right) {
    if (c >= 2) {
        left = 0;
        right = 0;
        return;
    }
    auto s15 = [](uint32_t v) -> int16_t {
        return static_cast<int16_t>(static_cast<int16_t>((v & 0x7fffu) << 1) >> 1);
    };
    left = s15(g.regs[c][(0x0980u & 0x3ffeu) >> 1]);
    right = s15(g.regs[c][(0x0a80u & 0x3ffeu) >> 1]);
}

void sound_log_state(const char *scene) {
    log_state(scene ? scene : "unknown");
}
