// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_guest.h"
#include "g_public.h"

namespace {
game_native_fn g_body_runner;
GameBodyHooks g_body_hooks;
} // namespace

void game_set_body_runner(game_native_fn runner) {
    g_body_runner = runner;
}

game_native_fn game_body_runner() {
    return g_body_runner;
}

void game_set_body_hooks(const GameBodyHooks &hooks) {
    g_body_hooks = hooks;
}

const GameBodyHooks &game_body_hooks() {
    return g_body_hooks;
}

void GuestCall::runBody() {
    g_body_runner(ram, ctx, runtime);
}

uint32_t GuestCall::nestedCall(uint32_t target, uint32_t frame,
                               std::initializer_list<uint32_t> args) {
    auto nested = *ctx;
    nested.pc = target;
    if (frame) {
        nested.r[kStackPointerRegister] =
            _mm_cvtsi32_si128(static_cast<int32_t>(getRegU32(ctx, kStackPointerRegister) - frame));
    }
    unsigned i = kFirstArgRegister;
    for (auto value : args) {
        nested.r[i++] = _mm_cvtsi64_si128(static_cast<int32_t>(value));
    }
    runtime->dispatchGuestBranch(ram, &nested,
                                 {target, ctx->pc, getRegU32(ctx, kReturnAddressRegister),
                                  PS2Runtime::GuestBranchKind::DirectCall, "nestedCall"});
    return getRegU32(&nested, 2);
}

int GuestCall::guestCall(uint32_t target, uint32_t first, uint32_t second) {
    return static_cast<int32_t>(nestedCall(target, 0, {first, second}));
}

std::string GuestCall::text(uint32_t address, uint32_t letters) const {
    std::string text;
    for (uint32_t i = 0; i < letters; ++i) {
        const auto letter = static_cast<char>(*memory<uint8_t>(address + i));
        if (letter == 0) {
            break;
        }
        text.push_back(letter);
    }
    return text;
}
