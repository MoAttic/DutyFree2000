// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
extern "C" {
#include "g_promote.h"
}
#include <cstdint>
#include <functional>
#include <optional>

struct R5900Context;

struct IopCall;

/** The host services the game calls. Addresses in a SIF call are guest addresses, including the
 * completion callback. */
struct game_import_t {
    void (*kernel_trap)(int number, R5900Context *ctx);
    bool (*sif_call)(const IopCall &call);
    uint64_t (*mmio_read)(uint32_t addr, int width, R5900Context *ctx);
    void (*mmio_write)(uint32_t addr, int width, uint64_t value, R5900Context *ctx);
    void (*mmio_write128)(uint32_t addr, const uint8_t *data);
};

/** Runs the guest a little further. The boot calls it until the program ends. */
using GuestDriver = std::function<void()>;

/** The game entry the host receives from GetGameAPI and uses to boot the guest. */
class game_export_t {
    game_import_t host;
    explicit game_export_t(game_import_t imports) : host(imports) {}
    friend std::optional<game_export_t> GetGameAPI(game_import_t);

  public:
    /** Runs the program one field after the other. */
    int boot(uint8_t *rdram, uint32_t entry) const;
    /** Runs the program as far as the driver steps it, until it ends. */
    int boot(uint8_t *rdram, uint32_t entry, const GuestDriver &drive) const;
};

std::optional<game_export_t> GetGameAPI(game_import_t imports);
/** Hears what happens to characters. An empty entry hears nothing, and then no guest byte changes.
 */
struct GameBodyHooks {
    /** A kill, with the guest addresses of the killer, zero for none, and of the victim. */
    void (*killed)(uint32_t killer, uint32_t victim) = nullptr;
    /** The guest rebuilt the bone matrices of an object, whose prop is a character. */
    void (*posed)(uint32_t object, uint32_t prop) = nullptr;
};
/** Installs the listener of the characters, or takes it away with an empty one. */
void game_set_body_hooks(const GameBodyHooks &hooks);
/** The listener that is installed. */
const GameBodyHooks &game_body_hooks();
bool game_register_native_promotions(const char *version);
/** The view widening of one camera player: its address and the last tangent, as the game wrote it
 *  and as it was widened. */
struct GameViewSlot {
    uint32_t player = 0;
    float last[2] = {};
};
/** The camera players the game can have. */
inline constexpr int kGameViewSlots = 8;
/** The widening of every camera player, which a saved state holds. */
inline GameViewSlot g_view_slots[kGameViewSlots];
game_import_t shim_imports();
// Widens the horizontal frustum of the current camera player. The shim calls it after each guest
// matrix multiply with the destination address. A multiply that is not the player's combined matrix
// changes nothing.
void game_view_after_multiply(uint8_t *ram, uint32_t destination);
// The guest address of the currentplayer pointer in the active version, for tests.
uint32_t game_view_player_pointer();
