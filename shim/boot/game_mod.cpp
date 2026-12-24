// SPDX-License-Identifier: GPL-3.0-or-later
// The MoTech game module of the program. It turns the seed of the run into the random numbers of
// the game.
#include "boot/game_mod.h"
#include "client/in_bindings.h"
#include "g_rng.h"
#include <string>

namespace {
/** What the module keeps between its hooks. */
struct GameMod {
    const MoTechHost *host = nullptr;
    const MoTechCvar *seed = nullptr;
};
GameMod g_mod;

/** Finds the seed cvar, which the engine registered, and checks that the engine has the Audio and
 *  Input plugins the game plays through. A nonzero result stops the boot. */
int mod_init(void *self, const MoTechHost *host) {
    auto &mod = *static_cast<GameMod *>(self);
    mod.host = host;
    mod.seed = host->cvar_register(host, MOTECH_CVAR_G_RNGSEED, "0", MOTECH_CVAR_ARCHIVE);
    const bool equipped = host->query_plugin(host, MOTECH_PLUGIN_AUDIO) != nullptr &&
                          host->query_plugin(host, MOTECH_PLUGIN_INPUT) != nullptr;
    return mod.seed != nullptr && equipped ? MOTECH_OK : MOTECH_ERR_CONTRACT;
}

/** Drops what belongs to the engine. */
void mod_shutdown(void *self) {
    *static_cast<GameMod *>(self) = {};
}

/** Reseeds the game. A run with g_rngSeed set also pins the guest generator. */
void mod_reseed(void *self, uint64_t seed) {
    const auto &mod = *static_cast<const GameMod *>(self);
    uint64_t asked = 0;
    const bool pinned = motech_rng_parse_seed(mod.seed->string, &asked) == MOTECH_OK && asked != 0;
    game_rng_reseed(seed, pinned);
    if (uint32_t guest = 0; game_rng_pinned(&guest)) {
        const auto line = "guest rng pinned to " + std::to_string(guest);
        mod.host->log(mod.host, MOTECH_LOG_INFO, line.c_str());
    }
}

// The guest kernel still steps and draws by itself, so nothing advances the engine loop. MoTech
// demands the tick and render hooks, and they have no work while that holds.
/** The fixed step hook. */
void mod_tick(void *, double) {}
/** The draw hook. */
void mod_render(void *, double) {}
/** Hands an input event that no console bind took to the guest pads. */
void mod_input(void *, const MoTechInputEvent *event) {
    binding::pads().handle(*event);
}
} // namespace

const MoTechGameModApi &game_mod() {
    static const MoTechGameModApi api = [] {
        MoTechGameModApi out{};
        out.table = MOTECH_TABLE_HEADER(MoTechGameModApi);
        out.self = &g_mod;
        out.init = mod_init;
        out.shutdown = mod_shutdown;
        out.tick = mod_tick;
        out.render = mod_render;
        out.on_input = mod_input;
        out.reseed = mod_reseed;
        return out;
    }();
    return api;
}
