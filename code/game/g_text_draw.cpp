// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_text_draw.h"
#include "g_memdb_native.h"
#include "sys/sys_display_modes.h"
#include <cstddef>

namespace {
/** A DMA tag that sends a packet by reference. */
struct DmaTag {
    uint16_t quadwords;
    uint8_t mark, kind;
    uint32_t packet;
    uint32_t unused[2];
};
constexpr uint32_t kQuadwordBytes = 16;
constexpr uint8_t kRefTag = 0x30;
static_assert(sizeof(DmaTag) == kQuadwordBytes);

/** The record of a loaded texture. */
struct Texture {
    uint16_t width, height;
    uint32_t stride;
    int32_t clamp[2];
    uint32_t address, pixels, palette, colours;
    uint32_t select; /**< The packet that makes the texture current. */
    uint8_t flags, levels;
};
constexpr uint32_t kTextureBytes = 40, kSelectOffset = 32;
static_assert(sizeof(Texture) == kTextureBytes && offsetof(Texture, select) == kSelectOffset);
/** Where a texture buffer keeps the address of its records. */
constexpr uint32_t kTexturesOffset = 4;

/** The quadwords of the packets that the program holds ready, and the bytes from one depth mode or
 *  dither matrix to the next. */
constexpr uint32_t kSelectQuadwords = 8, kKickQuadwords = 6, kDepthQuadwords = 4,
                   kDitherQuadwords = 3, kBeginQuadwords = 2, kEndQuadwords = 1;
constexpr uint32_t kDepthBytes = kDepthQuadwords * kQuadwordBytes,
                   kDitherBytes = kDitherQuadwords * kQuadwordBytes;
/** The dither matrices with a packet. Another number is kept and queues nothing. */
constexpr int32_t kDitherMatrices = 3;
constexpr int32_t kUnchanged = -1;

/** The middle of the GS plane, and the steps that the GS counts in a pixel and in a texel. */
constexpr int32_t kPlaneCentre = 2048, kSteps = 16, kHalfTexel = kSteps / 2;
/** The depth in front of everything. */
constexpr uint32_t kNearest = 0xffffffffu;
constexpr unsigned kRedShift = 24, kGreenShift = 16, kBlueShift = 8;
constexpr uint32_t kByteMask = 0xff;

/** The vertices of a rectangle as the begin packet unpacks them: a colour, then a texture corner
 *  and a screen corner for each end. */
struct QuadPacket {
    uint32_t colour[kVec4Count];
    int32_t uv0[kVec4Count];
    uint32_t xyz0[kVec4Count];
    int32_t uv1[kVec4Count];
    uint32_t xyz1[kVec4Count];
};
constexpr uint32_t kQuadQuadwords = sizeof(QuadPacket) / kQuadwordBytes;

/** Appends a packet to the draw list. */
void append(GuestCall &call, uint32_t packet, uint32_t quadwords) {
    uint32_t &at = call.slot(call.globals.gfxtag);
    auto *tag = call.memory<DmaTag>(at);
    tag->quadwords = static_cast<uint16_t>(quadwords);
    tag->kind = kRefTag;
    tag->packet = packet;
    at += sizeof(DmaTag);
}

/** The record of a texture in the current buffer. */
const Texture &texture_at(const GuestCall &call, int32_t texture) {
    const uint32_t records = call.word(call.word(call.globals.textureBuffer) + kTexturesOffset);
    return *call.memory<Texture>(records + static_cast<uint32_t>(texture) * kTextureBytes);
}

/** Changes a mode and returns the one before. Queue gets the new mode when it differs. */
template <class Queue> int32_t change_mode(uint32_t &held, int32_t mode, const Queue &queue) {
    const auto before = static_cast<int32_t>(held);
    if (mode != before && mode != kUnchanged) {
        held = static_cast<uint32_t>(mode);
        queue(static_cast<uint32_t>(mode));
    }
    return before;
}

/** The place of a pixel in the steps of the GS plane, where the screen lies around the middle. */
uint32_t plane(int32_t pixel, int32_t screen) {
    return static_cast<uint32_t>((pixel - screen / 2 + kPlaneCentre) * kSteps);
}
} // namespace

int32_t text_set_dither(GuestCall &call, int32_t matrix) {
    return change_mode(call.slot(call.globals.dlDitherMode), matrix, [&](uint32_t mode) {
        if (mode < static_cast<uint32_t>(kDitherMatrices)) {
            append(call, call.globals.dmvifpackets + mode * kDitherBytes, kDitherQuadwords);
        }
    });
}

int32_t text_set_depth(GuestCall &call, int32_t mode) {
    return change_mode(call.slot(call.globals.zbmode), mode, [&](uint32_t depth) {
        append(call, call.globals.zbvifpackets + depth * kDepthBytes, kDepthQuadwords);
    });
}

void text_select_texture(GuestCall &call, int32_t texture) {
    append(call, texture_at(call, texture < 0 ? 0 : texture).select, kSelectQuadwords);
    append(call, call.globals.texturekick, kKickQuadwords);
}

void text_draw_quad(GuestCall &call, const TextQuad &quad) {
    const int32_t height = static_cast<int32_t>(call.globals.screenHeight);
    const uint32_t packet = take_draw_memory(call, sizeof(QuadPacket));
    *call.memory<QuadPacket>(packet) = {
        .colour = {quad.colour >> kRedShift, (quad.colour >> kGreenShift) & kByteMask,
                   (quad.colour >> kBlueShift) & kByteMask, quad.colour & kByteMask},
        .uv0 = {quad.u0 * kSteps + kHalfTexel, quad.v0 * kSteps + kHalfTexel, 0, 0},
        .xyz0 = {plane(quad.x0, dfs::sys::kConsoleFrameWidth), plane(quad.y0, height), kNearest, 0},
        .uv1 = {quad.u1 * kSteps + kHalfTexel, quad.v1 * kSteps + kHalfTexel, 0, 0},
        .xyz1 = {plane(quad.x1, dfs::sys::kConsoleFrameWidth), plane(quad.y1, height), kNearest,
                 0}};
    append(call, call.globals.texrect_begin, kBeginQuadwords);
    append(call, packet, kQuadQuadwords);
    append(call, call.globals.texrect_end, kEndQuadwords);
}

TextImage text_image(const GuestCall &call, int32_t texture) {
    const Texture &record = texture_at(call, texture);
    return {record.width, record.height};
}
