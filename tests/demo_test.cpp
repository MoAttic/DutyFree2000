// SPDX-License-Identifier: GPL-3.0-or-later
// Demo files, the guest hooks that record and load them against a synthetic guest, and the search
// of the mod and user folders. No game byte is used.
#include "dfs_check.h"
#include "fakes/fake_diagnostics.h"
#include "fakes/fake_disk.h"
#include "g_demo.h"
#include "g_public.h"
extern "C" {
#include "g_util.h"
}
#include "native_table.h"
#include "qcommon/com_demo.h"
#include "shim.h"
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <vector>

namespace demo = dfs::demo;
namespace fs = std::filesystem;
using dfs::test::fake_disk;

namespace {
/** Guest functions and data of the American release that the hooks use. */
constexpr uint32_t kDemoLoad = 0x00225740, kDemoStart = 0x00225790, kPlaybackTick = 0x00240EA0,
                   kReplayReset = 0x00202D58, kReplayTick = 0x00202D90, kJoyTick = 0x002037F8,
                   kJoyBut = 0x00203860, kMemAlloc = 0x00201D38;
constexpr uint32_t kControllers = 0x0031C740, kPlayerControllers = 0x0031DF68, kParms = 0x0032C4A8,
                   kReplayMode = 0x003AE2D4, kReplayPlayers = 0x003AE2D8,
                   kReplayPointer = 0x003AFE1C, kGameFrame = 0x003AE598, kDemoHeader = 0x003AE748,
                   kPlayers = 0x003AE764, kCurDemo = 0x003AE896, kTickFrames = 0x003AFC48,
                   kUpdateFrames = 0x003AFC50, kSeed = 0x003AFC70, kCount = 0x003AFC78,
                   kFrontEnd = 0x01FC11F8, kSignonArray = 0x003AE5C8, kPlayerSignon = 0x01FBC158,
                   kProfiles = 0x01100000;
/** The table of button codes, six of 48 bytes with their length at byte 40. */
constexpr uint32_t kCodes = 0x0031DF98, kCodeBytes = 48;
constexpr uint32_t kControllerBytes = 384, kHeap = 0x01000000, kStack = 0x01F00000;

std::vector<uint32_t> g_calls;
std::vector<uint32_t> g_started;
uint32_t g_buttons = 0;

/** A synthetic guest function: notes the call and returns a value. */
template <uint32_t address> void guest(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    g_calls.push_back(address);
    if (address == kDemoStart) {
        g_started.push_back(getRegU32(ctx, 4));
    }
    const uint32_t value = address == kJoyBut ? g_buttons : address == kMemAlloc ? kHeap : 0;
    ctx->r[2] = _mm_cvtsi32_si128(static_cast<int32_t>(value));
    ctx->pc = 0;
}

template <uint32_t address> void provide() {
    g_ps2RecompiledFunctionTable[(address - g_ps2RecompiledFunctionTableBase) / 4] = guest<address>;
}

/** Guest memory with the runtime that dispatches into the synthetic functions. */
struct Guest {
    std::vector<uint8_t> ram = std::vector<uint8_t>(PS2_RAM_SIZE);
    PS2Runtime runtime{shim_imports()};

