// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_dl_native.h"
#include "g_memdb_native.h"

namespace {
/** Record offsets, sizes and limits of em/dl.c. */
constexpr int kDmaTagEndValue = 96;
constexpr int kDmaTagFlagByteOffset = 3;

/** The bytes of a packet, and of a DMA tag. A ref tag holds its quadword count and its kind. */
constexpr uint32_t kPacketBytes = 48, kDmaTagBytes = 16, kRefTag = 0x30;
constexpr uint32_t kTagKindByte = 3, kTagAddress = 4;

/** The words of a packet: the VIF unpack of two quadwords, a GIF tag of one A+D write with end of
 *  packet, the write of R_NATIVE_DRAW, and the VU1 kick that sends it. */
constexpr uint32_t kUnpackTwo = 0x6c028000, kGifLoopOnce = 0x8001, kGifOneRegister = 0x10000000,
                   kGifAd = 0xE, kNativeDrawRegister = 0x7e, kKick = 0x140007fc,
                   kFlush = 0x11000000;
constexpr uint32_t kWordBits = 32;
} // namespace

/** Stores the fixed colour of the display list. */
void DlUnit::dlSetFixedRGBA() {
    slot(globals.fixed_rgba) = arg(0);
}

/** Saves the current DMA tag and sets a new one. */
void DlUnit::dlPushDmaTag() {
    slot(globals.pushgfxtag) = word(globals.gfxtag);
    slot(globals.gfxtag) = arg(0);
}

/** Ends the current DMA tag and restores the saved one. */
void DlUnit::dlPopDmaTag() {
    auto tag = word(globals.gfxtag);
    *memory<uint8_t>(tag + kDmaTagFlagByteOffset) = kDmaTagEndValue;
    slot(tag + kWordBytes) = 0;
    slot(globals.gfxtag) = word(globals.pushgfxtag);
    *memory<uint16_t>(tag) = 0;
    slot(globals.pushgfxtag) = 0;
}

/** Appends a packet that names a native draw to the draw list of the guest, taking the room for
 *  it as memdbAlloc does. The packet has the shape that dlLabel appends: a DMA ref tag at gfxtag to
 *  a VIF unpack of one A+D write, which the VU1 kicks to the GS. */
void kick_native_draw(GuestCall &call, uint64_t id) {
    const GuestSymbols &at = call.globals;
    const uint32_t packet = take_draw_memory(call, kPacketBytes);
    const uint32_t words[] = {kUnpackTwo,
                              kGifLoopOnce,
                              kGifOneRegister,
                              kGifAd,
                              0,
                              static_cast<uint32_t>(id),
                              static_cast<uint32_t>(id >> kWordBits),
                              kNativeDrawRegister,
                              0,
                              kKick,
                              kFlush,
                              0};
    static_assert(sizeof words == kPacketBytes);
    std::memcpy(call.memory<uint8_t>(packet, kPacketBytes), words, sizeof words);
    const uint32_t tag = call.word(at.gfxtag);
    *call.memory<uint16_t>(tag) = kPacketBytes / kDmaTagBytes;
    *call.memory<uint8_t>(tag + kTagKindByte) = kRefTag;
    call.slot(tag + kTagAddress) = packet;
    call.slot(at.gfxtag) = tag + kDmaTagBytes;
}
