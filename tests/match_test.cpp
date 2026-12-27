// SPDX-License-Identifier: GPL-3.0-or-later
// Two machines of a match inside this process, over the simulated network of MoTech on a virtual
// clock. The world is a small sum over the commands, so a wrong, missing or misplaced command
// changes every later digest. Equal runs give equal results, since nothing here reads a clock.
#include "boot/game_match.h"
#include "dfs_check.h"
#include <cstdio>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

extern "C" {
#include <motech/net.h>
#include <motech/shared_random.h>
}

namespace {
using dfs::match::Digest;
using dfs::match::Match;

constexpr MoTechTickRate kRate = {60000, 1001 * MOTECH_NS_PER_SECOND};
constexpr uint64_t kTickNs = 16'683'350, kSeed = 77, kPrime = 1099511628211ull;
constexpr uint16_t kPort = 27960;
constexpr uint64_t kFrames = 240;

int save_sum(void *self, void *bytes, size_t capacity, size_t *size) {
    if (capacity < sizeof(uint64_t)) {
        return MOTECH_ERR_FULL;
    }
    motech_state_put_u64(static_cast<uint8_t *>(bytes), *static_cast<const uint64_t *>(self));
    *size = sizeof(uint64_t);
    return MOTECH_OK;
}
int restore_sum(void *self, const void *bytes, size_t size) {
    if (size != sizeof(uint64_t)) {
        return MOTECH_ERR_FORMAT;
    }
    *static_cast<uint64_t *>(self) = motech_state_get_u64(static_cast<const uint8_t *>(bytes));
    return MOTECH_OK;
}
int hash_sum(void *self, uint64_t *out) {
    *out = *static_cast<const uint64_t *>(self);
    return MOTECH_OK;
}

/** A world of two state parts: the random record, and a sum over every command. */
struct World {
    MoTechSharedRandom shared{};
    uint64_t sum = MOTECH_STATE_HASH_START;
    MoTechStatePart parts[2]{};

    World() {
        motech_shared_random_start(&shared, kSeed);
        CHECK(motech_shared_random_state_part(&shared, &parts[0]) == MOTECH_OK);
        parts[1] = {"sum", &sum, sizeof sum, save_sum, restore_sum, hash_sum};
    }
    World(const World &) = delete;
    World &operator=(const World &) = delete;
    void mix(uint64_t value) {
        sum = (sum ^ value) * kPrime;
    }
};

int step_world(void *self, const MoTechSimInput *input) {
    auto &world = *static_cast<World *>(self);
    motech_shared_random_advance(&world.shared);
    world.mix(input->tick);
    for (unsigned player = 0; player < 2; ++player) {
        const MoTechMoveCmd &cmd = input->cmds[player];
        world.mix(cmd.buttons);
        world.mix(static_cast<uint16_t>(cmd.axes[0]));
    }
    return MOTECH_OK;
}
MoTechSharedRandom *shared_random(void *self) {
    return &static_cast<World *>(self)->shared;
}

MoTechSimOps ops_of(World &world) {
    MoTechSimOps out{};
    out.table = MOTECH_TABLE_HEADER(MoTechSimOps);
    out.self = &world;
    out.capabilities =
        MOTECH_SIM_CAP_STEP_WORLD | MOTECH_SIM_CAP_WORLD_STATE | MOTECH_SIM_CAP_SHARED_RANDOM;
    out.state = {world.parts, static_cast<uint32_t>(std::size(world.parts)), 0};
    out.step_world = step_world;
    out.shared_random = shared_random;
    return out;
}

/** The scripted command of a player. It changes every few ticks, at other ticks for each player. */
MoTechMoveCmd command(uint32_t player, uint64_t tick) {
    MoTechMoveCmd cmd{};
    cmd.tick = static_cast<uint32_t>(tick);
    cmd.buttons = static_cast<uint32_t>((tick / (5 + player) * 37 + player) & 0xFFFF);
    cmd.axes[0] = static_cast<int16_t>(tick / 7 * 256);
    return cmd;
}

/** The digest after a tick of a world that knew every command at once. */
uint64_t straight(uint64_t last) {
    World world;
    for (uint64_t tick = 0; tick <= last; ++tick) {
        MoTechMoveCmd cmds[MOTECH_PARTICIPANT_MAX]{};
        cmds[0] = command(0, tick);
        cmds[1] = command(1, tick);
        const MoTechSimInput input{tick, 3, cmds};
        CHECK(step_world(&world, &input) == MOTECH_OK);
    }
    const MoTechSimOps ops = ops_of(world);
    MoTechStateHash digest{};
    CHECK(motech_state_hash(&ops.state, &digest) == MOTECH_OK);
    return digest.total;
}

double clock_seconds(void *user) {
    const auto *net = static_cast<const MoTechNetApi *>(user);
    return static_cast<double>(net->clock_ns(net->self)) * 1e-9;
}

/** One machine: its endpoint, its world and its match. */
struct Machine {
    MoTechNetApi net{};
    World world;
    MoTechSimOps sim = ops_of(world);
    std::optional<Match> match;
    uint64_t steps = 0;

