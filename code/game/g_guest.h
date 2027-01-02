// SPDX-License-Identifier: GPL-3.0-or-later
// What every native function needs to stand in for a guest function: the guest memory, the register
// context and the addresses of the edition. A guest unit keeps its functions in a struct of its own
// over GuestCall, in g_<unit>_native.h, so two units never share a file.
#pragma once
#include "guest_symbols.h"
#include "ps2_runtime.h"
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <string_view>

/** Argument slots and register numbers of the guest calling convention. */
constexpr int kArg3 = 3;
constexpr int kArg4 = 4;
constexpr int kFirstArgRegister = 4;
constexpr int kFpArg0 = 12;
constexpr int kFpArg1 = 13;
constexpr int kReturnAddressRegister = 31;
constexpr int kStackPointerRegister = 29;

/** Sizes of the values that guest records are made of. */
constexpr int kVec3Count = 3;
constexpr int kVec4Count = 4;
constexpr int kWordAlignMask = 3;
constexpr int kWordBytes = 4;

/** The scratchpad in guest addresses. */
constexpr int kRegionShiftBits = 28;
constexpr uint32_t kScratchBaseAddress = 0x70000000u;
constexpr int kScratchRegion = 7;

/** Places in the match parameters: words by index, and the same ones by byte offset. */
constexpr int kParamChallengeIndex = 17;
constexpr int kParamModeIndex = 18;
constexpr int kParamFlagsIndex = 20;
constexpr int kGameParamsModeOffset = kParamModeIndex * kWordBytes;
constexpr int kGameParamsFlagsOffset = kParamFlagsIndex * kWordBytes;

/** The addresses of the selected edition, or null while none is selected. */
const GuestSymbols *game_symbols();

/** The address of a named guest function in the active version, zero when it has none. */
uint32_t game_symbol_address(std::string_view name);

/** One native call: the guest memory, the register context, the runtime and the addresses of the
 *  edition. */
struct GuestCall {
    uint8_t *ram;
    R5900Context *ctx;
    PS2Runtime *runtime;
    const GuestSymbols &globals;

    using Row = float[kVec4Count];

    uint32_t arg(int i) const {
        return getRegU32(ctx, kFirstArgRegister + i);
    }
    int32_t sarg(int i) const {
        return static_cast<int32_t>(arg(i));
    }
    void result(int32_t value) {
        result(static_cast<uint32_t>(value));
    }
    void result(uint32_t value) {
        int64_t extended = static_cast<int32_t>(value);
        std::memcpy(&ctx->r[2], &extended, sizeof extended);
    }

    template <typename T> T *memory(uint32_t address, uint32_t count = 1) const {
        // Native code needs the same contiguous scratchpad as EE loads and DMA.
        // Validate the whole span before returning a pointer, without wrapping.
        const bool scratch = (address >> kRegionShiftBits) == kScratchRegion;
        const uint32_t offset =
            scratch ? address - kScratchBaseAddress : address & kPhysicalAddressMask;
        const uint32_t size = scratch ? PS2Runtime::scratchpadSize : PS2_RAM_SIZE;
        const bool unmapped = !scratch && !ram;
        const bool unfit = offset >= size || offset % alignof(T);
        if (unmapped || unfit || count > (size - offset) / sizeof(T)) {
            if (runtime) {
                runtime->SignalException(ctx, EXCEPTION_ADDRESS_ERROR);
            }
            std::abort();
        }
        return reinterpret_cast<T *>((scratch ? PS2Runtime::scratchpad() : ram) + offset);
    }
    uint32_t &slot(uint32_t address) {
        return *memory<uint32_t>(address);
    }
    /** Reads one word of guest memory, whatever type the guest or a native routine wrote there. */
    uint32_t word(uint32_t address) const {
        uint32_t value;
        std::memcpy(&value, memory<uint32_t>(address), sizeof value);
        return value;
    }
    int32_t sword(uint32_t address) const {
        return static_cast<int32_t>(word(address));
    }
    /** Reads one word of the match parameters. */
    uint32_t param(unsigned i) const {
        return word(globals.game_params + i * kWordBytes);
    }
    int32_t sparam(unsigned i) const {
        return static_cast<int32_t>(param(i));
    }
    Row *matrix(int i) const {
        return memory<Row>(arg(i), kVec4Count);
    }
    float *vec(int i, unsigned n = kVec4Count) const {
        return memory<float>(arg(i), n);
    }

    /** Runs the guest code of the function a hook stands on. */
    void runBody();
    /** Calls a guest function on a frame that lies some bytes below this one. */
    uint32_t nestedCall(uint32_t target, uint32_t frame, std::initializer_list<uint32_t> args);
    /** Calls a guest function of two arguments on this frame. */
    int guestCall(uint32_t target, uint32_t first, uint32_t second = 0);
    /** A text of guest memory, cut at a number of letters. */
    std::string text(uint32_t address, uint32_t letters) const;
};

/** Names the unit of a native function. It has no body. */
template <class Unit> Unit unit_of(void (Unit::*function)());

/** Stands a function of a unit on a guest function: it runs over the addresses of the selected
 *  edition and returns to the caller of the guest function. */
template <auto function> void guest_function(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime) {
    decltype(unit_of(function)) call{{ram, ctx, runtime, *game_symbols()}};
    (call.*function)();
    ctx->pc = getRegU32(ctx, kReturnAddressRegister);
}
