// SPDX-License-Identifier: GPL-3.0-or-later
// The simulation callbacks of the game over the guest kernel, and the local players that fill the
// commands. A match over the network runs the same callbacks with the commands of everyone.
#include "boot/game_sim.h"
#include "boot/game_bodies.h"
#include "boot/game_botplayer.h"
#include "boot/game_cast.h"
#include "boot/game_feet.h"
#include "boot/game_look.h"
#include "boot/game_match.h"
#include "boot/game_text.h"
#include "client/in_public.h"
#include "ee/guest_state.h"
#include "g_joy_input.h"
#include "g_public.h"
extern "C" {
#include "g_rng.h"
}
#include "shim.h"
#include "sys/sys_public.h"
#include "sys/sys_save.h"
#include "sys/sys_time.h"
#include <algorithm>
#include <charconv>
#include <cstring>
#include <exception>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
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
/** How long a match rests before it looks at the network again, and how many ticks it may fall
 *  behind the clock before it stops catching up. */
constexpr uint64_t kNetRestNs = dfs::sys::kNsPerMillisecond;
constexpr uint64_t kLateTicks = 5;
/** The modes of kNetModeCvar. */
constexpr unsigned kHostMode = 1, kJoinMode = 2;
constexpr unsigned kLastPort = 65535;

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
    std::unique_ptr<match::Match> match;
    bool seeded = false; // the guest took over the seed of the match
    uint64_t due_ns = 0; // when the next tick of a match may run
    MoTechController local{};
    uint64_t next_tick = 0;
    uint64_t newest_tick = 0; // the newest tick that ran, so that an older one runs unseen
    bool any_ran = false;
    std::exception_ptr failure;
    Engine *engine = nullptr;
    MoTechTickRate rate{}; // the rate the engine follows, none before the start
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

/** The longest a corpse fade waits, a day. */
constexpr int kLongestCorpseFade = 86400;

/** Reads a whole number of seconds that kCorpseFadeCvar takes. Empty for any other text. */
std::optional<int> fade_of(const char *text) {
    const char *end = text + std::strlen(text);
    int value = 0;
    const auto read = std::from_chars(text, end, value);
    const bool unread = read.ec != std::errc{} || read.ptr != end;
    if (unread || value < bodies::kNeverFade || value > kLongestCorpseFade) {
        return {};
    }
    return value;
}

/** The value of kCorpseFadeCvar, which its rule has checked. */
int corpse_fade(const Engine &engine) {
    const auto value = fade_of(engine.get(kCorpseFadeCvar));
    if (!value) {
        throw std::runtime_error(std::string(kCorpseFadeCvar) + " is not a number of seconds");
    }
    return *value;
}

/** The pad that the guest reads for a command. */
GamePad guest_pad(const MoTechMoveCmd &cmd) {
    static_assert(kStickAxisCount == kGamePadAxes);
    const PadInput input = pad_of(cmd);
    GamePad pad{.connected = true,
                .buttons = input.buttons,
                .axes = {},
                .look = {input.look.yaw, input.look.pitch}};
    std::copy_n(input.axes, kStickAxisCount, pad.axes);
    return pad;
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
            game_feed_pad(player, connected ? guest_pad(input->cmds[player]) : GamePad{});
        }
        const bool again = g_sim.any_ran && input->tick <= g_sim.newest_tick;
        k_run_field(again);
        bodies::step();
        if (!again) {
            g_sim.newest_tick = input->tick;
            g_sim.any_ran = true;
        }
        return MOTECH_OK;
    });
}

/** Digests the guest. */
int hash_guest(void *, uint64_t *out) {
    return guarded([&] {
        *out = guest_hash();
        return int{MOTECH_OK};
    });
}

/** Saves the guest. While the memories are watched, as in a rollback, only what changed is copied.
 */
