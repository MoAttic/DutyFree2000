// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_inflate.h"
#include "g_native.h"

namespace {
Inflate inflater(Call &c) {
    auto &g = c.sys();
    return {&c,
            c.memory<InflateState>(g.spadalloc),
            c.memory<uint16_t>(g.mask_bits, 20),
            c.memory<uint16_t>(g.cplens, 32),
            c.memory<uint16_t>(g.cplext, 32),
            c.memory<uint16_t>(g.cpdist, 32),
            c.memory<uint16_t>(g.cpdext, 32),
            c.memory<uint32_t>(g.border, 20),
            c.word(g.lbits),
            c.word(g.dbits),
            {},
            [](void *user, uint32_t p, uint32_t n) {
                return static_cast<Call *>(user)->memory<uint8_t>(p, n);
            },
            [](void *user, uint32_t p) {
                auto &call = *static_cast<Call *>(user);
                if ((p >> 28) == 7)
                    return std::bit_cast<HuffEntry>(call.runtime->Load64(call.ram, call.ctx, p));
                return *call.memory<HuffEntry>(p);
            },
            [](void *user, uint32_t p, HuffEntry e) {
                auto &call = *static_cast<Call *>(user);
                if ((p >> 28) == 7)
                    call.runtime->Store64(call.ram, call.ctx, p, std::bit_cast<uint64_t>(e));
                else
                    *call.memory<HuffEntry>(p) = e;
            },
            [](void *user) {
                auto &call = *static_cast<Call *>(user);
                call.guestCall(call.sys().exit, 1);
            }};
}
} // namespace

// huft_build copies the full eight-byte local entry, including its padding.
// All editions place it at offset 80 in the 1744-byte frame.
static HuffEntry initialEntry(Call &c, uint32_t callerFrame) {
    return *c.memory<HuffEntry>(getRegU32(c.ctx, 29) - callerFrame - 1744 + 80);
}
void Call::AllocReset() {
    slot(sys().spadalloc) = 0x70000000;
}
void Call::AllocMem() {
    auto in = inflater(*this);
    result(dfs_scratchAlloc(&in, arg(0)));
}
void Call::FlushOut() {
    auto in = inflater(*this);
    dfs_flush(&in);
}
void Call::huft_build() {
    auto in = inflater(*this);
    in.item = initialEntry(*this, 0);
    auto n = arg(1), simple = arg(2);
    auto size = n > simple ? n - simple : 0;
    result(dfs_huffman(&in, memory<uint32_t>(arg(0), n), n, simple, memory<uint16_t>(arg(3), size),
                       memory<uint16_t>(arg(4), size), memory<uint32_t>(arg(5)),
                       memory<uint32_t>(arg(6))));
}
void Call::inflate_codes() {
    auto in = inflater(*this);
    result(dfs_codes(&in, arg(0), arg(1), arg(2), arg(3)));
}
void Call::inflate_stored() {
    auto in = inflater(*this);
    result(dfs_stored(&in));
}
void Call::inflate_fixed() {
    auto in = inflater(*this);
    in.item = initialEntry(*this, 1184);
    result(dfs_fixed(&in));
}
void Call::inflate_dynamic() {
    auto in = inflater(*this);
    in.item = initialEntry(*this, 1392);
    result(dfs_dynamic(&in));
}
