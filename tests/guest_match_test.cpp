// SPDX-License-Identifier: GPL-3.0-or-later
// Matches between two processes over real UDP on this machine, in lockstep and in rollback. Each
// process runs its own guest from boot with its own pad. Both have to end on the same world, and
// the tier may not change it.
#include "boot/game_bodies.h"
#include "boot/game_sim.h"
#include "client/in_public.h"
#include "dfs_check.h"
#include "ee/guest_state.h"
#include "fakes/fake_diagnostics.h"
#include "fakes/guest_program.h"
extern "C" {
#include "g_rng.h"
}
#include "gs/gs_state.h"
#include "sys/sys_public.h"
#include "sys/sys_watch.h"
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

extern "C" {
#include <motech/shared_random.h>
}

using namespace dfs::test;

namespace {
/** The tick whose settled digest ends a run, the second one the machines compare. */
constexpr uint64_t kLastTick = 59, kComparedDigests = 2;
constexpr uint64_t kPatienceNs =
    120ull * 1000 * 1000 * 1000 * (kSlowBuild ? uint64_t{kSlowBuildFactor} : 1);
struct Finished {};

/** The part a process plays, taken from its command line. */
struct Role {
    const char *mode, *port, *passphrase, *ragdoll, *seed, *script, *folder, *tier;
};

/** Plays the match and prints the digest of the last tick. Returns 3 when the match refused. */
int play(const Role &role) {
    auto &diag = dfs::sys::fake_diagnostics();
    diag.native_promote = false;
    diag.realtime = false;
    diag.headless = true;
    dfs::Engine engine{std::filesystem::path(role.folder)};
    dfs::sim::declare(engine);
    assert(engine.set(dfs::sim::kTierCvar, role.tier));
    assert(engine.set(dfs::sim::kNetModeCvar, role.mode));
    assert(engine.set(dfs::sim::kNetPortCvar, role.port));
    assert(engine.set(dfs::sim::kNetAddressCvar, "127.0.0.1"));
    assert(engine.set(dfs::sim::kNetPassphraseCvar, role.passphrase));
    assert(engine.set(dfs::sim::kRagdollCvar, role.ragdoll));
    game_rng_reseed(std::strtoull(role.seed, nullptr, 10), 0);
    const dfs::sys::WatchedMemory ram(PS2_RAM_SIZE);
    load_program(ram.data());
    k_set_core({r5900_interpret, r5900_resume});
    shim_set_limit(UINT64_MAX);
    k_init();
    gs_init();
    pad_init(role.script);
    int status = 1;
    const uint64_t start = dfs::sys::monotonic_ns();
    bool open = false;
    dfs::sim::Settled last{}; // the own digest of the last tick, once it settled
    uint32_t mixed = 0;
    try {
        auto game = GetGameAPI(shim_imports());
        (void)game->boot(ram.data(), kBase, [&] {
            if (!open) {
                open_port(0, 0, kPadBuffer);
                open_port(1, 0, kSecondPad);
                dfs::sim::start(engine);
                open = true;
            }
            dfs::sim::tick();
            if (const auto newest = dfs::sim::settled();
                !last.held && newest.held && newest.tick == kLastTick) {
                last = newest;
                mixed = get(kMixed);
            }
            // A machine leaves once it has compared both digests, which tells it that the other one
            // reached the last tick too. Until then it goes on running the match, so the other one
            // keeps hearing from it: a machine that stays silent counts as a lost connection. This
            // comes before the check, since the other one may leave in the same look at the network.
            if (last.held && dfs::sim::digests_equal() >= kComparedDigests) {
                std::printf("world %016llx mixed %08x equal %llu seed %llu again %llu\n",
                            static_cast<unsigned long long>(last.digest), mixed,
                            static_cast<unsigned long long>(dfs::sim::digests_equal()),
                            static_cast<unsigned long long>(game_rng_shared()->seed),
                            static_cast<unsigned long long>(dfs::sim::corrected()));
                assert(std::fflush(stdout) == 0);
                throw Finished{};
            }
            dfs::sim::check();
            if (dfs::sys::monotonic_ns() - start > kPatienceNs) {
                throw std::runtime_error("the match took too long");
            }
        });
    } catch (const Finished &) {
        status = 0;
    } catch (const std::exception &error) {
        std::printf("refused %s\n", error.what());
        status = 3;
    }
    dfs::sim::stop();
    k_shutdown();
    return status;
}

/** What a process printed and how it ended. */
struct Ended {
    std::string text;
    int status;
};

/** Starts this program in a role and hands out its output. */
FILE *launch(const std::string &self, const std::string &role) {
    FILE *out = ::popen(("exec '" + self + "' " + role + " 2>/dev/null").c_str(), "r");
    assert(out);
    return out;
}
Ended finish(FILE *out) {
    Ended ended{};
    char line[256];
    while (std::fgets(line, sizeof line, out)) {
        ended.text += line;
    }
    const int status = ::pclose(out);
    ended.status = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return ended;
}

/** Asks the system for a UDP port that nothing uses. */
std::string free_port() {
    const int s = ::socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t size = sizeof address;
    auto *any = reinterpret_cast<sockaddr *>(&address);
    assert(s >= 0 && ::bind(s, any, size) == 0 && ::getsockname(s, any, &size) == 0);
    ::close(s);
    return std::to_string(ntohs(address.sin_port));
}

std::string word_after(const std::string &text, const std::string &name) {
    const auto at = text.find(name + " ");
    assert(at != std::string::npos);
    const auto from = at + name.size() + 1;
    return text.substr(from, text.find_first_of(" \n", from) - from);
}
} // namespace

