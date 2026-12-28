// SPDX-License-Identifier: GPL-3.0-or-later
// The order of a match: read the network, send the own commands ahead of the tick, hand every
// command to the ring, step, and compare a digest of the world now and then. The ring of MoTech
// saves, restores and digests the world through the state parts of the simulation.
#include "boot/game_match.h"
#include "sys/sys_public.h"
#include <bit>
#include <cstring>
#include <stdexcept>
#include <utility>

extern "C" {
#include <motech_netudp.h>
}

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

MoTechNetConfig net_config(const Setup &setup) {
    MoTechNetConfig config{};
    config.table = MOTECH_TABLE_HEADER(MoTechNetConfig);
    config.role = setup.host ? MOTECH_NET_HOST : MOTECH_NET_CLIENT;
    const bool six = !setup.host && setup.address.find("::") != std::string::npos;
    config.options = six ? MOTECH_NET_OPTION_IPV6 : MOTECH_NET_OPTION_IPV4;
    config.max_peers = setup.host ? setup.players : 1;
    config.port = setup.host ? setup.port : uint16_t{0};
    config.passphrase = setup.passphrase.c_str();
    config.passphrase_size = static_cast<uint16_t>(setup.passphrase.size());
    return config;
}

/** Checks who plays before anything opens. */
Match::Match(const Setup &setup)
    : parts_(std::make_unique<Parts>()), host_(setup.host), tier_(setup.tier),
      players_(setup.players), seats_(setup.seats) {
    if (seats_ < 1 || seats_ > players_ || seats_ > MOTECH_PEER_SEATS_MAX) {
        throw std::invalid_argument("The players of a match do not fit");
    }
}

Match::Match(const Setup &setup, const MoTechSimOps &sim) : Match(setup) {
    open(setup, sim, open_transport(setup));
}

Match::Match(const Setup &setup, const MoTechSimOps &sim, const Link &link) : Match(setup) {
    open(setup, sim, link);
}

Match::~Match() = default;

/** Opens the session and the ring over a transport, and joins the host from another machine. */
void Match::open(const Setup &setup, const MoTechSimOps &sim, const Link &link) {
    open_session(setup, sim, link);
    open_ring(setup, sim);
    if (!host_) {
        require(motech_session_join(parts_->session, 0, &link.host), "Cannot join the host");
    }
}

/** Creates the ring of the tier. */
void Match::open_ring(const Setup &setup, const MoTechSimOps &sim) {
    MoTechRollbackConfig ring{};
    ring.table = MOTECH_TABLE_HEADER(MoTechRollbackConfig);
    ring.tier = tier_;
    ring.authority = 1;
    ring.tick_rate = setup.rate;
    ring.sim = &sim;
    ring.history_ticks = MOTECH_ROLLBACK_HISTORY_USUAL_TICKS;
    ring.resim_ticks = guesses() ? MOTECH_ROLLBACK_RESIM_USUAL_TICKS : 0;
    require(motech_rollback_create(&ring, &parts_->ring), "Cannot create the match");
}

/** Opens the UDP sockets. A machine that joins takes any free port. */
Link Match::open_transport(const Setup &setup) {
    require(motech_netudp_create(&parts_->transport), kNoNetwork);
    require(motech_netudp_api(parts_->transport, &parts_->net), kNoNetwork);
    const MoTechNetConfig config = net_config(setup);
    require(parts_->net.open(parts_->net.self, &config), kNoNetwork);
    Link link;
    link.net = &parts_->net;
    link.clock = clock_seconds;
    if (!host_) {
        require(motech_net_address_parse(setup.address.c_str(), setup.port, &link.host),
                "Cannot read the address of the host");
    }
    return link;
}

/** Creates the session. The host seats its own players in front of everyone who joins. */
void Match::open_session(const Setup &setup, const MoTechSimOps &sim, const Link &link) {
    const MoTechNetApi *const transports[] = {link.net};
    MoTechSessionConfig config{};
    config.table = MOTECH_TABLE_HEADER(MoTechSessionConfig);
    config.role = host_ ? MOTECH_NET_HOST : MOTECH_NET_CLIENT;
    config.transport_count = 1;
    config.transports = transports;
    config.sim = &sim;
    config.clock = link.clock;
    config.clock_user = link.clock_user;
    config.name = kPlayerName;
    config.rules.tick_rate = setup.rate;
    config.rules.tier = tier_;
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
    next_take_.fill(info_.start_tick);
    next_digest_ = info_.start_tick - info_.start_tick % kDigestTicks + kDigestTicks - 1;
    running_ = true;
}

