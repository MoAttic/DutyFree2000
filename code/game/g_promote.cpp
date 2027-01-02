// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_anim_native.h"
#include "g_bg_native.h"
#include "g_bullet_native.h"
#include "g_cam_native.h"
#include "g_challenge_native.h"
#include "g_cheats_native.h"
#include "g_chr_native.h"
#include "g_crc_native.h"
#include "g_debugmenu_native.h"
#include "g_decal_native.h"
#include "g_demo_native.h"
#include "g_dl_native.h"
#include "g_em_native.h"
#include "g_enemy_native.h"
#include "g_file_native.h"
#include "g_front_mpg_native.h"
#include "g_front_native.h"
#include "g_frontfx_native.h"
#include "g_frontred_native.h"
#include "g_game_native.h"
#include "g_guest.h"
#include "g_gun_native.h"
#include "g_ilink_native.h"
#include "g_image_native.h"
#include "g_imageproc_native.h"
#include "g_inflate_native.h"
#include "g_ingame_native.h"
#include "g_joy_native.h"
#include "g_lv_native.h"
#include "g_lvsetup_native.h"
#include "g_matrix_native.h"
#include "g_mcard_native.h"
#include "g_mcseq_native.h"
#include "g_mem_native.h"
#include "g_memdb_native.h"
#include "g_misc_native.h"
#include "g_mm_dialogs_native.h"
#include "g_mm_menus_native.h"
#include "g_mm_objs_native.h"
#include "g_music_native.h"
#include "g_ob_native.h"
#include "g_pad_native.h"
#include "g_particle_native.h"
#include "g_player_native.h"
#include "g_preload_native.h"
#include "g_profile_native.h"
#include "g_prop_native.h"
#include "g_public.h"
#include "g_quaternion_native.h"
#include "g_rnd_native.h"
#include "g_roomlight_native.h"
#include "g_rtc_native.h"
#include "g_sceecd_native.h"
#include "g_signon_native.h"
#include "g_sound_native.h"
#include "g_special_native.h"
#include "g_specialfx_native.h"
#include "g_stats_native.h"
#include "g_text_native.h"
#include "g_timer_native.h"
#include "g_timers_native.h"
#include "g_trig_native.h"
#include "g_unlock_native.h"
#include "g_window_native.h"
#include "g_zbtest_native.h"
#include "g_zoombox_native.h"
#include "sys/sys_diagnostics.h"
#include <algorithm>
#include <array>
#include <string_view>
#include <vector>

namespace {
/** The native functions of every guest unit by their name alone, as the table of promoted.tsv names
 *  them. Each one runs on its own unit, so this struct is never made. */
struct Call : AnimUnit,
              BgUnit,
              BulletUnit,
              CamUnit,
              ChallengeUnit,
              CheatsUnit,
              ChrUnit,
              CrcUnit,
              DebugMenuUnit,
              DecalUnit,
              DemoUnit,
              DlUnit,
              EmUnit,
              EnemyUnit,
              FileUnit,
              FrontUnit,
              FrontMpgUnit,
              FrontFxUnit,
              FrontRedUnit,
              GameUnit,
              GunUnit,
              IlinkUnit,
              ImageUnit,
              ImageProcUnit,
              InflateUnit,
              IngameUnit,
              JoyUnit,
              LvUnit,
              LvSetupUnit,
              MatrixUnit,
              McardUnit,
              McseqUnit,
              MemUnit,
              MemdbUnit,
              MiscUnit,
              MmDialogsUnit,
              MmMenusUnit,
              MmObjsUnit,
              MusicUnit,
              ObUnit,
              PadUnit,
              ParticleUnit,
              PlayerUnit,
              PreloadUnit,
              ProfileUnit,
              PropUnit,
              QuaternionUnit,
              RndUnit,
              RoomLightUnit,
              RtcUnit,
              SceecdUnit,
              SignonUnit,
              SoundUnit,
              SpecialUnit,
              SpecialFxUnit,
              StatsUnit,
              TextUnit,
              TimerUnit,
              TimersUnit,
              TrigUnit,
              UnlockUnit,
              WindowUnit,
              ZbTestUnit,
              ZoomBoxUnit {};

/** The handler of a native function, as the table of promoted.tsv writes it. */
template <auto function> constexpr game_native_fn invoke = guest_function<function>;

#include "promoted.inc"
static_assert(std::ranges::equal(versions, kGuestEditions) &&
              std::size(versions) == std::size(kGuestSymbols));

/** Index of a function slot is its byte offset from the table base divided by this shift. */
constexpr uint32_t kSlotShiftBits = 2;

/** Guest functions start on a word boundary, so these low address bits must be clear. */
constexpr uint32_t kSlotAlignMask = 3u;

/** Finds the index of a version name in the version list, or the list size when unknown. */
size_t version_index(const char *name) noexcept {
    for (size_t i = 0; name && i < std::size(versions); ++i) {
        if (versions[i] == name) {
            return i;
        }
    }
    return std::size(versions);
}

std::array<std::vector<game_native_fn>, std::size(versions)> handlers;
size_t active = version_index(TS_VERSION);

/** Counts the function slots the generated table holds. */
inline uint32_t promote_slot_count() {
    if (g_ps2RecompiledFunctionTableEnd <= g_ps2RecompiledFunctionTableBase) {
        return 0;
    }
    return (g_ps2RecompiledFunctionTableEnd - g_ps2RecompiledFunctionTableBase) >> kSlotShiftBits;
}

/** Maps a guest address to its table slot and tells whether the address names a valid slot. */
inline bool promote_slot(uint32_t address, uint32_t &slot) {
    if ((address & kSlotAlignMask) || address < g_ps2RecompiledFunctionTableBase ||
        address >= g_ps2RecompiledFunctionTableEnd) {
        return false;
    }
    slot = (address - g_ps2RecompiledFunctionTableBase) >> kSlotShiftBits;
    return slot < promote_slot_count();
}

/** Tells whether every promoted symbol maps to a valid slot and none replaces another handler.
 * With promotion off a host service may lie outside the table, as in a program of made up
 * functions. */
bool promotions_fit(const std::vector<game_native_fn> &table, bool enabled) {
    for (const auto &entry : symbols) {
        if (!entry.handler) {
            continue;
        }
        uint32_t slot = 0;
        const bool mapped = promote_slot(entry.address[active], slot);
        if (enabled && !mapped) {
            return false;
        }
        const bool held = mapped && slot < table.size() && table[slot];
        if (held && table[slot] != entry.handler) {
            return false;
        }
    }
    return true;
}

/** Installs every promoted handler into the table, or clears its slot when promotion is off. A
 * host service stays either way, since its guest code cannot run on an installed edition. */
void apply_promotions(std::vector<game_native_fn> &table, bool enabled) {
    for (const auto &entry : symbols) {
        if (!entry.handler) {
            continue;
        }
        uint32_t slot = 0;
        if (!promote_slot(entry.address[active], slot)) {
            continue;
        }
        if (enabled || entry.host) {
            table[slot] = entry.handler;
        } else if (slot < table.size()) {
            table[slot] = nullptr;
        }
    }
}
} // namespace