int main(int argc, char **argv) {
    if (argc == 9) {
        return play({argv[1], argv[2], argv[3], argv[4], argv[5], argv[6], argv[7], argv[8]});
    }
    const std::string self = std::filesystem::absolute(argv[0]).string();
    const auto folder =
        std::filesystem::temp_directory_path() / ("df-match-" + std::to_string(::getpid()));
    std::filesystem::create_directories(folder);
    const std::string host_dir = " '" + (folder / "host").string() + "'",
                      join_dir = " '" + (folder / "join").string() + "'";
    const std::string port = free_port();

    // Three matches side by side. The second differs from the first in one frame of the pad of the
    // joined side alone, and the third in the tier alone.
    const std::string next = free_port(), guessed = free_port();
    const std::string host_pad = " 'red door' 1 111 '5:20:cross+lx=30,30:9:up'";
    const std::string join_pad = " 'red door' 1 222 '9:30:start+ry=200'";
    FILE *host = launch(self, "1 " + port + host_pad + host_dir + " 1");
    FILE *join = launch(self, "2 " + port + join_pad + join_dir + " 1");
    FILE *other_host = launch(self, "1 " + next + host_pad + host_dir + "2 1");
    FILE *other_join =
        launch(self, "2 " + next + " 'red door' 1 222 '9:31:start+ry=200'" + join_dir + "2 1");
    FILE *guess_host = launch(self, "1 " + guessed + host_pad + host_dir + "3 3");
    FILE *guess_join = launch(self, "2 " + guessed + join_pad + join_dir + "3 3");
    const Ended a = finish(host), b = finish(join), c = finish(other_host), d = finish(other_join),
                e = finish(guess_host), f = finish(guess_join);
    for (const Ended *one : {&a, &b, &c, &d, &e, &f}) {
        std::printf("machine: %s", one->text.c_str());
    }
    assert(std::fflush(stdout) == 0);
    for (const Ended *one : {&a, &b, &c, &d, &e, &f}) {
        assert(one->status == 0);
        assert(word_after(one->text, "seed") ==
               "111"); // the joined side takes the seed of the host
        assert(std::stoul(word_after(one->text, "equal")) >= 1);
    }
    assert(word_after(a.text, "world") == word_after(b.text, "world"));
    assert(word_after(c.text, "world") == word_after(d.text, "world"));
    assert(word_after(c.text, "world") != word_after(a.text, "world"));
    assert(word_after(e.text, "world") == word_after(a.text, "world"));
    assert(word_after(f.text, "world") == word_after(a.text, "world"));

    // A wrong passphrase, different settings and another tier never meet. The host goes on waiting,
    // so it is ended.
    struct Stranger {
        const char *part, *tier;
    };
    const Stranger strangers[] = {{" 'blue door' 1 222 ''", " 1"},
                                  {" 'red door' 0 222 ''", " 1"},
                                  {" 'red door' 1 222 ''", " 3"}};
    for (const Stranger &one : strangers) {
        const std::string other = free_port();
        const pid_t waiting = ::fork();
        if (waiting == 0) {
            const std::string at = (folder / "alone").string();
            if (!std::freopen("/dev/null", "w", stdout) ||
                !std::freopen("/dev/null", "w", stderr)) {
                ::_exit(9);
            }
            ::execl(self.c_str(), self.c_str(), "1", other.c_str(), "red door", "1", "111", "",
                    at.c_str(), "1", nullptr);
            ::_exit(9);
        }
        const Ended stranger = finish(launch(self, "2 " + other + one.part + join_dir + one.tier));
        std::printf("stranger: %s", stranger.text.c_str());
        assert(stranger.status == 3 && stranger.text.find("refused The match ended") == 0);
        ::kill(waiting, SIGTERM);
        int ended = 0;
        assert(::waitpid(waiting, &ended, 0) == waiting);
    }
    std::filesystem::remove_all(folder);
    std::printf("match: every check passed\n");
    return 0;
}