    void join(MoTechNetLoopback *network, uint32_t index, uint32_t tier,
              const char *rules = "test") {
        CHECK(motech_net_loopback_api(network, index, &net) == MOTECH_OK);
        MoTechNetConfig config{};
        config.table = MOTECH_TABLE_HEADER(MoTechNetConfig);
        config.role = index == 0 ? MOTECH_NET_HOST : MOTECH_NET_CLIENT;
        config.options = MOTECH_NET_OPTION_IPV4 | MOTECH_NET_OPTION_OPEN_MATCH;
        config.max_peers = 1;
        config.port = index == 0 ? kPort : uint16_t{0};
        CHECK(net.open(net.self, &config) == MOTECH_OK);
        dfs::match::Setup setup;
        setup.host = index == 0;
        setup.tier = tier;
        setup.seed = kSeed + index; // a machine that joins has a seed of its own and drops it
        setup.rate = kRate;
        setup.rules = rules;
        dfs::match::Link link;
        link.net = &net;
        link.host.family = MOTECH_NET_FAMILY_LOOPBACK;
        link.host.port = kPort;
        link.clock = clock_seconds;
        link.clock_user = &net;
        match.emplace(setup, sim, link);
    }
};

/** What a whole match ended on. */
struct Ended {
    Digest digest[2];
    uint64_t equal[2], corrected[2], steps[2], seed[2];
};

using Network = std::unique_ptr<MoTechNetLoopback, void (*)(MoTechNetLoopback *)>;

/** A link of two endpoints with a delay and lost datagrams. */
Network link_of(uint32_t latency_us) {
    MoTechNetLoopbackConfig config{};
    config.table = MOTECH_TABLE_HEADER(MoTechNetLoopbackConfig);
    config.seed = 5;
    config.latency_us = latency_us;
    config.jitter_us = latency_us / 4;
    config.loss_per_10000 = 200;
    config.endpoint_count = 2;
    MoTechNetLoopback *made = nullptr;
    CHECK(motech_net_loopback_create(&config, &made) == MOTECH_OK);
    return {made, motech_net_loopback_destroy};
}

/** Plays a match over the link. */
Ended play(uint32_t tier, uint32_t latency_us) {
    // The network goes after the machines, also when a match refuses to open.
    const Network network = link_of(latency_us);
    Machine machines[2];
    for (uint32_t i = 0; i < 2; ++i) {
        machines[i].join(network.get(), i, tier);
    }
    for (uint64_t frame = 0; frame < kFrames; ++frame) {
        motech_net_loopback_advance(network.get(), kTickNs);
        for (uint32_t i = 0; i < 2; ++i) {
            Machine &m = machines[i];
            const bool ran = m.match->ready() && m.match->step([i](uint32_t, uint64_t tick) {
                return command(i, tick);
            });
            m.steps += ran ? 1 : 0;
        }
    }
    Ended ended{};
    for (uint32_t i = 0; i < 2; ++i) {
        const Match &match = *machines[i].match;
        ended.digest[i] = match.newest_digest();
        ended.equal[i] = match.digests_equal();
        ended.corrected[i] = match.corrected();
        ended.steps[i] = machines[i].steps;
        ended.seed[i] = match.seed();
    }
    return ended;
}

/** What ends a match before it starts, when the second machine asks with a tier and settings of its
 *  own. Empty when nothing does. */
std::string refusal(uint32_t tier, const char *rules) {
    const Network network = link_of(20000);
    Machine machines[2];
    machines[0].join(network.get(), 0, MOTECH_SIM_TIER_LOCKSTEP);
    machines[1].join(network.get(), 1, tier, rules);
    for (uint64_t frame = 0; frame < kFrames; ++frame) {
        motech_net_loopback_advance(network.get(), kTickNs);
        for (Machine &machine : machines) {
            try {
                (void)machine.match->ready();
            } catch (const std::runtime_error &error) {
                return error.what();
            }
        }
    }
    return {};
}

/** Both machines end every digest where a run without a network does. */
void check_worlds(const Ended &ended) {
    for (unsigned i = 0; i < 2; ++i) {
        CHECK(ended.digest[i].held && ended.digest[i].tick >= 89);
        CHECK(ended.digest[i].value == straight(ended.digest[i].tick));
        CHECK(ended.equal[i] >= 2);
        CHECK(ended.seed[i] == kSeed);
    }
}

/** What a host says to a machine whose match differs from its own. */
constexpr const char *kDiffers = "The match ended: the edition or the settings of the match differ";

void the_same_tier_and_settings_are_not_refused() {
    CHECK(refusal(MOTECH_SIM_TIER_LOCKSTEP, "test").empty());
}

void other_settings_never_meet() {
    CHECK(refusal(MOTECH_SIM_TIER_LOCKSTEP, "other") == kDiffers);
}

void another_tier_never_meets() {
    CHECK(refusal(MOTECH_SIM_TIER_ROLLBACK, "test") == kDiffers);
}

void lockstep_never_runs_a_tick_again() {
    const Ended ended = play(MOTECH_SIM_TIER_LOCKSTEP, 20000);
    check_worlds(ended);
    CHECK(ended.corrected[0] == 0 && ended.corrected[1] == 0);
}

/** The commands arrive after their tick ran, so the guesses fail and the ticks run again. */
void rollback_corrects_every_guess() {
    const Ended ended = play(MOTECH_SIM_TIER_ROLLBACK, 50000);
    check_worlds(ended);
    CHECK(ended.corrected[0] > 0 && ended.corrected[1] > 0);
    const Ended again = play(MOTECH_SIM_TIER_ROLLBACK, 50000);
    for (unsigned i = 0; i < 2; ++i) {
        CHECK(again.digest[i].tick == ended.digest[i].tick);
        CHECK(again.digest[i].value == ended.digest[i].value);
        CHECK(again.corrected[i] == ended.corrected[i] && again.steps[i] == ended.steps[i]);
    }
    std::printf("rollback: %llu and %llu ticks, %llu and %llu run again\n",
                static_cast<unsigned long long>(ended.steps[0]),
                static_cast<unsigned long long>(ended.steps[1]),
                static_cast<unsigned long long>(ended.corrected[0]),
                static_cast<unsigned long long>(ended.corrected[1]));
}

/** Over a slow link lockstep waits for every command, and rollback plays on. */
void rollback_waits_less() {
    const Ended waits = play(MOTECH_SIM_TIER_LOCKSTEP, 50000);
    const Ended plays = play(MOTECH_SIM_TIER_ROLLBACK, 50000);
    CHECK(plays.steps[1] > waits.steps[1]);
}

void a_match_needs_a_tier() {
    bool refused = false;
    try {
        (void)play(0, 1000);
    } catch (const std::runtime_error &) {
        refused = true;
    }
    CHECK(refused);
}
/** The sockets of both sides prove the passphrase of the setup, so a wrong one never meets. */
void the_sockets_get_the_passphrase() {
    dfs::match::Setup setup;
    setup.passphrase = "red door";
    for (const bool host : {true, false}) {
        setup.host = host;
        const MoTechNetConfig config = dfs::match::net_config(setup);
        CHECK(config.passphrase == setup.passphrase.c_str());
        CHECK(config.passphrase_size == setup.passphrase.size());
        CHECK((config.options & MOTECH_NET_OPTION_OPEN_MATCH) == 0);
    }
}
} // namespace

int main() {
    test_begin();
    lockstep_never_runs_a_tick_again();
    rollback_corrects_every_guess();
    rollback_waits_less();
    a_match_needs_a_tier();
    the_same_tier_and_settings_are_not_refused();
    other_settings_never_meet();
    another_tier_never_meets();
    the_sockets_get_the_passphrase();
    return test_finish();
}
