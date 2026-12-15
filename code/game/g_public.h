// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_promote.h"
#include <cstdint>
#include <optional>

struct R5900Context;

// Addresses in a SIF call are guest addresses, including the completion callback.
struct game_import_t {
    void (*kernel_trap)(int number, R5900Context *ctx);
    bool (*sif_call)(uint32_t server, uint32_t fn, uint32_t send, uint32_t ssize,
                     uint32_t recv, uint32_t rsize, uint32_t endfn, uint32_t endarg);
    uint64_t (*mmio_read)(uint32_t addr, int width, R5900Context *ctx);
    void (*mmio_write)(uint32_t addr, int width, uint64_t value, R5900Context *ctx);
    void (*mmio_write128)(uint32_t addr, const uint8_t *data);
};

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
