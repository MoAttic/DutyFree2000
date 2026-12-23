// SPDX-License-Identifier: GPL-3.0-or-later
// IOP sound (0x80000701) and STREAM (0x534a4521) RPC adapters.
#include "iop/sound.h"
#include "ee/guest.h"
#include "sys/sys_diagnostics.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {
struct IopBlock {
    uint32_t addr = 0;
    std::vector<uint8_t> data;
};
std::vector<IopBlock> iop_blocks;

// sceSdRemote packs a pointer word at send+0 and variadic arguments at send+4, send+8, ...
uint32_t sd_arg(uint32_t send, uint32_t ssize, unsigned i) {
    return ssize >= (i + 2) * 4 ? guest::rd32(send + 4 + i * 4) : 0;
}
uint32_t stream_arg(uint32_t send, uint32_t ssize, unsigned i) {
    return ssize >= (i + 1) * 4 ? guest::rd32(send + i * 4) : 0;
}
bool logging() {
    return dfs::sys::diagnostics().sound_log;
}

bool iop_read(uint32_t addr, void *dst, uint32_t size) {
    if (!size)
        return true;
    for (const auto &b : iop_blocks) {
        if (addr >= b.addr && (uint64_t)addr + size <= (uint64_t)b.addr + b.data.size()) {
            std::memcpy(dst, b.data.data() + (addr - b.addr), size);
            return true;
        }
    }
#ifdef SOUND_TEST
    constexpr uint32_t kMaxRam = 1u << 20;
#else
    constexpr uint32_t kMaxRam = 0x02000000u;
#endif
    if (g_ram && (addr & 0x1FFFFFFFu) + size <= kMaxRam) {
        std::memcpy(dst, ram_ptr(addr), size);
        return true;
    }
    return false;
}

void spu_transfer_from_iop(uint32_t iop_addr, uint32_t spu_addr, uint32_t size) {
    if (!size)
        return;
    std::array<uint8_t, 4096> tmp{};
    uint32_t off = 0;
    while (off < size) {
        uint32_t chunk = std::min<uint32_t>(static_cast<uint32_t>(tmp.size()), size - off);
        if (!iop_read(iop_addr + off, tmp.data(), chunk))
            std::fill_n(tmp.data(), chunk, 0);
        sound_spu_write(spu_addr + off, tmp.data(), chunk);
        off += chunk;
    }
}

bool read_command(uint32_t addr, SoundCommand &entry) {
    uint8_t bytes[8];
    if (!iop_read(addr, bytes, sizeof bytes))
        return false;
    std::memcpy(&entry.type, bytes, 2);
    std::memcpy(&entry.reg, bytes + 2, 2);
    std::memcpy(&entry.value, bytes + 4, 4);
    return true;
}

