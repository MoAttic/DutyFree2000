// SPDX-License-Identifier: GPL-3.0-or-later
#include "standalone.h"
#include "df_elf.h"
#include "g_r5900_interp.h"
#include "ps2_stubs.h"
#include "ps2_syscalls.h"
#include "qcommon/com_sha256.h"
#include "shim.h"
#include "vu/vu0_lib.h"
#include <algorithm>
#include <cstdlib>
#ifdef _WIN32
#include <windows.h>
#endif
#include <filesystem>
#include <stdexcept>
#include <vector>

// Only the executable section has callable slots. The three editions share this range.
const uint32_t g_ps2RecompiledFunctionTableBase = 0x200000;
const uint32_t g_ps2RecompiledFunctionTableEnd = 0x300000;
const uint32_t g_ps2RecompiledFunctionTableSlotCount =
    (g_ps2RecompiledFunctionTableEnd - g_ps2RecompiledFunctionTableBase) / 4;
game_native_fn g_ps2RecompiledFunctionTable[g_ps2RecompiledFunctionTableSlotCount]{};

namespace {
struct Edition { const char *id, *digest, *boot; };
constexpr Edition editions[] = {
#include "editions.inc"
};

template<game_native_fn handler>
void sif(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    handler(ram, ctx, rt);
    ctx->pc = getRegU32(ctx, 31);
}

struct Override { std::string_view name; game_native_fn fn; };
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
}

void standalone_bind(const df::Elf &elf) {
    const auto &image = elf.bytes();
    char hash[65];
    Com_SHA256(image.data(), image.size(), hash);
    const char *version = TS_VERSION;
    for (auto &edition : editions)
        if (!std::strcmp(hash, edition.digest)) version = edition.id;
    if (!game_promote_select(version)) throw std::runtime_error("Unknown ELF digest. Select a supported disc.");
    const auto *text = elf.section(".text");
    if (!text || text->addr != g_ps2RecompiledFunctionTableBase ||
        text->size > g_ps2RecompiledFunctionTableEnd - text->addr || text->size % 4)
        throw std::runtime_error("Invalid executable section");
    std::fill_n(g_ps2RecompiledFunctionTable, g_ps2RecompiledFunctionTableSlotCount, nullptr);
    std::fill_n(g_ps2RecompiledFunctionTable, text->size / 4, r5900_interpret);
    auto symbols = elf.symbols();
    for (auto &symbol : symbols) {
        if (symbol.type != 2 || symbol.value < text->addr || symbol.value >= text->addr + text->size) continue;
        for (auto &entry : overrides)
            if (symbol.name == entry.name)
                g_ps2RecompiledFunctionTable[(symbol.value - text->addr) / 4] = entry.fn;
    }
    auto range = elf.mdebug_unit_range("klib.s");
    if (!range) throw std::runtime_error("Missing kernel symbols");
    for (auto &row : elf.syscalls(*range, symbols))
        if (row.has_num) shim_syscall(row.num, row.name);
}

int standalone_launch(char *program, int (*boot)(const dfs::Launch &), std::filesystem::path dir) {
    namespace fs = std::filesystem;
    std::error_code error;
    std::vector<fs::path> candidates;
    if (!dir.empty()) {
        candidates.push_back(dir);
    } else {
#ifdef _WIN32
        std::wstring path(32768, 0);
        auto length = GetModuleFileNameW(nullptr, path.data(), path.size());
        if (!length || length == path.size()) return 1;
        path.resize(length);
        candidates.push_back(fs::path(path).parent_path());
#else
        fs::path exe_dir = fs::canonical("/proc/self/exe", error).parent_path();
        if (!error) candidates.push_back(exe_dir);
        fs::path data_root;
        if (const char *xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg) {
            data_root = fs::path(xdg) / "dutyfree2000";
        } else if (const char *home = std::getenv("HOME"); home && *home) {
            data_root = fs::path(home) / ".local/share/dutyfree2000";
        }
        if (!data_root.empty()) {
            candidates.push_back(data_root);
            for (auto &edition : editions) candidates.push_back(data_root / edition.id);
        }
#endif
    }
    for (const auto &candidate : candidates) {
        error.clear();
        if (!fs::is_regular_file(candidate / "disc.bin", error) || error) continue;
        for (auto &edition : editions) {
            error.clear();
            if (!fs::is_regular_file(candidate / edition.boot, error) || error) continue;
            fs::current_path(candidate, error);
#ifdef _WIN32
            if (error || _putenv_s("TS_WINDOW", "1") || _putenv_s("TS_REALTIME", "1")) return 1;
#else
            if (error || setenv("TS_WINDOW", "1", 1) || setenv("TS_REALTIME", "1", 1)) return 1;
#endif
            std::string elf = edition.boot, names = "-", disc = "disc.bin";
            char *args[] = {program, elf.data(), names.data(), disc.data()};
            return dfs::run(4, args, 512u << 20, boot);
        }
    }
    return dfs::run(1, &program, 512u << 20, boot);
}
