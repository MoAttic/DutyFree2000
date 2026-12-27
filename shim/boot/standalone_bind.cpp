// SPDX-License-Identifier: GPL-3.0-or-later
// Binds the function table of the interpreter and the native overrides to the booted program.
#include "df_elf.h"
#include "g_r5900_interp.h"
#include "ps2_stubs.h"
#include "ps2_syscalls.h"
#include "standalone.h"
extern "C" {
#include "qcommon/com_sha256.h"
}
#include "shim.h"
#include "standalone_editions.h"
#include "vu/vu0_lib.h"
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
/** The symbol type of a function in the executable symbol table. */
constexpr uint8_t kFunctionSymbol = 2;
/** The characters of a SHA 256 digest in hex, with the end of the string. */
constexpr size_t kSha256HexBytes = 65;

/** Runs a native handler in place of a guest function and returns to the caller. */
template <game_native_fn handler> void sif(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    handler(ram, ctx, rt);
    ctx->pc = getRegU32(ctx, kReturnRegister);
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
    {"sceVu0ApplyMatrix", sif<vu0_lib::sceVu0ApplyMatrix>},
    {"sceVu0MulMatrix", sif<vu0_lib::sceVu0MulMatrix>},
    {"sceVu0OuterProduct", sif<vu0_lib::sceVu0OuterProduct>},
    {"sceVu0InnerProduct", sif<vu0_lib::sceVu0InnerProduct>},
    {"sceVu0Normalize", sif<vu0_lib::sceVu0Normalize>},
    {"sceVu0TransposeMatrix", sif<vu0_lib::sceVu0TransposeMatrix>},
    {"sceVu0InversMatrix", sif<vu0_lib::sceVu0InversMatrix>},
    {"sceVu0DivVector", sif<vu0_lib::sceVu0DivVector>},
    {"sceVu0DivVectorXYZ", sif<vu0_lib::sceVu0DivVectorXYZ>},
    {"sceVu0InterVector", sif<vu0_lib::sceVu0InterVector>},
    {"sceVu0InterVectorXYZ", sif<vu0_lib::sceVu0InterVectorXYZ>},
    {"sceVu0AddVector", sif<vu0_lib::sceVu0AddVector>},
    {"sceVu0SubVector", sif<vu0_lib::sceVu0SubVector>},
    {"sceVu0MulVector", sif<vu0_lib::sceVu0MulVector>},
    {"sceVu0ScaleVector", sif<vu0_lib::sceVu0ScaleVector>},
    {"sceVu0ScaleVectorXYZ", sif<vu0_lib::sceVu0ScaleVectorXYZ>},
    {"sceVu0TransMatrix", sif<vu0_lib::sceVu0TransMatrix>},
    {"sceVu0CopyVector", sif<vu0_lib::sceVu0CopyVector>},
    {"sceVu0CopyVectorXYZ", sif<vu0_lib::sceVu0CopyVectorXYZ>},
    {"sceVu0CopyMatrix", sif<vu0_lib::sceVu0CopyMatrix>},
    {"sceVu0UnitMatrix", sif<vu0_lib::sceVu0UnitMatrix>},
    {"sceVu0FTOI4Vector", sif<vu0_lib::sceVu0FTOI4Vector>},
    {"sceVu0FTOI0Vector", sif<vu0_lib::sceVu0FTOI0Vector>},
    {"sceVu0ITOF4Vector", sif<vu0_lib::sceVu0ITOF4Vector>},
    {"sceVu0ITOF0Vector", sif<vu0_lib::sceVu0ITOF0Vector>},
    {"memcpy", sif<vu0_lib::libc_memcpy>},
    {"memmove", sif<vu0_lib::libc_memmove>},
    {"memset", sif<vu0_lib::libc_memset>},
    {"strcmp", sif<vu0_lib::libc_strcmp>},
    {"strncmp", sif<vu0_lib::libc_strncmp>},
    {"strcpy", sif<vu0_lib::libc_strcpy>},
    {"strncpy", sif<vu0_lib::libc_strncpy>},
    {"strlen", sif<vu0_lib::libc_strlen>},
    {"strchr", sif<vu0_lib::libc_strchr>},
    {"sinf", sif<vu0_lib::libm_sinf>},
    {"cosf", sif<vu0_lib::libm_cosf>},
    {"tanf", sif<vu0_lib::libm_tanf>},
    {"sqrtf", sif<vu0_lib::libm_sqrtf>},
    {"acosf", sif<vu0_lib::libm_acosf>},
    {"asinf", sif<vu0_lib::libm_asinf>},
    {"atan2f", sif<vu0_lib::libm_atan2f>},
    {"atanf", sif<vu0_lib::libm_atanf>},
    {"floorf", sif<vu0_lib::libm_floorf>},
    {"fabsf", sif<vu0_lib::libm_fabsf>},
    {"powf", sif<vu0_lib::libm_powf>},
    {"dpadd", sif<vu0_lib::libgcc_dpadd>},
    {"dpsub", sif<vu0_lib::libgcc_dpsub>},
    {"dpmul", sif<vu0_lib::libgcc_dpmul>},
    {"dpdiv", sif<vu0_lib::libgcc_dpdiv>},
    {"dpcmp", sif<vu0_lib::libgcc_dpcmp>},
    {"litodp", sif<vu0_lib::libgcc_litodp>},
    {"dptoli", sif<vu0_lib::libgcc_dptoli>},
    {"dptoul", sif<vu0_lib::libgcc_dptoul>},
    {"dptofp", sif<vu0_lib::libgcc_dptofp>},
    {"fptodp", sif<vu0_lib::libgcc_fptodp>},
    {"__negdf2", sif<vu0_lib::libgcc_negdf2>},
    {"__floatdidf", sif<vu0_lib::libgcc_floatdidf>},
    {"__fixdfdi", sif<vu0_lib::libgcc_fixdfdi>},
    {"__fixunsdfdi", sif<vu0_lib::libgcc_fixunsdfdi>},
};

/** Names the edition whose digest matches the program, or the build default. */
const char *edition_of(const df::Elf &elf) {
    const auto &image = elf.bytes();
    char hash[kSha256HexBytes];
    Com_SHA256(image.data(), image.size(), hash);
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
