// SPDX-License-Identifier: GPL-3.0-or-later
// Binds the function table of the interpreter and the native overrides to the booted program.
#include "df_elf.h"
#include "ee/guest_libc.h"
#include "g_public.h"
#include "g_r5900_interp.h"
#include "ps2_stubs.h"
#include "ps2_syscalls.h"
#include "standalone.h"
extern "C" {
extern "C" {
#include <motech/pack.h>
}
}
#include "shim.h"
#include "standalone_editions.h"
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string_view>

namespace {
/** Bytes of one instruction of the guest, and so of one slot of the function table. */
constexpr uint32_t kInstructionBytes = 4;
/** The first and the one past last address of the executable section the function table covers. */
constexpr uint32_t kTableBaseAddress = 0x200000;
constexpr uint32_t kTableEndAddress = 0x300000;
} // namespace

// Only the executable section has callable slots. The three editions share this range.
const uint32_t g_ps2RecompiledFunctionTableBase = kTableBaseAddress;
const uint32_t g_ps2RecompiledFunctionTableEnd = kTableEndAddress;
const uint32_t g_ps2RecompiledFunctionTableSlotCount =
    (g_ps2RecompiledFunctionTableEnd - g_ps2RecompiledFunctionTableBase) / kInstructionBytes;
game_native_fn g_ps2RecompiledFunctionTable[g_ps2RecompiledFunctionTableSlotCount]{};

namespace {
using dfs::boot::editions;
/** The number of the register that holds the return address. */
constexpr int kReturnRegister = 31;
/** The number of the register that holds the first argument. */
constexpr int kFirstArgumentRegister = 4;
/** The symbol type of a function in the executable symbol table. */
constexpr uint8_t kFunctionSymbol = 2;
/** The characters of a SHA 256 digest in hex, with the end of the string. */
constexpr size_t kSha256HexBytes = 65;

/** Runs a native handler in place of a guest function and returns to the caller. */
template <game_native_fn handler> void sif(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    handler(ram, ctx, rt);
    ctx->pc = getRegU32(ctx, kReturnRegister);
}

/** sceVu0MulMatrix: the guest code multiplies, then the view hook may widen the product. */
void multiply_then_widen(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    const uint32_t product = getRegU32(ctx, kFirstArgumentRegister);
    r5900_interpret_body(ram, ctx, rt);
    game_view_after_multiply(ram, product);
}

/** A guest function the shim serves natively, by its symbol name. */
struct Override {
    std::string_view name;
    game_native_fn fn;
};
constexpr Override overrides[] = {
#define SIF(ns, name) {#name, sif<ns::name>},
#include "g_sif.inc"
#undef SIF
    {"sceVu0MulMatrix", sif<multiply_then_widen>},
    {"memcpy", sif<guest_libc::copy>},
    {"memmove", sif<guest_libc::copy>},
    {"memset", sif<guest_libc::fill>},
    {"strcmp", sif<guest_libc::compare>},
    {"strncmp", sif<guest_libc::compare_bounded>},
    {"strcpy", sif<guest_libc::copy_text>},
    {"strncpy", sif<guest_libc::copy_text_bounded>},
    {"strlen", sif<guest_libc::text_length>},
    {"strchr", sif<guest_libc::find_byte>},
};

/** Names the edition whose digest matches the program, or the build default. */
const char *edition_of(const df::Elf &elf) {
    const auto &image = elf.bytes();
    char hash[kSha256HexBytes];
    MoTechDigest digest{};
    motech_pack_sha256(image.data(), image.size(), &digest);
    motech_pack_digest_hex(&digest, hash);
    const char *version = TS_VERSION;
    for (const auto &edition : editions) {
        if (!std::strcmp(hash, edition.digest)) {
            version = edition.id;
        }
    }
    return version;
}

/** Returns the executable section, or throws when it does not fit the function table. */
const df::ElfSection &executable_section(const df::Elf &elf) {
    const auto *text = elf.section(".text");
    const bool misplaced = !text || text->addr != g_ps2RecompiledFunctionTableBase;
    if (misplaced || text->size > g_ps2RecompiledFunctionTableEnd - text->addr ||
        text->size % kInstructionBytes) {
        throw std::runtime_error("Invalid executable section");
    }
    return *text;
}

/** Fills the function table with the interpreter and the native overrides of named functions. */
void fill_function_table(const df::ElfSection &text, const std::vector<df::ElfSymbol> &symbols) {
    std::fill_n(g_ps2RecompiledFunctionTable, g_ps2RecompiledFunctionTableSlotCount, nullptr);
    std::fill_n(g_ps2RecompiledFunctionTable, text.size / kInstructionBytes, r5900_interpret);
    for (const auto &symbol : symbols) {
        if (symbol.type != kFunctionSymbol || symbol.value < text.addr ||
            symbol.value >= text.addr + text.size) {
            continue;
        }
        for (const auto &entry : overrides) {
            if (symbol.name == entry.name) {
                g_ps2RecompiledFunctionTable[(symbol.value - text.addr) / kInstructionBytes] =
                    entry.fn;
            }
        }
    }
}
} // namespace

/** Binds the function table to the program: the edition, the executable section and syscalls. */
void standalone_bind(const df::Elf &elf) {
    if (!game_promote_select(edition_of(elf))) {
        throw std::runtime_error("Unknown ELF digest. Select a supported disc.");
    }
    const auto &text = executable_section(elf);
    const auto symbols = elf.symbols();
    fill_function_table(text, symbols);
    game_set_body_runner(r5900_interpret_body);
    k_set_core({r5900_interpret, r5900_resume});
    auto range = elf.mdebug_unit_range("klib.s");
    if (!range) {
        throw std::runtime_error("Missing kernel symbols");
    }
    for (auto &row : elf.syscalls(*range, symbols)) {
        if (row.has_num) {
            shim_syscall(row.num, row.name);
        }
    }
}