    uint32_t word(uint32_t at) const {
        uint32_t value = 0;
        std::memcpy(&value, ram.data() + at, sizeof value);
        return value;
    }
    void set(uint32_t at, uint32_t value) {
        std::memcpy(ram.data() + at, &value, sizeof value);
    }
    uint64_t *seed() {
        return reinterpret_cast<uint64_t *>(ram.data() + kSeed);
    }
    uint32_t *count() {
        return reinterpret_cast<uint32_t *>(ram.data() + kCount);
    }
    void call(uint32_t target, uint32_t first = 0) {
        R5900Context ctx{};
        ctx.r[4] = _mm_cvtsi32_si128(static_cast<int32_t>(first));
        ctx.r[29] = _mm_cvtsi32_si128(static_cast<int32_t>(kStack));
        runtime.dispatchGuestBranch(
            ram.data(), &ctx, {target, 0, 0, PS2Runtime::GuestBranchKind::DirectCall, "test"});
    }
};

demo::Demo sample(uint8_t players) {
    demo::Demo out;
    out.header[0] = players;
    for (uint32_t i = 0; i < 2u * players; ++i) {
        demo::Record r;
        r.tickframes = 2;
        r.updateframes = 1;
        r.gameframe = 0x01020304;
        r.oldbuts = 0x1112;
        r.buts = 0x1314;
        r.newbuts = 0x1516;
        r.relbuts = 0x1718;
        r.axes = {1, 2, 3, 4};
        r.seed = 0xA1A2A3A4;
        r.look = 0xB1B2B3B4;
        out.records.push_back(r);
    }
    return out;
}

bool refused(std::string_view bytes) {
    try {
        demo::parse(bytes);
    } catch (const std::invalid_argument &) {
        return true;
    }
    return false;
}

void format() {
    const auto made = sample(2);
    const auto bytes = demo::serialize(made);
    CHECK(bytes.size() == 112 + 4 * 26);
    const std::string first("\x02\x01\x04\x03\x02\x01\x12\x11\x14\x13\x16\x15\x18\x17"
                            "\x01\x02\x03\x04\xA4\xA3\xA2\xA1\xB4\xB3\xB2\xB1",
                            26);
    CHECK(bytes.substr(112, 26) == first);
    CHECK(demo::parse(bytes) == made);
    CHECK(refused(bytes.substr(0, 111)));
    CHECK(refused(bytes.substr(0, bytes.size() - 26)));
    auto wrong = bytes;
    wrong[0] = 0;
    CHECK(refused(wrong));
    wrong[0] = 5;
    CHECK(refused(wrong));
}

/** Tells whether playback would accept every seed word when each tick draws this often. */
bool seeds_match(const demo::Demo &recording, unsigned draws) {
    uint64_t state = 0;
    uint32_t count = 0;
    util_newrndseed(&state, &count, demo::kSeed);
    for (size_t at = 0; at < recording.records.size(); at += recording.players()) {
        for (unsigned i = 0; i < draws; ++i) {
            util_newrnd(&state, &count);
        }
        if (recording.records[at].seed != static_cast<uint32_t>(state)) {
            return false;
        }
    }
    return true;
}

/** The character the profile of player one has. */
constexpr uint32_t kCharacter = 7;

/** Plays three ticks of one player while a recording is armed. */
void play_level(Guest &g) {
    g.set(kParms, 1);
    g.set(kParms + 64, 8);
    g.set(kParms + 80, 0x2);
    g.set(kPlayers, 1);
    g.set(kPlayerControllers, 1);
    g.set(kSignonArray, kProfiles);
    g.set(kPlayerSignon, 0);
    g.set(kProfiles + 32 + 84, kCharacter);
    g.call(kReplayReset);
    // The level runs as a demo level, so playback gives the same settings and character.
    CHECK(g.word(kParms + 80) == 0x2000 && g.word(kParms + 84) == kCharacter);
    CHECK(g.word(kDemoHeader) == kHeap && g.word(kHeap + 84) == kCharacter);
    CHECK(*g.seed() == demo::kSeed + 1);
    for (uint32_t tick = 0; tick < 3; ++tick) {
        g.set(kTickFrames, 1);
        g.set(kUpdateFrames, 1);
        g.set(kGameFrame, 100 + tick);
        const uint32_t base = kControllers + kControllerBytes;
        g.set(base + 284, 0x10 + tick);
        g.set(base + 288, 0x20 + tick);
        g.set(base + 292, 0x30);
        g.set(base + 296, 0x40);
        for (uint32_t axis = 0; axis < 4; ++axis) {
            g.set(base + 300 + 4 * axis, 129 + axis);
        }
        util_newrnd(g.seed(), g.count());
        game_demo_record_tick(g.ram.data());
    }
}

void record_and_load(Guest &g) {
    std::string written;
    GameDemoHooks hooks;
    hooks.load = [&](uint32_t n) -> std::optional<std::string> {
        return n == 8 ? std::optional(written) : std::nullopt;
    };
    hooks.cycle = {1, 8};
    hooks.recorded = [&](const std::string &bytes) { written = bytes; };
    CHECK(game_set_demo_hooks(hooks));
    play_level(g);
    CHECK(written.empty());
    g.set(kParms + 64, 102);
    g.call(kReplayReset);

    const auto recording = demo::parse(written);
    CHECK(recording.players() == 1 && recording.records.size() == 3);
    CHECK(recording.header[80 + 1] == 0x20 && recording.header[84] == kCharacter);
    const auto &last = recording.records.back();
    CHECK(last.gameframe == 102 && last.oldbuts == 0x12 && last.buts == 0x22);
    CHECK(last.newbuts == 0x30 && last.relbuts == 0x40);
    CHECK((last.axes == std::array<uint8_t, 4>{129, 130, 131, 132}));
    CHECK(seeds_match(recording, 1));
    CHECK(!seeds_match(recording, 2));

    *g.seed() = 1234;
    g.call(kDemoLoad, 8);
    CHECK(g.word(kDemoHeader) == kHeap);
    CHECK(!std::memcmp(g.ram.data() + kHeap, written.data(), written.size()));
    CHECK(g.word(kReplayMode) == 1 && g.word(kReplayPlayers) == 1);
    CHECK(g.word(kReplayPointer) == kHeap + 112);
    CHECK(*g.seed() == demo::kSeed + 1);
}

/** The turn of the mouse is in the record that playback reads next, and playback gives the
 *  controller what the record holds. */
void the_mouse_is_recorded(Guest &g) {
    std::string written;
    GameDemoHooks hooks;
    hooks.load = [&](uint32_t) { return std::optional(written); };
    hooks.cycle = {8};
    hooks.recorded = [&](const std::string &bytes) { written = bytes; };
    CHECK(game_set_demo_hooks(hooks));
    game_set_look_hooks({[](uint32_t controller) {
        return GameLookTurn{controller == 1 ? 0x00120000 : 0, -0x00030000};
    }});
    g.set(kReplayMode, 0);
    play_level(g);
    game_finish_demo_recording();
    const auto recording = demo::parse(written);
    CHECK(recording.records.size() == 3 && recording.records[0].look == 0x0012FFFD);
    g.call(kDemoLoad, 8);
    const uint32_t base = kControllers + kControllerBytes;
    g.set(base + 288, 0);
    g.set(base + 300, 0);
    *g.seed() = recording.records[0].seed;
    g_calls.clear();
    g.call(kReplayTick);
    CHECK(g_calls.empty() && g.word(kReplayMode) == 1);
    CHECK(g.word(base + 284) == 0x10 && g.word(base + 288) == 0x20 && g.word(base + 300) == 129);
    CHECK(g.word(kGameFrame) == 100 && g.word(kReplayPointer) == kHeap + 112 + 26);
    game_set_look_hooks({});
    g.set(kReplayMode, 0);
}

void two_players_are_not_recorded(Guest &g) {
    std::string written;
    GameDemoHooks hooks;
    hooks.recorded = [&](const std::string &bytes) { written = bytes; };
    CHECK(game_set_demo_hooks(hooks));
    g.set(kParms, 2);
    g.set(kParms + 64, 8);
    g.set(kParms + 80, 0);
    g.set(kReplayMode, 0);
    g.call(kReplayReset);
    game_demo_record_tick(g.ram.data());
    game_finish_demo_recording();
    CHECK(written.empty() && g.word(kParms + 80) == 0);
}

void attract_cycle(Guest &g) {
    GameDemoHooks hooks;
    hooks.load = [](uint32_t) { return std::optional<std::string>(); };
    hooks.cycle = {1, 2, 9};
    hooks.play_first = 9;
    CHECK(game_set_demo_hooks(hooks));
    g.ram[kCurDemo] = 1;
    g.call(kPlaybackTick);
    CHECK((g_started == std::vector<uint32_t>{9}) && g.word(kFrontEnd) == 1);
    CHECK(g.word(kFrontEnd + 52) == 5400);
    for (int i = 0; i < 4; ++i) {
        g.set(kFrontEnd + 52, 0);
        g.call(kPlaybackTick);
    }
    CHECK((g_started == std::vector<uint32_t>{9, 1, 2, 9, 1}));
    g_buttons = 1;
    g.set(kFrontEnd + 52, 0);
    g.call(kPlaybackTick);
    CHECK(g_started.size() == 5 && g.word(kFrontEnd + 52) == 5399);
    g_buttons = 0;
}

void joypad_tick(Guest &g) {
    std::string written;
    GameDemoHooks hooks;
    hooks.recorded = [&](const std::string &bytes) { written = bytes; };
    CHECK(game_set_demo_hooks(hooks));
    g.set(kParms, 1);
    g.set(kParms + 64, 8);
    g.set(kPlayers, 1);
    g.set(kReplayMode, 0);
    g.call(kReplayReset);
    g.set(kControllers + 340, 0xFFFF);
    for (uint32_t code = 0; code < 6; ++code) { // one press that nobody made
        g.set(kCodes + code * kCodeBytes, 1);
        g.set(kCodes + code * kCodeBytes + 40, 1);
    }
    g_calls.clear();
    g.call(kJoyTick);
    CHECK(g_calls.empty() && g.word(kControllers + 340) == 0);
    game_finish_demo_recording();
    CHECK(demo::parse(written).records.size() == 1);
}

void folders(const fs::path &dir) {
    const auto mods = dir / "mods";
    const auto user = dir / "demos";
    fake_disk().make_folders(user);
    fake_disk().put(mods / "pack/mod.json", R"({"name":"pack"})");
    fake_disk().put(mods / "pack/game/demos/demo01.raw", "mod one");
    fake_disk().put(mods / "pack/game/demos/demo12.raw", "mod twelve");
    fake_disk().put(mods / "pack/game/demos/paldemo30.raw", "other edition");
    fake_disk().put(user / "demo01.raw", "user one");
    fake_disk().put(user / "demo08.raw", "user eight");
    for (auto name : {"demo9.raw", "demo00.raw", "demo100.raw", "demo0a.raw", "demo10.bak"}) {
        fake_disk().put(user / name, "ignored");
    }
    const dfs::DemoLibrary library("demo", user, dfs::load_mods(mods, "pack"));
    CHECK((library.found() == std::vector<uint32_t>{1, 8, 12}));
    CHECK((library.cycle() == std::vector<uint32_t>{1, 2, 3, 4, 5, 6, 7, 8, 12}));
    CHECK(library.read(1) == "mod one");
    CHECK(library.read(8) == "user eight");
    CHECK(library.read(12) == "mod twelve");
    CHECK(!library.read(2));
    CHECK(library.file_name(8) == "demo08.raw");
    const dfs::DemoLibrary european("paldemo", user, dfs::load_mods(mods, "pack"));
    CHECK((european.found() == std::vector<uint32_t>{30}));
    const dfs::DemoLibrary none("demo", dir / "absent", {});
    CHECK(none.found().empty() && none.cycle().size() == 7);
}
} // namespace

int main() {
    test_begin();
    dfs::sys::fake_diagnostics().native_promote = false;
    provide<kDemoStart>();
    provide<kDemoLoad>();
    provide<kPlaybackTick>();
    provide<kReplayReset>();
    provide<kReplayTick>();
    provide<kJoyTick>();
    provide<kJoyBut>();
    provide<kMemAlloc>();
    CHECK(game_promote_select("us-2.0"));
    format();
    Guest g;
    record_and_load(g);
    the_mouse_is_recorded(g);
    two_players_are_not_recorded(g);
    attract_cycle(g);
    joypad_tick(g);
    folders("/demo");
    return test_finish();
}
