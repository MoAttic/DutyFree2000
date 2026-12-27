// SPDX-License-Identifier: GPL-3.0-or-later
#include "ee/guest_libc.h"
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace guest_libc {
namespace {

constexpr int kFirstArgument = 4;
constexpr int kResultRegister = 2;
constexpr uint32_t kByteMask = 0xffu;
constexpr uint32_t kPhysicalMask = 0x1fffffffu;
constexpr uint32_t kSegmentShift = 28u;
constexpr uint32_t kScratchpadSegment = 7u;
constexpr uint32_t kScratchpadBase = 0x70000000u;

/** The guest call being served. */
struct Call {
    uint8_t *ram;
    R5900Context *ctx;
    PS2Runtime *rt;

    /** The i th integer argument. */
    uint32_t arg(int i) const {
        uint32_t v;
        std::memcpy(&v, &ctx->r[kFirstArgument + i], sizeof v);
        return v;
    }
    /** Returns a 32 bit value, sign extended. */
    void result(uint32_t v) const {
        const int64_t wide = static_cast<int32_t>(v);
        std::memcpy(&ctx->r[kResultRegister], &wide, sizeof wide);
    }
    /** Raises the address error of the guest and stops. */
    [[noreturn]] void fault() const {
        rt->SignalException(ctx, EXCEPTION_ADDRESS_ERROR);
        std::abort();
    }
    /** Maps length bytes at a guest address, and tells how many bytes remain from there. */
    uint8_t *bytes(uint32_t address, uint32_t length, uint32_t *remain = nullptr) const {
        uint8_t *base = ram;
        uint32_t offset = address & kPhysicalMask, size = PS2_RAM_SIZE;
        if ((address >> kSegmentShift) == kScratchpadSegment) {
            base = PS2Runtime::scratchpad();
            offset = address - kScratchpadBase;
            size = PS2Runtime::scratchpadSize;
        }
        if (!base || offset > size || length > size - offset) {
            fault();
        }
        if (remain) {
            *remain = size - offset;
        }
        return base + offset;
    }
};

/** Compares two strings up to a count, and faults when one runs off its memory first. */
void compare_up_to(const Call &call, uint32_t count) {
    uint32_t left = 0, right = 0;
    const uint8_t *a = count ? call.bytes(call.arg(0), 1, &left) : nullptr;
    const uint8_t *b = count ? call.bytes(call.arg(1), 1, &right) : nullptr;
    const uint32_t room = left < right ? left : right;
    for (uint32_t i = 0; i < count; ++i) {
        if (i == room) {
            call.fault();
        }
        if (a[i] != b[i] || a[i] == 0) {
            call.result(static_cast<uint32_t>(static_cast<int32_t>(a[i]) -
                                              static_cast<int32_t>(b[i])));
            return;
        }
    }
    call.result(0);
}

} // namespace

/** memcpy and memmove: copies bytes that may overlap and returns the destination. */
void copy(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    const Call call{ram, ctx, rt};
    const uint32_t to = call.arg(0), count = call.arg(2);
    if (count) {
        std::memmove(call.bytes(to, count), call.bytes(call.arg(1), count), count);
    }
    call.result(to);
}

/** memset: fills the bytes with one value and returns the destination. */
void fill(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    const Call call{ram, ctx, rt};
    const uint32_t to = call.arg(0), count = call.arg(2);
    if (count) {
        std::memset(call.bytes(to, count), static_cast<int>(call.arg(1) & kByteMask), count);
    }
    call.result(to);
}

/** strcmp: returns the difference of the first bytes that differ. */
void compare(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    compare_up_to({ram, ctx, rt}, UINT32_MAX);
}

/** strncmp: compares at most the count of bytes the call names. */
void compare_bounded(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    const Call call{ram, ctx, rt};
    compare_up_to(call, call.arg(2));
}

/** strcpy: copies a string with its terminator and returns the destination. */
void copy_text(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    const Call call{ram, ctx, rt};
    uint32_t to_room = 0, from_room = 0;
    uint8_t *to = call.bytes(call.arg(0), 1, &to_room);
    const uint8_t *from = call.bytes(call.arg(1), 1, &from_room);
    const uint32_t room = to_room < from_room ? to_room : from_room;
    for (uint32_t i = 0; i < room; ++i) {
        to[i] = from[i];
        if (from[i] == 0) {
            call.result(call.arg(0));
            return;
        }
    }
    call.fault();
}

/** strncpy: copies at most the count and pads with zeros. */
void copy_text_bounded(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    const Call call{ram, ctx, rt};
    const uint32_t count = call.arg(2);
    if (count) {
        uint8_t *to = call.bytes(call.arg(0), count);
        uint32_t room = 0;
        const uint8_t *from = call.bytes(call.arg(1), 1, &room);
        uint32_t i = 0;
        for (; i < count && i < room && from[i] != 0; ++i) {
            to[i] = from[i];
        }
        if (i < count) {
            if (i == room) {
                call.fault();
            }
            std::memset(to + i, 0, count - i);
        }
    }
    call.result(call.arg(0));
}

/** strlen: returns the count of bytes before the terminator. */
void text_length(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    const Call call{ram, ctx, rt};
    uint32_t room = 0;
    const uint8_t *text = call.bytes(call.arg(0), 1, &room);
    const auto *end = static_cast<const uint8_t *>(std::memchr(text, 0, room));
    if (!end) {
        call.fault();
    }
    call.result(static_cast<uint32_t>(end - text));
}

/** strchr: the address of the byte, or zero when the string ends first. */
void find_byte(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    const Call call{ram, ctx, rt};
    const uint32_t at = call.arg(0);
    const auto target = static_cast<uint8_t>(call.arg(1) & kByteMask);
    uint32_t room = 0;
    const uint8_t *text = call.bytes(at, 1, &room);
    for (uint32_t i = 0; i < room; ++i) {
        if (text[i] == target) {
            call.result(at + i);
            return;
        }
        if (text[i] == 0) {
            call.result(0);
            return;
        }
    }
    call.fault();
}

} // namespace guest_libc