/** Hands the commands of the local seats for one tick to the session. Rollback uses them at once,
 *  and lockstep takes them back from the network with those of everyone. */
void Match::send(const ReadSeat &read, uint64_t tick) {
    for (uint32_t seat = 0; seat < seats_; ++seat) {
        MoTechMoveCmd cmd = read(seat, tick);
        cmd.tick = static_cast<uint32_t>(tick);
        cmd.seat = 0;
        if (guesses()) {
            require(motech_rollback_store(parts_->ring, info_.seat_participants[seat], tick, &cmd),
                    "Cannot store a command");
        }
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

/** Sends the ticks of the host. In lockstep a tick goes out once the commands of everyone are in,
 * so nobody steps on a guess. In rollback it goes out with the ones that are here, and the session
 *  passes the late ones on. */
void Match::relay() {
    while (host_ && next_flush_ < next_read_) {
        const int status = motech_session_flush(parts_->session, next_flush_);
        if (status == MOTECH_ERR_NOT_FOUND) {
            return;
        }
        require(status, "Cannot send a tick");
        ++next_flush_;
    }
}

/** Moves the command of a player for a tick into the ring. False while it has not arrived or the
 *  ring has no place for it yet. */
bool Match::take_command(MoTechParticipantId player, uint64_t tick) {
    MoTechMoveCmd cmd{};
    const int arrived = motech_session_command(parts_->session, player, tick, &cmd);
    if (arrived == MOTECH_ERR_NOT_FOUND) {
        return false;
    }
    require(arrived, "Cannot read a command");
    const int stored = motech_rollback_store(parts_->ring, player, tick, &cmd);
    if (stored == MOTECH_ERR_FULL) {
        return false;
    }
    require(stored, "Two commands for one tick");
    return true;
}

/** Moves every command that has arrived into the ring, in the order of the ticks. */
void Match::collect() {
    for (uint32_t id = 0; id < players_; ++id) {
        const bool own = ((info_.local_participants >> id) & 1u) != 0;
        if (own && guesses()) {
            continue; // the ring had it before the network did
        }
        while (take_command(static_cast<MoTechParticipantId>(id), next_take_[id])) {
            ++next_take_[id];
        }
    }
}

bool Match::step(const ReadSeat &read) {
    const uint64_t tick = motech_rollback_tick(parts_->ring);
    const uint64_t lead = guesses() ? kRollbackLeadTicks : kLockstepLeadTicks;
    while (next_read_ < tick + lead) {
        send(read, next_read_++);
    }
    relay();
    if (host_ && tick >= next_flush_) {
        return false;
    }
    collect();
    const int stepped = motech_rollback_advance(parts_->ring);
    require(stepped, "Cannot step the match");
    share_settled();
    return stepped == 1;
}

std::optional<unsigned> Match::seat_of(unsigned player) const {
    for (unsigned seat = 0; seat < seats_; ++seat) {
        if (info_.seat_participants[seat] == player) {
            return seat;
        }
    }
    return std::nullopt;
}

uint64_t Match::corrected() const {
    MoTechRollbackStats stats{};
    stats.table = MOTECH_TABLE_HEADER(MoTechRollbackStats);
    require(motech_rollback_stats(parts_->ring, &stats), "Cannot read the counters");
    return stats.resimulated;
}

/** Shares the digest of every due tick that no late command can change. */
void Match::share_settled() {
    uint64_t settled = 0;
    const int status = motech_rollback_confirmed_tick(parts_->ring, &settled);
    if (status == MOTECH_ERR_NOT_FOUND) {
        return;
    }
    require(status, "Cannot read the settled tick");
    for (; next_digest_ <= settled; next_digest_ += kDigestTicks) {
        share(next_digest_);
    }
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
    newest_ = own;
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
