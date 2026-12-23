// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_promote.h"
#include <cstdint>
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

/** The game entry the host receives from GetGameAPI and uses to boot the guest. */
class game_export_t {
    game_import_t host;
    explicit game_export_t(game_import_t imports) : host(imports) {}
    friend std::optional<game_export_t> GetGameAPI(game_import_t);

  public:
    int boot(uint8_t *rdram, uint32_t entry) const;
};

std::optional<game_export_t> GetGameAPI(game_import_t imports);
bool game_register_native_promotions(const char *version);
game_import_t shim_imports();
// Widens the horizontal frustum of the current camera player. The shim calls it after each guest
// matrix multiply with the destination address. A multiply that is not the player's combined matrix
// changes nothing.
void game_view_after_multiply(uint8_t *ram, uint32_t destination);
// The guest address of the currentplayer pointer in the active version, for tests.
uint32_t game_view_player_pointer();
