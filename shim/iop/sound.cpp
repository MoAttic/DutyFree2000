// SPDX-License-Identifier: GPL-3.0-or-later
// IOP sound (0x80000701) and STREAM (0x534a4521) RPC adapters.
#include "iop/sound.h"
#include "ee/guest.h"
#include "ee/guest_parts.h"
#include "sys/sys_diagnostics.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
extern "C" {
#include <motech/text.h>
}

namespace {

/** Server id of the sound library remote. */
constexpr uint32_t kSoundServerId = 0x80000701;
/** Server id of the STREAM server. */
constexpr uint32_t kStreamServerId = 0x534a4521;

/** Bytes in one 32 bit argument word. */
constexpr uint32_t kWordBytes = 4;
/** Bytes in one packed sound command. */
constexpr uint32_t kCommandBytes = 8;
/** Offset of the command register inside a packed command. */
constexpr uint32_t kCommandRegOffset = 2;
/** Offset of the command value inside a packed command. */
constexpr uint32_t kCommandValueOffset = 4;
/** Bytes of the effect block exchanged with the guest. */
constexpr size_t kEffectBytes = 64;
/** Bytes of a track path read from the guest, without the terminator. */
constexpr size_t kPathBytes = 64;
/** Bytes of the chunk buffer that moves data to the SPU. */
constexpr size_t kChunkBytes = 4096;
/** Bytes of a message that names an unserved function. */
constexpr size_t kMissingMessageBytes = 100;
#ifdef SOUND_TEST
/** Size of the guest RAM the unit test sees, in bytes. */
constexpr uint32_t kMaxRam = 1u << 20;
#else
/** Size of the guest RAM of the console, in bytes. */
constexpr uint32_t kMaxRam = 0x02000000u;
#endif
/** Mask that folds a guest address into physical RAM. */
constexpr uint32_t kPhysicalMask = 0x1FFFFFFFu;

/** First function of the always-successful low block. */
constexpr uint32_t kFnLowBase = 0x8000;
/** Last function of the always-successful low block. */
constexpr uint32_t kFnLowLast = 0x800f;
/** Function that resets the SPU. */
constexpr uint32_t kFnReset = 0x8000;
/** Function that writes a core register. */
constexpr uint32_t kFnWriteA = 0x8010;
/** Function that writes a core register through the alternate id. */
constexpr uint32_t kFnWriteB = 0x8050;
/** Function that reads a core register. */
constexpr uint32_t kFnReadA = 0x8020;
/** Function that reads a core register through the alternate id. */
constexpr uint32_t kFnReadB = 0x8060;
/** Function that writes a global register. */
constexpr uint32_t kFnGlobalWrite = 0x8030;
/** Function that reads the voice switch. */
constexpr uint32_t kFnSwitch = 0x8040;
/** Function that sets a voice attribute. */
constexpr uint32_t kFnSetAttr = 0x8070;
/** Function that reads a voice attribute. */
constexpr uint32_t kFnGetAttr = 0x8080;
/** First function that answers zero without work. */
constexpr uint32_t kFnZeroA = 0x8090;
/** Second function that answers zero without work. */
constexpr uint32_t kFnZeroB = 0x80a0;
/** First batch function. */
constexpr uint32_t kFnBatchA = 0x80b0;
/** Second batch function. */
constexpr uint32_t kFnBatchB = 0x80c0;
/** Function that starts a block transfer. */
constexpr uint32_t kFnTransfer = 0x80d0;
/** Function that sets the transfer size. */
constexpr uint32_t kFnTransferSize = 0x80e0;
/** Function that sets the effect of core zero. */
constexpr uint32_t kFnEffectSet0 = 0x8130;
/** Function that sets the effect of core one. */
constexpr uint32_t kFnEffectSet1 = 0x8131;
/** Function that gets the effect of core zero. */
constexpr uint32_t kFnEffectGet0 = 0x8140;
/** Function that gets the effect of core one. */
constexpr uint32_t kFnEffectGet1 = 0x8141;
/** Functions that answer zero and need no work. */
constexpr std::array<uint32_t, 8> kZeroFunctions = {0x80f0, 0x8100, 0x8110, 0x8120,
                                                    0x8150, 0x8160, 0x8170, 0xe620};
/** Mask that drops the low bit of a register number. */
constexpr uint32_t kEvenMask = 0xfffe;
/** Global register number of the first state change. */
constexpr uint32_t kRegChangeA = 0x1500;
/** Global register number of the second state change. */
constexpr uint32_t kRegChangeB = 0x1600;
/** Mask that keeps the register offset of a core read. */
constexpr uint32_t kRegisterMask = 0x3ffe;
/** Mask of the low two bits of a transfer mode. */
constexpr uint32_t kModeMask = 3;

/** Mask that selects the family of a STREAM function. */
constexpr uint32_t kStreamFamilyMask = 0xfff0;
/** Family of STREAM functions that open a track by path. */
constexpr uint32_t kStreamOpenFamily = 0x8020;
/** STREAM function that stops the track. */
constexpr uint32_t kStreamStop = 0x7ff0;
/** STREAM function that does nothing. */
constexpr uint32_t kStreamNoop = 0x8000;
/** First STREAM function that does nothing at a low number. */
constexpr uint32_t kStreamNoopLowA = 0x80;
/** Second STREAM function that does nothing at a low number. */
constexpr uint32_t kStreamNoopLowB = 0x81;
/** STREAM function that starts playback. */
constexpr uint32_t kStreamPlayA = 0x8050;
/** STREAM function that starts playback through the alternate id. */
constexpr uint32_t kStreamPlayB = 0x8060;
/** STREAM function that pauses playback. */
constexpr uint32_t kStreamPause = 0x8070;
/** STREAM function that advances the track. */
constexpr uint32_t kStreamAdvance = 0x80e0;
/** STREAM function that closes the track. */
constexpr uint32_t kStreamCloseA = 0x80f0;
/** STREAM function that closes the track through the alternate id. */
constexpr uint32_t kStreamCloseB = 0x30;
/** STREAM function that sets the volume. */
constexpr uint32_t kStreamVolumeA = 0xb0;
/** STREAM function that sets the volume through the alternate id. */
constexpr uint32_t kStreamVolumeB = 0xc0;

/** Count of argument words of a sound call, and the slots the transfer calls read. */
constexpr size_t kArgCount = 5;
constexpr size_t kArgFirst = 0;
constexpr size_t kArgSecond = 1;
constexpr size_t kArgIopAddr = 2;
constexpr size_t kArgSpuAddr = 3;
constexpr size_t kArgSize = 4;

/** One block of IOP memory the guest wrote for the sound library. */
struct IopBlock {
    uint32_t addr = 0;
    std::vector<uint8_t> data;
};
std::vector<IopBlock> iop_blocks;

/** The request of one sound or STREAM call and its outcome. */
struct SoundCall {
    uint32_t fn, send, ssize, recv, rsize;
    bool changed;
    std::array<uint32_t, kArgCount> args{};
};

/** Reads variadic argument i of a sound library call, or zero when the send buffer is short. */
uint32_t sd_arg(uint32_t send, uint32_t ssize, unsigned i) {
    // sceSdRemote packs a pointer word at send+0 and arguments at send+4, send+8, ...
    return ssize >= (i + 2) * kWordBytes ? guest::rd32(send + kWordBytes + i * kWordBytes) : 0;
}

/** Reads argument i of a STREAM call, or zero when the send buffer is short. */
uint32_t stream_arg(uint32_t send, uint32_t ssize, unsigned i) {
    return ssize >= (i + 1) * kWordBytes ? guest::rd32(send + i * kWordBytes) : 0;
}

/** Reports whether the diagnostics ask for sound state lines. */
bool logging() {
    return dfs::sys::diagnostics().sound_log;
}

/** Copies bytes from a recorded IOP block, or from guest RAM when no block holds them. */
bool iop_read(uint32_t addr, void *dst, uint32_t size) {
    if (!size) {
        return true;
    }
    for (const auto &b : iop_blocks) {
        if (addr >= b.addr && (uint64_t)addr + size <= (uint64_t)b.addr + b.data.size()) {
            std::memcpy(dst, b.data.data() + (addr - b.addr), size);
            return true;
        }
    }
    if (g_ram && (addr & kPhysicalMask) + size <= kMaxRam) {
        std::memcpy(dst, ram_ptr(addr), size);
        return true;
    }
    return false;
}

/** Streams a span of IOP memory into SPU memory chunk by chunk, zero filling unreadable bytes. */
void spu_transfer_from_iop(uint32_t iop_addr, uint32_t spu_addr, uint32_t size) {
    if (!size) {
        return;
    }
    std::array<uint8_t, kChunkBytes> tmp{};
    uint32_t off = 0;
    while (off < size) {
        uint32_t chunk = std::min<uint32_t>(static_cast<uint32_t>(tmp.size()), size - off);
        if (!iop_read(iop_addr + off, tmp.data(), chunk)) {
            std::fill_n(tmp.data(), chunk, 0);
        }
        sound_spu_write(spu_addr + off, tmp.data(), chunk);
        off += chunk;
    }
}

/** Decodes one packed command from IOP memory. */
bool read_command(uint32_t addr, SoundCommand &entry) {
    uint8_t bytes[kCommandBytes];
    if (!iop_read(addr, bytes, sizeof bytes)) {
        return false;
    }
    std::memcpy(&entry.type, bytes, kCommandRegOffset);
    std::memcpy(&entry.reg, bytes + kCommandRegOffset, kCommandRegOffset);
    std::memcpy(&entry.value, bytes + kCommandValueOffset, kWordBytes);
    return true;
}

/** Writes the call result word when the receive buffer can hold it. */
void ret(const SoundCall &c, uint32_t value) {
    if (c.recv && c.rsize >= kWordBytes) {
        guest::wr32(c.recv, value);
    }
}

/** Tells whether a function is one of the calls that answer zero and do nothing. */
bool is_zero_function(uint32_t fn) {
    return std::find(kZeroFunctions.begin(), kZeroFunctions.end(), fn) != kZeroFunctions.end();
}

/** Runs the register and voice calls of the sound server. Returns false for any other function. */
bool serve_sound_registers(SoundCall &c, uint32_t a, uint32_t b) {
    switch (c.fn) {
    case kFnWriteA:
    case kFnWriteB:
        sound_command(0, static_cast<uint16_t>(a), b);
        ret(c, b);
        return true;
    case kFnReadA:
    case kFnReadB:
        ret(c, sound_register(a & 1, a & kRegisterMask));
        return true;
    case kFnGlobalWrite:
        sound_command(2, static_cast<uint16_t>(a), b);
        c.changed = (a & kEvenMask) == kRegChangeA || (a & kEvenMask) == kRegChangeB;
        ret(c, b);
        return true;
    case kFnSwitch:
        ret(c, sound_switch(static_cast<uint16_t>(a)));
        return true;
    case kFnSetAttr:
        sound_set_attr(static_cast<uint16_t>(a), b);
        ret(c, b);
        return true;
    case kFnGetAttr:
        ret(c, sound_attr(static_cast<uint16_t>(a)));
        return true;
    default:
        return false;
    }
}

/** Runs the batch and transfer calls of the sound server. Returns false for any other function. */
bool serve_sound_transfers(SoundCall &c) {
    const uint32_t a = c.args[kArgFirst], b = c.args[kArgSecond];
    const uint32_t cc = c.args[kArgIopAddr], d = c.args[kArgSpuAddr];
    const uint32_t e = c.args[kArgSize];
    switch (c.fn) {
    case kFnBatchA:
    case kFnBatchB: {
        uint32_t count = cc ? cc : b;
        sound_batch(count, [a](uint32_t index, SoundCommand &entry) {
            return read_command(a + index * kCommandBytes, entry);
        });
        if (count > 0) {
            c.changed = true;
        }
        ret(c, 0);
        return true;
    }
    case kFnTransfer:
        if ((b & kModeMask) == 0u && e > 0u) {
            spu_transfer_from_iop(cc, d, e);
        }
        sound_transfer(d, e);
        c.changed = true;
        ret(c, e);
        return true;
    case kFnTransferSize:
        sound_transfer_size(d);
        ret(c, d);
        return true;
    default:
        return false;
    }
}

/** Runs the effect block calls of the sound server. Returns false for any other function. */
bool serve_sound_effects(const SoundCall &c, const std::array<uint8_t, kEffectBytes> &in) {
    switch (c.fn) {
    case kFnEffectSet0:
    case kFnEffectSet1:
        sound_set_effect(c.fn & 1, in);
        ret(c, 0);
        return true;
    case kFnEffectGet0:
    case kFnEffectGet1:
        if (c.recv && c.rsize) {
            std::memcpy(ram_ptr(c.recv), sound_effect(c.fn & 1).data(),
                        std::min<size_t>(kEffectBytes, c.rsize));
        }
        return true;
    default:
        return false;
    }
}

/** Answers the calls of the sound server that only reset the chip or return zero. */
bool serve_sound_trivial(SoundCall &c) {
    const bool low = c.fn >= kFnLowBase && c.fn <= kFnLowLast;
    if (c.fn == 0 || low) {
        if (c.fn == kFnReset) {
            sound_spu_reset();
            c.changed = true;
        }
        ret(c, 0);
        return true;
    }
    if (c.fn == kFnZeroA || c.fn == kFnZeroB || is_zero_function(c.fn)) {
        ret(c, 0);
        return true;
    }
    return false;
}

/** Serves one call of the sound library remote. */
bool serve_sound(SoundCall &c) {
    std::array<uint8_t, kEffectBytes> eff_in{};
    const bool effect_set = c.fn == kFnEffectSet0 || c.fn == kFnEffectSet1;
    if (effect_set && c.send && c.ssize) {
        std::memcpy(eff_in.data(), ram_ptr(c.send), std::min<size_t>(kEffectBytes, c.ssize));
    }
    for (size_t i = 0; i < c.args.size(); ++i) {
        c.args[i] = sd_arg(c.send, c.ssize, static_cast<unsigned>(i));
    }
    if (c.recv && c.rsize) {
        std::memset(ram_ptr(c.recv), 0, c.rsize);
    }
    if (serve_sound_trivial(c)) {
        return true;
    }
    return serve_sound_registers(c, c.args[kArgFirst], c.args[kArgSecond]) ||
           serve_sound_transfers(c) || serve_sound_effects(c, eff_in);
}

/** Runs the STREAM calls that start, stop or close a track. Returns false for any other call. */
bool stream_track_call(SoundCall &c) {
    switch (c.fn) {
    case kStreamStop:
        sound_track(nullptr);
        break;
    case kStreamCloseA:
    case kStreamCloseB:
        sound_track("");
        break;
    default:
        return false;
    }
    c.changed = true;
    return true;
}

/** Runs the STREAM calls that play, pause or set the volume. Returns false for any other call. */
bool stream_play_call(SoundCall &c, uint32_t value, uint32_t *result) {
    switch (c.fn) {
    case kStreamNoop:
    case kStreamNoopLowA:
    case kStreamNoopLowB:
        return true;
    case kStreamPlayA:
    case kStreamPlayB:
        sound_play(true);
        c.changed = true;
        return true;
    case kStreamPause:
        sound_play(false);
        c.changed = true;
        return true;
    case kStreamAdvance:
        *result = sound_advance();
        return true;
    case kStreamVolumeA:
    case kStreamVolumeB:
        c.changed = sound_volume(value);
        return true;
    default:
        return false;
    }
}

/** Serves one call of the STREAM server. */
bool serve_stream(SoundCall &c) {
    std::array<char, kPathBytes + 1> path{};
    uint32_t value = 0;
    const bool opens = (c.fn & kStreamFamilyMask) == kStreamOpenFamily;
    if (opens) {
        if (c.send && c.ssize) {
            std::memcpy(path.data(), ram_ptr(c.send), std::min<size_t>(kPathBytes, c.ssize));
        }
    } else {
        value = stream_arg(c.send, c.ssize, 0);
    }
    if (c.recv && c.rsize) {
        std::memset(ram_ptr(c.recv), 0, c.rsize);
    }
    uint32_t result = 0;
    if (opens) {
        sound_track(path.data());
        c.changed = true;
    } else if (!stream_track_call(c) && !stream_play_call(c, value, &result)) {
        return false;
    }
    ret(c, result);
    return true;
}

/** Tells whether an id is the sound or the STREAM server. */
bool is_sound_id(uint32_t id) {
    return id == kSoundServerId || id == kStreamServerId;
}

} // namespace