bool serve_sound(uint32_t fn, uint32_t send, uint32_t ssize, uint32_t recv, uint32_t rsize,
                 bool &changed) {
    uint32_t a = sd_arg(send, ssize, 0), b = sd_arg(send, ssize, 1), c = sd_arg(send, ssize, 2);
    uint32_t d = sd_arg(send, ssize, 3), e = sd_arg(send, ssize, 4);
    std::array<uint8_t, 64> eff_in{};
    if ((fn == 0x8130 || fn == 0x8131) && send && ssize) {
        std::memcpy(eff_in.data(), ram_ptr(send), std::min<size_t>(64, ssize));
    }
    if (recv && rsize)
        std::memset(ram_ptr(recv), 0, rsize);
    auto ret = [&](uint32_t v) {
        if (recv && rsize >= 4)
            guest::wr32(recv, v);
    };
    if (fn == 0 || (fn >= 0x8000 && fn <= 0x800f)) {
        if (fn == 0x8000) {
            sound_spu_reset();
            changed = true;
        }
        ret(0);
        return true;
    }
    switch (fn) {
    case 0x8010:
    case 0x8050:
        sound_command(0, a, b);
        ret(b);
        return true;
    case 0x8020:
    case 0x8060:
        ret(sound_register(a & 1, a & 0x3ffe));
        return true;
    case 0x8030:
        sound_command(2, a, b);
        changed = (a & 0xfffe) == 0x1500 || (a & 0xfffe) == 0x1600;
        ret(b);
        return true;
    case 0x8040:
        ret(sound_switch(a));
        return true;
    case 0x8070:
        sound_set_attr(a, b);
        ret(b);
        return true;
    case 0x8080:
        ret(sound_attr(a));
        return true;
    case 0x8090:
    case 0x80a0:
        ret(0);
        return true;
    case 0x80b0:
    case 0x80c0: {
        uint32_t count = c ? c : b;
        sound_batch(count, [a](uint32_t index, SoundCommand &entry) {
            return read_command(a + index * 8, entry);
        });
        if (count > 0)
            changed = true;
        ret(0);
        return true;
    }
    case 0x80d0: {
        if ((b & 3u) == 0u && e > 0u)
            spu_transfer_from_iop(c, d, e);
        sound_transfer(d, e);
        changed = true;
        ret(e);
        return true;
    }
    case 0x80e0:
        sound_transfer_size(d);
        ret(d);
        return true;
    case 0x80f0:
    case 0x8100:
    case 0x8110:
    case 0x8120:
    case 0x8150:
    case 0x8160:
    case 0x8170:
    case 0xe620:
        ret(0);
        return true;
    case 0x8130:
    case 0x8131:
        sound_set_effect(fn & 1, eff_in);
        ret(0);
        return true;
    case 0x8140:
    case 0x8141:
        if (recv && rsize)
            std::memcpy(ram_ptr(recv), sound_effect(fn & 1).data(), std::min<size_t>(64, rsize));
        return true;
    }
    return false;
}

bool serve_stream(uint32_t fn, uint32_t send, uint32_t ssize, uint32_t recv, uint32_t rsize,
                  bool &changed) {
    char path[65]{};
    uint32_t value = 0;
    if ((fn & 0xfff0) == 0x8020) {
        if (send && ssize)
            std::memcpy(path, ram_ptr(send), std::min<size_t>(64, ssize));
    } else {
        value = stream_arg(send, ssize, 0);
    }
    if (recv && rsize)
        std::memset(ram_ptr(recv), 0, rsize);
    uint32_t result = 0;
    if ((fn & 0xfff0) == 0x8020) {
        sound_track(path);
        changed = true;
    } else {
        switch (fn) {
        case 0x7ff0:
            sound_track(nullptr);
            changed = true;
            break;
        case 0x8000:
            break;
        case 0x80:
        case 0x81:
            break;
        case 0x8050:
        case 0x8060:
            sound_play(true);
            changed = true;
            break;
        case 0x8070:
            sound_play(false);
            changed = true;
            break;
        case 0x80e0:
            result = sound_advance();
            break;
        case 0x80f0:
        case 0x30:
            sound_track("");
            changed = true;
            break;
        case 0xb0:
        case 0xc0:
            changed = sound_volume(value);
            break;
        default:
            return false;
        }
    }
    if (recv && rsize >= 4)
        guest::wr32(recv, result);
    return true;
}
} // namespace

void sound_iop_write(uint32_t iop_addr, const void *src, uint32_t size) {
    if (!src || !size)
        return;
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

bool sound_serve(uint32_t id, uint32_t fn, uint32_t send, uint32_t ssize, uint32_t recv,
                 uint32_t rsize, uint32_t endfn, uint32_t endarg) {
    bool changed = false;
    bool ok = id == 0x80000701   ? serve_sound(fn, send, ssize, recv, rsize, changed)
              : id == 0x534a4521 ? serve_stream(fn, send, ssize, recv, rsize, changed)
                                 : false;
    if (!ok && (id == 0x80000701 || id == 0x534a4521)) {
        char b[100];
        std::snprintf(b, sizeof b, "sound server 0x%08x function 0x%x not served", id, fn);
        shim_missing(b);
    }
    if (ok) {
        if (logging() && changed)
            sound_log_state(id == 0x80000701 ? "rpc" : "stream");
        guest::complete_rpc(endfn, endarg);
    }
    return ok;
}
