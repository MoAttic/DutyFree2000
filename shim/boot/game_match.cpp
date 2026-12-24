// SPDX-License-Identifier: GPL-3.0-or-later
// The order of a lockstep match: read the network, send the own commands ahead of the tick, hand
// every command to the ring, step, and compare a digest of the world now and then.
#include "boot/game_match.h"
#include "sys/sys_public.h"
#include <bit>
#include <cstring>
#include <motech_netudp.h>
#include <stdexcept>
#include <utility>

namespace dfs::match {
namespace {
/** Seconds in one nanosecond. */
constexpr double kSecondsPerNs = 1e-9;
/** The name a machine shows to the others. */
constexpr const char *kPlayerName = "DutyFree2000";
/** What a failure of the sockets says. */
constexpr const char *kNoNetwork = "Cannot open the network";

/** Throws when a MoTech call did not succeed. */
void require(int status, const char *what) {
    if (status < 0) {
        throw std::runtime_error(std::string(what) + ": " + motech_status_name(status));
    }
}

/** Reads the host clock for the session. */
double clock_seconds(void *) {
    return static_cast<double>(sys::monotonic_ns()) * kSecondsPerNs;
}

/** Words why a match ended or never began. */
const char *reason_text(uint32_t reason) {
    switch (reason) {
    case MOTECH_SESSION_REASON_QUIT:
        return "the other side left";
    case MOTECH_SESSION_REASON_KICKED:
        return "the host removed this machine";
    case MOTECH_SESSION_REASON_CLOSED:
        return "the host closed the match";
    case MOTECH_SESSION_REASON_TRANSPORT:
        return "the connection failed or the passphrase is wrong";
    case MOTECH_SESSION_REASON_VERSION:
        return "the versions differ";
    case MOTECH_SESSION_REASON_PACKS:
        return "the mods differ";
    case MOTECH_SESSION_REASON_RULES:
        return "the edition or the settings of the match differ";
    case MOTECH_SESSION_REASON_FULL:
        return "the match is full";
    case MOTECH_SESSION_REASON_DESYNC:
        return "the worlds of the machines differ";
    case MOTECH_SESSION_REASON_STARTED:
        return "the match has started";
    default:
        return "a message could not be read";
    }
}

/** Ends the match with its cause. */
[[noreturn]] void end(uint32_t reason) {
    throw std::runtime_error(std::string("The match ended: ") + reason_text(reason));
}
} // namespace

/** The MoTech objects of a match, freed in the order that they lean on each other. */
struct Match::Parts {
    MoTechNetUdp *transport = nullptr;
    MoTechNetApi net{};
    MoTechSession *session = nullptr;
    MoTechRollback *ring = nullptr;