int save_guest(void *, void *bytes, size_t capacity, size_t *size) {
    return guarded([&] {
        const std::span room{static_cast<uint8_t *>(bytes), capacity};
        *size = kGuestStateBytes;
        return status_of(guest_watching() ? guest_save_changed(room) : guest_save(room));
    });
}

/** Puts a saved guest back. The load only reads the bytes. */
int restore_guest(void *, const void *bytes, size_t size) {
    return guarded([&] {
        auto *saved = const_cast<uint8_t *>(static_cast<const uint8_t *>(bytes));
        const std::span room{saved, size};
        return status_of(guest_watching() ? guest_load_changed(room) : guest_load(room));
    });
}

/** The whole tick state: the guest with its random record and its bodies. */
constexpr MoTechStatePart kParts[] = {
    {"guest", nullptr, kGuestStateBytes, save_guest, restore_guest, hash_guest}};

/** Gives the random record of the world. */
MoTechSharedRandom *shared_random(void *) {
    return game_rng_shared();
}

/** Fills the command of a local player from the host pad, at the field the tick will show. */
int fill_local(void *, MoTechParticipantId player, uint64_t tick, MoTechMoveCmd *out) {
    return guarded([&] {
        binding::pads().commit(player, g_sim.rate);
        PadInput pad = pad_input(k_vblank_count() + 1, player);
        if (player == 0) {
            botplayer::drive(pad);
        }
        *out = command_of(pad, tick);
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

/** Lets the engine follow a guest that switched between the two video standards. */
void follow_rate() {
    const MoTechTickRate rate = k_tick_rate();
    if (!motech_tick_rate_equal(rate, g_sim.rate)) {
        g_sim.engine->set_tick_rate(rate);
        g_sim.rate = rate;
    }
}

/** Reads the pad of a seat for a tick of a match. Tick zero shows the first field. */
MoTechMoveCmd read_seat(uint32_t seat, uint64_t tick) {
    binding::pads().commit(seat, g_sim.rate);
    return command_of(pad_input(tick + 1, seat), tick);
}

/** Runs the next tick of a match once its time has come and every command is here. */
void run_match_tick() {
    const uint64_t tick_ns = dfs::sys::tick_ns(g_sim.rate), now = dfs::sys::monotonic_ns();
    if (!g_sim.match->ready()) {
        dfs::sys::idle_until(now + kNetRestNs);
        return;
    }
    if (!g_sim.seeded) {
        game_rng_reseed(g_sim.match->seed(), 1);
        g_sim.seeded = true;
        g_sim.due_ns = now;
    }
    if (now < g_sim.due_ns) {
        dfs::sys::idle_until(std::min(g_sim.due_ns, now + kNetRestNs));
        return;
    }
    if (!g_sim.match->step(read_seat)) {
        dfs::sys::idle_until(now + kNetRestNs);
        return;
    }
    ++g_sim.next_tick;
    const bool late = now > g_sim.due_ns + kLateTicks * tick_ns;
    g_sim.due_ns = (late ? now : g_sim.due_ns) + tick_ns;
}

/** Runs the next tick of the local game. */
void run_tick() {
    if (!k_alive()) {
        return;
    }
    if (g_sim.match) {
        run_match_tick();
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

/** Reads a whole number of a cvar. The rule of the cvar has checked it. */
unsigned number(const Engine &engine, const char *name) {
    const char *text = engine.get(name);
    unsigned value = 0;
    const char *end = text + std::strlen(text);
    const auto read = std::from_chars(text, end, value);
    if (read.ec != std::errc{} || read.ptr != end) {
        throw std::runtime_error(std::string(name) + " is not a number: " + text);
    }
    return value;
}

/** Gives the rule of a cvar that takes the whole numbers of a range. */
Engine::Accepts within(unsigned low, unsigned high) {
    return [low, high](const char *text) {
        const char *end = text + std::strlen(text);
        unsigned value = 0;
        const auto read = std::from_chars(text, end, value);
        const bool whole = read.ec == std::errc{} && read.ptr == end;
        return whole && value >= low && value <= high;
    };
}

/** Opens the match that the cvars describe. The cards stay out of it, since a card file holds the
 *  time of its machine. */
std::unique_ptr<match::Match> open_match(const Engine &engine, unsigned mode, uint32_t tier) {
    if (!k_stepped()) {
        throw std::runtime_error("net_mode needs diag_realtime 0, since a match runs on the clock "
                                 "of the work and not of the host");
    }
    match::Setup setup;
    setup.host = mode == kHostMode;
    setup.tier = tier == MOTECH_SIM_TIER_ROLLBACK ? tier : uint32_t{MOTECH_SIM_TIER_LOCKSTEP};
    setup.players = number(engine, kNetPlayersCvar);
    setup.seats = number(engine, kNetSeatsCvar);
    setup.port = static_cast<uint16_t>(number(engine, kNetPortCvar));
    setup.address = engine.get(kNetAddressCvar);
    setup.passphrase = engine.get(kNetPassphraseCvar);
    setup.seed = game_rng_shared()->seed;
    setup.rate = k_tick_rate();
    setup.rules = std::string(game_version()) + "|ragdoll " + engine.get(kRagdollCvar) +
                  "|footik " + engine.get(kFootIkCvar) + "|corpsefade " +
                  engine.get(kCorpseFadeCvar) + "|cast" + cast::rules() + "|text" + text::rules();
    if (!sys::save::insert(false, false)) {
        throw std::runtime_error("Cannot take the memory cards out");
    }
    return std::make_unique<match::Match>(setup, ops());
}

/** Lets the host steer player one. It hears the characters through the ragdolls, and a match
 *  with other machines takes no such player. */
void start_botplayer(const Engine &engine) {
    if (number(engine, kRagdollCvar) == 0 || number(engine, kNetModeCvar) != 0) {
        throw std::runtime_error("g_botplayer needs g_ragdoll 1 and net_mode 0");
    }
    botplayer::start(game_view_player_pointer);
}

/** The seat of this machine that plays a player. Alone, every player has its own. */
std::optional<unsigned> seat_of(unsigned player) {
    return g_sim.match ? g_sim.match->seat_of(player) : player;
}

/** Creates the ring of a tier. */
MoTechRollback *create_ring(uint32_t tier) {
    MoTechRollbackConfig config{};
    config.table = MOTECH_TABLE_HEADER(MoTechRollbackConfig);
    config.tier = tier;
    config.authority = 1;
    config.tick_rate = k_tick_rate();
    config.sim = &ops();
    config.history_ticks = kHistoryTicks;
    config.resim_ticks = tier == MOTECH_SIM_TIER_ROLLBACK ? kResimTicks : 0;
    MoTechRollback *ring = nullptr;
    require(motech_rollback_create(&config, &ring), "Cannot create the match");
    return ring;
}
} // namespace

std::string apply_bodies(bool ragdoll, int corpse_fade) {
    if (!g_sim.engine) {
        return {};
    }
    if (g_sim.match || g_sim.ring) {
        return "Ragdolls cannot change in a match";
    }
    if (ragdoll != bodies::listening()) {
        if (!ragdoll && number(*g_sim.engine, botplayer::kCvar) != 0) {
            return "The bot player needs Ragdolls on";
        }
        if (ragdoll) {
            bodies::start(k_tick_rate());
        } else {
            bodies::retire();
            if (number(*g_sim.engine, kFootIkCvar) != 0) {
                bodies::open(k_tick_rate()); // the feet stand on its level
            }
        }
    }
    if (ragdoll) {
        bodies::keep_corpses(corpse_fade);
    }
    return {};
}

MoTechMoveCmd command_of(const PadInput &pad, uint64_t tick) {
    MoTechMoveCmd cmd{};
    cmd.tick = static_cast<uint32_t>(tick);
    cmd.buttons = pad.buttons;
    // The two angles are the turn of this tick, since the guest turns its view by the sticks too.
    cmd.yaw = static_cast<uint32_t>(pad.look.yaw);
    cmd.pitch = static_cast<uint32_t>(pad.look.pitch);
    for (size_t axis = 0; axis < kStickAxisCount; ++axis) {
        cmd.axes[axis] = static_cast<int16_t>((pad.axes[axis] - kStickCenterByte) * kAxisScale);
    }
    return cmd;
}

PadInput pad_of(const MoTechMoveCmd &cmd) {
    PadInput pad;
    pad.buttons = static_cast<uint16_t>(cmd.buttons);
    pad.look = {static_cast<int32_t>(cmd.yaw), static_cast<int32_t>(cmd.pitch)};
    for (size_t axis = 0; axis < kStickAxisCount; ++axis) {
        pad.axes[axis] = static_cast<uint8_t>(cmd.axes[axis] / kAxisScale + kStickCenterByte);
    }
    return pad;
}

const MoTechSimOps &ops() {
    static const MoTechSimOps table = [] {
        MoTechSimOps out{};
        out.table = MOTECH_TABLE_HEADER(MoTechSimOps);
        out.capabilities =
            MOTECH_SIM_CAP_STEP_WORLD | MOTECH_SIM_CAP_WORLD_STATE | MOTECH_SIM_CAP_SHARED_RANDOM;
        out.state = {kParts, static_cast<uint32_t>(std::size(kParts)), 0};
        out.step_world = step_world;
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
    // Those that change what a tick gives belong to its saved state.
    engine.declare(kRagdollCvar, "1", within(0, 1), Engine::Reader::Tick);
    engine.declare(
        kCorpseFadeCvar, std::to_string(bodies::kDefaultCorpseFade),
        [](const char *text) { return fade_of(text).has_value(); }, Engine::Reader::Tick);
    engine.declare(kFootIkCvar, "0", within(0, 1), Engine::Reader::Tick);
    engine.declare(botplayer::kCvar, "0", within(0, 1));
    engine.declare(kNetModeCvar, "0", within(0, kJoinMode));
    engine.declare(kNetPlayersCvar, "2", within(2, kGuestPlayers));
    engine.declare(kNetSeatsCvar, "1", within(1, kGuestPlayers));
    engine.declare(kNetPortCvar, "27960", within(1, kLastPort));
    engine.declare(kNetAddressCvar, "", [](const char *) { return true; });
    if (motech_cvar_register(engine.cvars(), kNetPassphraseCvar, "", 0) == nullptr) {
        throw std::logic_error("Cannot declare the passphrase");
    }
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
    const bool footik = number(engine, kFootIkCvar) != 0;
    if (number(engine, kRagdollCvar) != 0) {
        bodies::start(k_tick_rate());
        bodies::keep_corpses(corpse_fade(engine));
    } else if (footik) {
        bodies::open(k_tick_rate()); // the feet stand on its level
    }
    if (footik) {
        feet::start();
    }
    look::start(seat_of);
    if (number(engine, botplayer::kCvar) != 0) {
        start_botplayer(engine);
    }
    if (const unsigned mode = number(engine, kNetModeCvar); mode != 0) {
        g_sim.match = open_match(engine, mode, tier);
        guest_watch(true); // the match digests every tick, and rollback saves every tick
    } else if (tier != 0) {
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

bool networked() {
    return g_sim.match != nullptr;
}

uint64_t digests_equal() {
    return g_sim.match ? g_sim.match->digests_equal() : 0;
}

Settled settled() {
    if (!g_sim.match) {
        return {};
    }
    const match::Digest &newest = g_sim.match->newest_digest();
    return {newest.tick, newest.value, newest.held};
}

uint64_t corrected() {
    return g_sim.match ? g_sim.match->corrected() : 0;
}

uint64_t ticks() {
    return g_sim.next_tick;
}

void stop() {
    guest_watch(false);
    botplayer::stop();
    look::stop();
    feet::stop();
    bodies::stop();
    g_sim = Sim{};
}
} // namespace dfs::sim