const GuestSymbols *game_symbols() {
    return active < std::size(kGuestSymbols) ? &kGuestSymbols[active] : nullptr;
}

uint32_t game_symbol_address(std::string_view name) {
    for (const auto &entry : symbols) {
        if (entry.name == name && active < handlers.size()) {
            return entry.address[active];
        }
    }
    return 0;
}

/** Names the active game version, or unknown when none is selected. */
const char *game_version() {
    return active < handlers.size() ? versions[active].data() : "unknown";
}

/** Selects the active version by name and tells whether the name is known. */
bool game_promote_select(const char *version) {
    active = version_index(version);
    return active < handlers.size();
}

/** Installs the native handlers of one version into the function table when it fits. */
bool game_register_native_promotions(const char *version) {
    if (!game_promote_select(version)) {
        return false;
    }
    auto &table = handlers[active];
    const bool enabled = dfs::sys::diagnostics().native_promote;
    if (!promotions_fit(table, enabled)) {
        return false;
    }
    const uint32_t slot_count = promote_slot_count();
    if (table.size() < slot_count) {
        table.resize(slot_count, nullptr);
    }
    apply_promotions(table, enabled);
    return true;
}

/** Promotes one guest address to a native handler unless the slot is invalid or taken. */
bool game_promote_address(uint32_t address, game_native_fn handler) {
    uint32_t slot = 0;
    if (!handler || active >= handlers.size() || !promote_slot(address, slot)) {
        return false;
    }
    auto &table = handlers[active];
    const uint32_t slot_count = promote_slot_count();
    if (table.size() < slot_count) {
        table.resize(slot_count, nullptr);
    }
    if (table[slot]) {
        return false;
    }
    table[slot] = handler;
    return true;
}

bool game_promote_wrap(uint32_t address, game_native_fn wrapper, game_native_fn *previous) {
    uint32_t slot = 0;
    if (!wrapper || active >= handlers.size() || !promote_slot(address, slot)) {
        return false;
    }
    auto &table = handlers[active];
    const uint32_t slot_count = promote_slot_count();
    if (table.size() < slot_count) {
        table.resize(slot_count, nullptr);
    }
    *previous = table[slot];
    table[slot] = wrapper;
    return true;
}

/** Promotes a named guest symbol of the active version to a native handler. */
bool game_promote_symbol(const char *symbol, game_native_fn handler) {
    if (!symbol || active >= handlers.size()) {
        return false;
    }
    for (const auto &entry : symbols) {
        if (entry.name == symbol) {
            return game_promote_address(entry.address[active], handler);
        }
    }
    return false;
}

/** Returns the native handler promoted at a guest address, or null when there is none. */
game_native_fn game_promote_lookup(uint32_t address) {
    if (active >= handlers.size()) {
        return nullptr;
    }
    const auto &table = handlers[active];
    uint32_t slot = 0;
    if (table.empty() || !promote_slot(address, slot) || slot >= table.size()) {
        return nullptr;
    }
    return table[slot];
}

/** Returns the handler table of the active version and writes its slot count. */
const game_native_fn *game_promote_table(uint32_t *slot_count) {
    if (active >= handlers.size()) {
        if (slot_count) {
            *slot_count = 0;
        }
        return nullptr;
    }
    const auto &table = handlers[active];
    if (slot_count) {
        *slot_count = static_cast<uint32_t>(table.size());
    }
    return table.empty() ? nullptr : table.data();
}

/** Drops every promoted handler and resets the active version to the build default. */
void game_promote_clear() {
    for (auto &table : handlers) {
        table.clear();
    }
    active = version_index(TS_VERSION);
}
