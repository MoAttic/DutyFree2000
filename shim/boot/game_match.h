// SPDX-License-Identifier: GPL-3.0-or-later
// A lockstep match over the MoTech session and its UDP plugin. Every machine boots the same guest
// and runs the same commands from tick zero, since a guest is too large to send. The host plays as
// well: it hands its own commands to the session, which sends every player the full set of a tick.
#pragma once
#include "sys/sys_motech.h"
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <motech/session.h>
#include <string>

namespace dfs::match {
/** The ticks between reading a pad and the tick that uses it. The network has that long. */
inline constexpr uint64_t kLeadTicks = 4;
/** The ticks between two world digests that the machines compare. */
inline constexpr uint64_t kDigestTicks = 30;
/** How many of the own digests stay for a machine that is behind. */
inline constexpr size_t kDigestsKept = 8;

/** What a match needs to know before it opens. */
struct Setup {
    bool host = false;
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

/** Gives the command of a local seat for a tick. */
using ReadSeat = std::function<MoTechMoveCmd(uint32_t seat, uint64_t tick)>;

/** Runs a match from the first join to the last tick. Every call runs on the thread of the guest. A
 *  failure throws and names its cause. */
class Match {
  public:
    /** Opens the sockets and, on a machine that joins, asks the host in. */
    Match(const Setup &setup, const MoTechSimOps &sim);
    ~Match();
    Match(const Match &) = delete;
    Match &operator=(const Match &) = delete;

    /** Reads the network. True once every player is in and the first tick may run. */
    bool ready();
    /** Sends the local commands and runs the next tick when every command of it is here. False when
     *  the tick has to wait. */
    bool step(const ReadSeat &read);
    /** The seed every machine starts from. Known once the match is ready. */
    uint64_t seed() const {
        return info_.match_seed;
    }
    /** The digests of other machines that were equal to the own one. */
    uint64_t digests_equal() const {
        return equal_;
    }

  private:
    struct Parts;
    /** A world digest of a tick. */
    struct Digest {
        uint64_t tick = 0, value = 0;
        bool held = false;
    };

    void open_transport(const Setup &setup);
    void open_session(const Setup &setup, const MoTechSimOps &sim);
    void take(const MoTechSessionEvent &event);
    void begin();
    void send(const ReadSeat &read, uint64_t tick);
    void collect(uint64_t tick);
    void share(uint64_t tick);
    void compare(Digest &heard);

    std::unique_ptr<Parts> parts_;
    bool host_, running_ = false;
    uint32_t players_, seats_;
    MoTechMatchInfo info_{};
    uint64_t next_read_ = 0, next_flush_ = 0, equal_ = 0;
    std::array<Digest, kDigestsKept> own_{};
    std::array<Digest, MOTECH_SESSION_PEERS_MAX + 1> heard_{};
};
} // namespace dfs::match
