// SPDX-License-Identifier: GPL-3.0-or-later
// The simulation callbacks of the game over the guest kernel, and the local players that fill the
// commands. No session is opened here. A match over the network adds its own controllers.
#include "boot/game_sim.h"
#include "client/in_public.h"
#include "client/snd_clock.h"
#include "client/snd_public.h"
#include "ee/guest_state.h"
#include "g_rng.h"
#include "iop/pad.h"
#include "shim.h"
#include <exception>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

extern "C" {
#include <motech/shared_random.h>
}

namespace dfs::sim {
namespace {
/** The scale between a stick byte and a command axis, which spans 16 bits around zero. */
constexpr int kAxisScale = 256;
/** The settings a ring starts from. */
constexpr uint32_t kHistoryTicks = MOTECH_ROLLBACK_HISTORY_USUAL_TICKS;
constexpr uint32_t kResimTicks = MOTECH_ROLLBACK_RESIM_USUAL_TICKS;
/** The two field rates of the console as exact integers. */
constexpr MoTechTickRate kNtscRate = {60000, 1001 * MOTECH_NS_PER_SECOND};
constexpr MoTechTickRate kPalRate = {50, MOTECH_NS_PER_SECOND};
constexpr uint64_t kPalFieldNs = dfs::client::TickCadence::kPalFieldNs;

/** Frees a tick ring. */
struct RingDelete {
    /** Destroys the ring with its worlds. */
    void operator()(MoTechRollback *ring) const {
        motech_rollback_destroy(ring);
    }
};
/** Frees the table of players. */
struct ParticipantsDelete {
    /** Destroys the table. */
    void operator()(MoTechParticipants *participants) const {
        motech_participants_destroy(participants);
    }
};

/** What the simulation keeps between ticks. */
struct Sim {
    std::unique_ptr<MoTechParticipants, ParticipantsDelete> players;
    std::unique_ptr<MoTechRollback, RingDelete> ring;
    MoTechController local{};
    uint64_t next_tick = 0;
    uint64_t newest_tick = 0; // the newest tick that ran, so that an older one runs unseen
    bool any_ran = false;
    std::exception_ptr failure;
    Engine *engine = nullptr;
    uint64_t field_ns = 0; // the field period the tick rate of the engine follows
};
Sim g_sim;

/** Throws when a MoTech call did not succeed. */
void require(int status, const char *what) {
    if (status < 0) {
        throw std::runtime_error(std::string(what) + ": " + motech_status_name(status));
    }
}

/** Runs an action for a C caller and keeps an exception for the host side. */
template <class Action> int guarded(Action action) noexcept {
    try {
        return action();
    } catch (...) {
        if (!g_sim.failure) {
            g_sim.failure = std::current_exception();
        }
        return MOTECH_ERR_CONTRACT;
    }
}

/** Gives a result of the state code as a MoTech status. */
int status_of(guest::StateResult result) {
    switch (result) {
    case guest::StateResult::Ok:
        return MOTECH_OK;
    case guest::StateResult::NotFlat:
        return MOTECH_ERR_UNSUPPORTED;
    case guest::StateResult::WrongVersion:
        return MOTECH_ERR_VERSION;
    case guest::StateResult::TooSmall:
        return MOTECH_ERR_FULL;
    case guest::StateResult::WrongSize:
        break;
    }
    return MOTECH_ERR_FORMAT;
}

/** Runs one guest field with the pads of the commands. A tick that already ran is not shown. */
int step_world(void *, const MoTechSimInput *input) {
    return guarded([&]() -> int {
        if (!k_alive()) {
            return MOTECH_ERR_INVALID;
        }
        motech_shared_random_advance(game_rng_shared());
        for (unsigned player = 0; player < kGuestPlayers; ++player) {
            const bool connected = ((input->participants >> player) & 1u) != 0;
            pad_feed(player, {connected, connected ? pad_of(input->cmds[player]) : PadInput{}});
        }
        const bool again = g_sim.any_ran && input->tick <= g_sim.newest_tick;
        k_run_field(again);
        if (!again) {
            g_sim.newest_tick = input->tick;
            g_sim.any_ran = true;
        }
        return MOTECH_OK;
    });
}

/** Digests the guest. */
int hash_world(void *, uint64_t *out) {
    return guarded([&] {
        *out = guest_hash();
        return int{MOTECH_OK};
    });
}

/** Saves the guest into a slot of the ring. */
int world_save(void *, void *state) {
    return guarded([&] {
        return status_of(guest_save_changed({static_cast<uint8_t *>(state), kGuestStateBytes}));
    });
}

/** Loads the guest from a slot of the ring. The load only reads the bytes. */
int world_load(void *, const void *state) {
    return guarded([&] {
        auto *bytes = const_cast<uint8_t *>(static_cast<const uint8_t *>(state));
        return status_of(guest_load_changed({bytes, kGuestStateBytes}));
    });
}

/** Gives the random record of the world. */
MoTechSharedRandom *shared_random(void *) {
    return game_rng_shared();
}

/** Fills the command of a local player from the host pad, at the field the tick will show. */
int fill_local(void *, MoTechParticipantId player, uint64_t tick, MoTechMoveCmd *out) {
    return guarded([&] {
        *out = command_of(pad_input(k_vblank_count() + 1, player), tick);
        return int{MOTECH_OK};
    });
}

/** Adds the pads that were plugged in and removes the ones that were pulled out. */
void follow_pads() {
    for (unsigned player = 0; player < kGuestPlayers; ++player) {
        const auto id = static_cast<MoTechParticipantId>(player);
        const bool known = motech_participants_find(g_sim.players.get(), id) != nullptr;
        if (pad_connected(player) == known) {
            continue;
        }
        if (known) {
            require(motech_participants_remove(g_sim.players.get(), id), "Cannot remove a player");
            continue;
        }
        MoTechParticipant record{};
        record.id = id;
        record.controller = MOTECH_CONTROLLER_LOCAL_HUMAN;
        record.seat = static_cast<uint8_t>(player);
        require(motech_participants_add(g_sim.players.get(), &record, &g_sim.local),
                "Cannot add a player");
    }
}

/** Hands the commands of a tick to the ring and lets it step. */
void advance_ring(uint64_t tick, uint64_t mask, const MoTechMoveCmd *cmds) {
    MoTechRollback *ring = g_sim.ring.get();
    require(motech_rollback_set_participants(ring, mask, mask), "Cannot set the players");
    for (unsigned player = 0; player < kGuestPlayers; ++player) {
        if (((mask >> player) & 1u) != 0) {
            require(motech_rollback_store(ring, static_cast<MoTechParticipantId>(player), tick,
                                          &cmds[player]),
                    "Cannot store a command");
        }
    }
    require(motech_rollback_advance(ring), "Cannot step the match");
}

/** Gives the exact rate of a field period. */
MoTechTickRate rate_of(uint64_t field_ns) {
    return field_ns == kPalFieldNs ? kPalRate : kNtscRate;
}

/** Lets the engine follow a guest that switched between the two video standards. */
void follow_rate() {
    const uint64_t field_ns = audio_vblank_ns();
    if (field_ns != g_sim.field_ns) {
        g_sim.engine->set_tick_rate(rate_of(field_ns));
        g_sim.field_ns = field_ns;
    }
}

/** Runs the next tick of the local game. */
void run_tick() {
    if (!k_alive()) {
        return;
    }
    follow_pads();
    MoTechMoveCmd cmds[MOTECH_PARTICIPANT_MAX];
    uint64_t repeated = 0;
    const uint64_t tick = g_sim.next_tick;
    require(motech_participants_fill(g_sim.players.get(), tick, cmds, &repeated),
            "Cannot fill the commands");
    const uint64_t mask = motech_participants_mask(g_sim.players.get());
    if (g_sim.ring) {
        advance_ring(tick, mask, cmds);
    } else {
        const MoTechSimInput input{tick, mask, cmds};
        require(step_world(nullptr, &input), "Cannot step the game");
    }
    ++g_sim.next_tick;
    follow_rate();
}

/** Creates the ring of a tier. */
MoTechRollback *create_ring(uint32_t tier) {
    MoTechRollbackConfig config{};
    config.table = MOTECH_TABLE_HEADER(MoTechRollbackConfig);
    config.tier = tier;
    config.authority = 1;
    config.tick_rate = rate_of(audio_vblank_ns());
    config.sim = &ops();
    config.history_ticks = kHistoryTicks;
    config.resim_ticks = tier == MOTECH_SIM_TIER_ROLLBACK ? kResimTicks : 0;
    MoTechRollback *ring = nullptr;
    require(motech_rollback_create(&config, &ring), "Cannot create the match");
    return ring;
}
} // namespace

MoTechMoveCmd command_of(const PadInput &pad, uint64_t tick) {
    MoTechMoveCmd cmd{};
    cmd.tick = static_cast<uint32_t>(tick);
    cmd.buttons = pad.buttons;
    for (size_t axis = 0; axis < kStickAxisCount; ++axis) {
        cmd.axes[axis] = static_cast<int16_t>((pad.axes[axis] - kStickCenterByte) * kAxisScale);
    }
    return cmd;
}

PadInput pad_of(const MoTechMoveCmd &cmd) {
    PadInput pad;
    pad.buttons = static_cast<uint16_t>(cmd.buttons);
    for (size_t axis = 0; axis < kStickAxisCount; ++axis) {
        pad.axes[axis] = static_cast<uint8_t>(cmd.axes[axis] / kAxisScale + kStickCenterByte);
    }
    return pad;
}

const MoTechSimOps &ops() {
    static const MoTechSimOps table = [] {
        MoTechSimOps out{};
        out.table = MOTECH_TABLE_HEADER(MoTechSimOps);
        out.capabilities = MOTECH_SIM_CAP_STEP_WORLD | MOTECH_SIM_CAP_HASH_WORLD |
                           MOTECH_SIM_CAP_WORLD_STATE | MOTECH_SIM_CAP_SHARED_RANDOM;
        out.world_state_bytes = kGuestStateBytes;
        out.step_world = step_world;
        out.hash_world = hash_world;
        out.world_save = world_save;
        out.world_load = world_load;
        out.shared_random = shared_random;
        return out;
    }();
    return table;
}

void declare(Engine &engine) {
    engine.declare(kTierCvar, "0", [](const char *value) {
        const std::string text = value;
        return text == "0" || text == "1" || text == "3";
    });
}

void start(Engine &engine) {
    stop();
    const auto tier = static_cast<uint32_t>(std::stoul(engine.get(kTierCvar)));
    if (tier != 0 && !k_stepped()) {
        throw std::runtime_error("sim_tier needs diag_realtime 0, since a match runs on the clock "
                                 "of the work and not of the host");
    }
    g_sim.players.reset(motech_participants_create());
    if (!g_sim.players) {
        throw std::runtime_error("Cannot create the players");
    }
    g_sim.engine = &engine;
    follow_rate();
    g_sim.local.table = MOTECH_TABLE_HEADER(MoTechController);
    g_sim.local.kind = MOTECH_CONTROLLER_LOCAL_HUMAN;
    g_sim.local.fill = fill_local;
    if (tier != 0) {
        g_sim.ring.reset(create_ring(tier));
        require(motech_rollback_reset(g_sim.ring.get(), 0), "Cannot start the match");
        guest_watch(tier == MOTECH_SIM_TIER_ROLLBACK);
    }
}

void tick() noexcept {
    if (g_sim.players && !g_sim.failure) {
        (void)guarded([] {
            run_tick();
            return int{MOTECH_OK};
        });
    }
}

void check() {
    if (g_sim.failure) {
        std::rethrow_exception(std::exchange(g_sim.failure, nullptr));
    }
}

void stop() {
    guest_watch(false);
    g_sim = Sim{};
}
} // namespace dfs::sim