    Parts() = default;
    Parts(const Parts &) = delete;
    Parts &operator=(const Parts &) = delete;
    ~Parts() {
        motech_rollback_destroy(ring);
        motech_session_destroy(session);
        motech_netudp_destroy(transport);
    }
};

Match::Match(const Setup &setup, const MoTechSimOps &sim)
    : parts_(std::make_unique<Parts>()), host_(setup.host), players_(setup.players),
      seats_(setup.seats) {
    if (seats_ < 1 || seats_ > players_ || seats_ > MOTECH_PEER_SEATS_MAX) {
        throw std::invalid_argument("The players of a match do not fit");
    }
    open_transport(setup);
    open_session(setup, sim);
    MoTechRollbackConfig ring{};
    ring.table = MOTECH_TABLE_HEADER(MoTechRollbackConfig);
    ring.tier = MOTECH_SIM_TIER_LOCKSTEP;
    ring.authority = 1;
    ring.tick_rate = setup.rate;
    ring.sim = &sim;
    ring.history_ticks = MOTECH_ROLLBACK_HISTORY_USUAL_TICKS;
    require(motech_rollback_create(&ring, &parts_->ring), "Cannot create the match");
    if (!host_) {
        MoTechNetAddress address{};
        require(motech_net_address_parse(setup.address.c_str(), setup.port, &address),
                "Cannot read the address of the host");
        require(motech_session_join(parts_->session, 0, &address), "Cannot join the host");
    }
}

Match::~Match() = default;

/** Opens the UDP sockets. A machine that joins takes any free port. */
void Match::open_transport(const Setup &setup) {
    require(motech_netudp_create(&parts_->transport), kNoNetwork);
    require(motech_netudp_api(parts_->transport, &parts_->net), kNoNetwork);
    MoTechNetConfig config{};
    config.table = MOTECH_TABLE_HEADER(MoTechNetConfig);
    config.role = host_ ? MOTECH_NET_HOST : MOTECH_NET_CLIENT;
    const bool six = !host_ && setup.address.find("::") != std::string::npos;
    config.options = six ? MOTECH_NET_OPTION_IPV6 : MOTECH_NET_OPTION_IPV4;
    config.max_peers = host_ ? players_ : 1;
    config.port = host_ ? setup.port : uint16_t{0};
    config.passphrase = setup.passphrase.c_str();
    config.passphrase_size = static_cast<uint16_t>(setup.passphrase.size());
    require(parts_->net.open(parts_->net.self, &config), kNoNetwork);
}

/** Creates the session. The host seats its own players in front of everyone who joins. */
void Match::open_session(const Setup &setup, const MoTechSimOps &sim) {
    const MoTechNetApi *const transports[] = {&parts_->net};
    MoTechSessionConfig config{};
    config.table = MOTECH_TABLE_HEADER(MoTechSessionConfig);
    config.role = host_ ? MOTECH_NET_HOST : MOTECH_NET_CLIENT;
    config.transport_count = 1;
    config.transports = transports;
    config.sim = &sim;
    config.clock = clock_seconds;
    config.name = kPlayerName;
    config.rules.tick_rate = setup.rate;
    config.rules.tier = MOTECH_SIM_TIER_LOCKSTEP;
    const std::string rules = setup.rules + "|players " + std::to_string(players_);
    MoTechDigest digest{};
    motech_pack_sha256(rules.data(), rules.size(), &digest);
    static_assert(sizeof digest.bytes == sizeof config.rules.title_digest);
    std::memcpy(config.rules.title_digest, digest.bytes, sizeof digest.bytes);
    if (host_) {
        config.match_seed = setup.seed;
        config.max_participants = players_;
        config.max_peers = players_ - seats_ > 0 ? players_ - seats_ : 1;
        config.bytes_per_second = MOTECH_SESSION_USUAL_BYTES_PER_SECOND;
    } else {
        config.seat_mask = (1u << seats_) - 1u;
    }
    require(motech_session_create(&config, &parts_->session), "Cannot open the match");
    for (uint32_t seat = 0; host_ && seat < seats_; ++seat) {
        MoTechParticipant record{};
        record.id = static_cast<MoTechParticipantId>(seat);
        record.controller = MOTECH_CONTROLLER_LOCAL_HUMAN;
        record.seat = static_cast<uint8_t>(seat);
        require(motech_session_assign(parts_->session, &record, 0), "Cannot seat a player");
    }
}

/** Takes one event of the session. Anyone who leaves a running match ends it for all. */
void Match::take(const MoTechSessionEvent &event) {
    switch (event.kind) {
    case MOTECH_SESSION_EVENT_REFUSED:
        end(event.reason);
    case MOTECH_SESSION_EVENT_PEER_LEFT:
        if (running_ || !host_) {
            end(event.reason);
        }
        break;
    case MOTECH_SESSION_EVENT_HASH:
        if (event.peer < heard_.size()) {
            heard_[event.peer] = {event.tick, event.hash, true};
            compare(heard_[event.peer]);
        }
        break;
    default:
        break;
    }
}

bool Match::ready() {
    require(motech_session_pump(parts_->session), "The network failed");
    MoTechSessionEvent event{};
    while (motech_session_poll(parts_->session, &event) == 1) {
        take(event);
    }
    if (!running_) {
        begin();
    }
    return running_;
}

/** Starts the ring once every player is in. */
void Match::begin() {
    info_.table = MOTECH_TABLE_HEADER(MoTechMatchInfo);
    const int status = motech_session_match(parts_->session, &info_);
    if (status == MOTECH_ERR_NOT_FOUND) {
        return;
    }
    require(status, "Cannot read the match");
    if (static_cast<uint32_t>(std::popcount(info_.participants)) != players_) {
        return;
    }
    require(motech_rollback_reset(parts_->ring, info_.start_tick), "Cannot start the match");
    require(motech_rollback_set_participants(parts_->ring, info_.participants,
                                             info_.local_participants),
            "Cannot set the players");
    next_read_ = next_flush_ = info_.start_tick;
    running_ = true;
}

/** Hands the commands of the local seats for one tick to the session. */
void Match::send(const ReadSeat &read, uint64_t tick) {
    for (uint32_t seat = 0; seat < seats_; ++seat) {
        MoTechMoveCmd cmd = read(seat, tick);
        cmd.tick = static_cast<uint32_t>(tick);
        cmd.seat = 0;
        if (host_) {
            require(motech_session_provide(parts_->session, static_cast<MoTechParticipantId>(seat),
                                           tick, &cmd),
                    "Cannot give a command");
        } else {
            const MoTechTickTime no_view{};
            require(motech_session_submit(parts_->session, seat, tick, &cmd, &no_view),
                    "Cannot send a command");
        }
    }
    if (!host_) {
        require(motech_session_flush(parts_->session, tick), "Cannot send a command");
    }
}

/** Moves every command of a tick that has arrived into the ring. */
void Match::collect(uint64_t tick) {
    for (uint32_t id = 0; id < players_; ++id) {
        const auto player = static_cast<MoTechParticipantId>(id);
        MoTechMoveCmd cmd{};
        if (motech_session_command(parts_->session, player, tick, &cmd) == MOTECH_OK) {
            require(motech_rollback_store(parts_->ring, player, tick, &cmd),
                    "Two commands for one tick");
        }
    }
}

bool Match::step(const ReadSeat &read) {
    const uint64_t tick = motech_rollback_tick(parts_->ring);
    while (next_read_ < tick + kLeadTicks) {
        send(read, next_read_++);
    }
    while (host_ && next_flush_ < next_read_) {
        // A tick goes out once the commands of everyone are in, so nobody steps on a guess.
        const int status = motech_session_flush(parts_->session, next_flush_);
        if (status == MOTECH_ERR_NOT_FOUND) {
            break;
        }
        require(status, "Cannot send a tick");
        ++next_flush_;
    }
    if (host_ && tick >= next_flush_) {
        return false;
    }
    collect(tick);
    const int stepped = motech_rollback_advance(parts_->ring);
    require(stepped, "Cannot step the match");
    if (stepped == 1 && (tick + 1) % kDigestTicks == 0) {
        share(tick);
    }
    return stepped == 1;
}

/** The place of the digest of a tick among those that are kept. */
static size_t digest_slot(uint64_t tick) {
    return size_t(tick / kDigestTicks % kDigestsKept);
}

/** Sends the digest of a tick and compares it with those that came first. */
void Match::share(uint64_t tick) {
    Digest &own = own_[digest_slot(tick)];
    own = {tick, 0, true};
    require(motech_rollback_hash(parts_->ring, tick, &own.value), "Cannot digest the world");
    require(motech_session_send_hash(parts_->session, tick, own.value), "Cannot send a digest");
    for (Digest &heard : heard_) {
        compare(heard);
    }
}

/** Compares the digest of another machine once the own one of that tick exists. */
void Match::compare(Digest &heard) {
    const Digest &own = own_[digest_slot(heard.tick)];
    if (!heard.held || !own.held || own.tick != heard.tick) {
        return;
    }
    heard.held = false;
    if (own.value != heard.value) {
        end(MOTECH_SESSION_REASON_DESYNC);
    }
    ++equal_;
}
} // namespace dfs::match
