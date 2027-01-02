// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_inflate_native.h"
extern "C" {
#include "g_inflate.h"
}
#include <bit>

namespace {
/** Record offsets, sizes and limits of file/inflate.c. */
constexpr int kArg5 = 5;
constexpr int kArg6 = 6;
constexpr int kBorderEntries = 20;
constexpr int kCopyTableEntries = 32;
constexpr int kDynamicCallerFrameBytes = 1392;
constexpr int kFixedCallerFrameBytes = 1184;
constexpr int kHuftBuildFrameBytes = 1744;
constexpr int kHuftEntryFrameOffset = 80;
constexpr int kMaskBitEntries = 20;
constexpr int kScratchpadBase = 0x70000000;

/** Builds the inflate state over the guest tables, memory and exit hooks of one call. */
Inflate inflater(GuestCall &c) {
    auto &g = c.globals;
    return {&c,
            c.memory<InflateState>(g.spadalloc),
            c.memory<uint16_t>(g.mask_bits, kMaskBitEntries),
            c.memory<uint16_t>(g.cplens, kCopyTableEntries),
            c.memory<uint16_t>(g.cplext, kCopyTableEntries),
            c.memory<uint16_t>(g.cpdist, kCopyTableEntries),
            c.memory<uint16_t>(g.cpdext, kCopyTableEntries),
            c.memory<uint32_t>(g.border, kBorderEntries),
            c.word(g.lbits),
            c.word(g.dbits),
            {},
            [](void *user, uint32_t p, uint32_t n) {
                return static_cast<GuestCall *>(user)->memory<uint8_t>(p, n);
            },
            [](void *user, uint32_t p) {
                auto &call = *static_cast<GuestCall *>(user);
                if ((p >> kRegionShiftBits) == kScratchRegion) {
                    return std::bit_cast<HuffEntry>(call.runtime->Load64(call.ram, call.ctx, p));
                }
                return *call.memory<HuffEntry>(p);
            },
            [](void *user, uint32_t p, HuffEntry e) {
                auto &call = *static_cast<GuestCall *>(user);
                if ((p >> kRegionShiftBits) == kScratchRegion) {
                    call.runtime->Store64(call.ram, call.ctx, p, std::bit_cast<uint64_t>(e));
                } else {
                    *call.memory<HuffEntry>(p) = e;
                }
            },
            [](void *user) {
                auto &call = *static_cast<GuestCall *>(user);
                call.guestCall(call.globals.exit, 1);
            }};
}

/** huft_build copies the full eight-byte local entry, including its padding. All editions place it
 * at offset 80 in the 1744-byte frame. */
HuffEntry initialEntry(GuestCall &c, uint32_t callerFrame) {
    return *c.memory<HuffEntry>(getRegU32(c.ctx, kStackPointerRegister) - callerFrame -
                                kHuftBuildFrameBytes + kHuftEntryFrameOffset);
}
} // namespace

uint32_t file_inflate(GuestCall &c, uint32_t from, uint32_t bytes, uint32_t to) {
    auto in = inflater(c);
    InflateState &s = *in.state;
    s.output = to;
    s.input = from;
    s.slide = c.globals.scratchbuffer;
    s.size = bytes;
    s.written = 0;
    s.count = 0;
    s.position = 0;
    dfs_header(&in);
    dfs_data(&in);
    return s.written;
}

/** Resets the scratch allocator to the start of the scratchpad. */
void InflateUnit::AllocReset() {
    slot(globals.spadalloc) = kScratchpadBase;
}

/** Allocates scratch memory for the inflater. */
void InflateUnit::AllocMem() {
    auto in = inflater(*this);
    result(dfs_scratchAlloc(&in, arg(0)));
}

/** Flushes the output window of the inflater. */
void InflateUnit::FlushOut() {
    auto in = inflater(*this);
    dfs_flush(&in);
}

/** Builds one Huffman decoding table from code lengths. */
void InflateUnit::huft_build() {
    auto in = inflater(*this);
    in.item = initialEntry(*this, 0);
    auto n = arg(1), simple = arg(2);
    auto size = n > simple ? n - simple : 0;
    const HuffSource source{memory<uint32_t>(arg(0), n), n, simple,
                            memory<uint16_t>(arg(kArg3), size), memory<uint16_t>(arg(kArg4), size)};
    result(dfs_huffman(&in, &source, memory<uint32_t>(arg(kArg5)), memory<uint32_t>(arg(kArg6))));
}

/** Decodes literal and length codes of one compressed block. */
void InflateUnit::inflate_codes() {
    auto in = inflater(*this);
    result(dfs_codes(&in, arg(0), arg(1), arg(2), arg(kArg3)));
}

/** Copies one stored block of the compressed stream. */
void InflateUnit::inflate_stored() {
    auto in = inflater(*this);
    result(dfs_stored(&in));
}

/** Inflates one block that uses the fixed Huffman tables. */
void InflateUnit::inflate_fixed() {
    auto in = inflater(*this);
    in.item = initialEntry(*this, kFixedCallerFrameBytes);
    result(dfs_fixed(&in));
}

/** Inflates one block that carries its own Huffman tables. */
void InflateUnit::inflate_dynamic() {
    auto in = inflater(*this);
    in.item = initialEntry(*this, kDynamicCallerFrameBytes);
    result(dfs_dynamic(&in));
}

/** Inflates a gzip image from guest memory into a buffer and tells how many bytes it has. */
void InflateUnit::fileInflate() {
    result(file_inflate(*this, arg(0), arg(1), arg(2)));
}

/** Steps over the gzip header of the stream. */
void InflateUnit::getHeader() {
    auto in = inflater(*this);
    dfs_header(&in);
}

/** Reads one block header and decodes the block. */
void InflateUnit::inflateBlock() {
    auto in = inflater(*this);
    int last = 0;
    const int status = dfs_block(&in, &last);
    slot(arg(0)) = static_cast<uint32_t>(last);
    result(status);
}

/** Decodes every block of the stream. */
void InflateUnit::inflateData() {
    auto in = inflater(*this);
    dfs_data(&in);
    result(0);
}