void sound_iop_write(uint32_t iop_addr, const void *src, uint32_t size) {
    if (!src || !size) {
        return;
    }
    for (auto &b : iop_blocks) {
        if (iop_addr >= b.addr && (uint64_t)iop_addr + size <= (uint64_t)b.addr + b.data.size()) {
            std::memcpy(b.data.data() + (iop_addr - b.addr), src, size);
            return;
        }
        if (b.addr == iop_addr) {
            b.data.resize(size);
            std::memcpy(b.data.data(), src, size);
            return;
        }
        if (iop_addr >= b.addr && iop_addr < b.addr + b.data.size()) {
            b.data.resize((iop_addr - b.addr) + size);
            std::memcpy(b.data.data() + (iop_addr - b.addr), src, size);
            return;
        }
    }
    IopBlock b;
    b.addr = iop_addr;
    b.data.resize(size);
    std::memcpy(b.data.data(), src, size);
    iop_blocks.push_back(std::move(b));
}

void sound_reset_state() {
    iop_blocks.clear();
    sound_reset();
}

bool sound_serve(const IopCall &rpc) {
    const uint32_t id = rpc.id;
    if (!is_sound_id(id)) {
        return false;
    }
    SoundCall call{rpc.fn, rpc.send, rpc.ssize, rpc.recv, rpc.rsize, false};
    const bool ok = id == kSoundServerId ? serve_sound(call) : serve_stream(call);
    if (!ok) {
        char b[kMissingMessageBytes];
        motech_text_message(b, sizeof b, "sound server 0x%08x function 0x%x not served", id,
                            rpc.fn);
        shim_missing(b);
    }
    if (logging() && call.changed) {
        sound_log_state(id == kSoundServerId ? "rpc" : "stream");
    }
    guest::complete_rpc(rpc.endfn, rpc.endarg);
    return true;
}

void walk_iop_sound(dfs::guest::StateIo &io) {
    dfs::guest::walk_list(io, iop_blocks, [](dfs::guest::StateIo &at, IopBlock &b) {
        at.value(b.addr);
        dfs::guest::walk_bytes(at, b.data);
    });
}
