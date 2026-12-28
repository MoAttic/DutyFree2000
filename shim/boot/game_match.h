// SPDX-License-Identifier: GPL-3.0-or-later
// A match over the MoTech session and its UDP plugin, in the lockstep or the rollback tier. Every
// machine boots the same guest and runs the same commands from tick zero, since a guest is too
// large to send. The host plays as well: it hands its own commands to the session, which sends them
// to every player with those of the others. Lockstep waits for every command. Rollback guesses the
// missing ones and runs the guest again when a guess was wrong.
#pragma once
#include "sys/sys_motech.h"
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

extern "C" {
#include <motech/session.h>
}

namespace dfs::match {
/** The ticks between reading a pad and the tick that uses it. In lockstep the network has that
 *  long. Rollback hides the rest of the way behind its guesses, so a pad acts sooner. */
inline constexpr uint64_t kLockstepLeadTicks = 4, kRollbackLeadTicks = 2;
/** The ticks between two world digests that the machines compare. */
inline constexpr uint64_t kDigestTicks = 30;
/** How many of the own digests stay for a machine that is behind. */
inline constexpr size_t kDigestsKept = 8;

/** What a match needs to know before it opens. */
struct Setup {
    bool host = false;
    uint32_t tier = 0;    /**< MOTECH_SIM_TIER_LOCKSTEP or MOTECH_SIM_TIER_ROLLBACK. */
    uint32_t players = 2; /**< Everyone in the match. The first tick waits for all of them. */
    uint32_t seats = 1;   /**< The players on this machine. */
    uint16_t port = 0;
    std::string address;    /**< The numeric address of the host, for a machine that joins. */
    std::string passphrase; /**< Both sides prove it, and it is never sent. */
    uint64_t seed = 0;      /**< The seed of the host. A machine that joins learns it. */
    MoTechTickRate rate{};
    std::string
        rules; /**< What has to be equal, such as the edition. Different rules never meet. */
};

/** The settings of the sockets of a match. They point into the setup, so it has to outlive them. */
MoTechNetConfig net_config(const Setup &setup);

/** An open transport and the clock of the session. Both outlive the match. */
struct Link {
    const MoTechNetApi *net = nullptr;
    MoTechNetAddress host{}; /**< Where a machine that joins finds the host. */
    double (*clock)(void *) = nullptr;
    void *clock_user = nullptr;
};

/** A world digest of a tick. */
struct Digest {
    uint64_t tick = 0, value = 0;
    bool held = false;
};

/** Gives the command of a local seat for a tick. */
using ReadSeat = std::function<MoTechMoveCmd(uint32_t seat, uint64_t tick)>;

/** Runs a match from the first join to the last tick. Every call runs on the thread of the guest. A
 *  failure throws and names its cause. */
class Match {
  public:
    /** Opens the sockets and, on a machine that joins, asks the host in. */
    Match(const Setup &setup, const MoTechSimOps &sim);
    /** Plays over a transport that is open already. */
    Match(const Setup &setup, const MoTechSimOps &sim, const Link &link);
    ~Match();
    Match(const Match &) = delete;
    Match &operator=(const Match &) = delete;

    /** Reads the network. True once every player is in and the first tick may run. */
    bool ready();
    /** Sends the local commands and runs the next tick. False when the tick has to wait: in
     *  lockstep for a command, in rollback because too many ticks stand on guesses. */
    bool step(const ReadSeat &read);
    /** The seed every machine starts from. Known once the match is ready. */
    uint64_t seed() const {
        return info_.match_seed;
    }
    /** The seat of this machine that plays a player, nothing for a player of another one. */
    std::optional<unsigned> seat_of(unsigned player) const;
    /** The digests of other machines that were equal to the own one. */
    uint64_t digests_equal() const {
        return equal_;
    }
    /** The newest own digest. Its tick can no longer change. */
    const Digest &newest_digest() const {
        return newest_;
    }
    /** The ticks that ran again because a guess was wrong. */
    uint64_t corrected() const;

  private:
    struct Parts;

    explicit Match(const Setup &setup);
    Link open_transport(const Setup &setup);
    void open(const Setup &setup, const MoTechSimOps &sim, const Link &link);
    void open_session(const Setup &setup, const MoTechSimOps &sim, const Link &link);
    void open_ring(const Setup &setup, const MoTechSimOps &sim);
    void take(const MoTechSessionEvent &event);
    void begin();
    void send(const ReadSeat &read, uint64_t tick);
    void relay();
    void collect();
    bool take_command(MoTechParticipantId player, uint64_t tick);
    void share_settled();
    void share(uint64_t tick);
    void compare(Digest &heard);
    bool guesses() const {
        return tier_ == MOTECH_SIM_TIER_ROLLBACK;
    }

    std::unique_ptr<Parts> parts_;
    bool host_, running_ = false;
    uint32_t tier_, players_, seats_;
    MoTechMatchInfo info_{};
    uint64_t next_read_ = 0, next_flush_ = 0, next_digest_ = 0, equal_ = 0;
    std::array<uint64_t, MOTECH_PARTICIPANT_MAX> next_take_{}; // the next command of each player
    Digest newest_{};
    std::array<Digest, kDigestsKept> own_{};
    std::array<Digest, MOTECH_SESSION_PEERS_MAX + 1> heard_{};
};
} // namespace dfs::match
