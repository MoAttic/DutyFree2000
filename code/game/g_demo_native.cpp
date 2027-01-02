// SPDX-License-Identifier: GPL-3.0-or-later
// The demos of the guest, and the host side of them: a demo of a mod or of the user wins over the
// one of the disc, and a played level can be recorded as one. The functions of joy.c that record
// and play the ticks are in g_joy_native.cpp, and the idle timer of the title screen in
// g_front_mpg_native.cpp.
#include "g_demo_native.h"
extern "C" {
#include "g_joy.h"
#include "g_session.h"
#include "g_util.h"
}
#include "g_demo.h"
#include "g_front_mpg_native.h"
#include "g_joy_native.h"
#include "sys/sys_report.h"
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <stdexcept>

namespace demo = dfs::demo;

namespace {
/** The game state that ends a demo. */
constexpr int kGameStateDemoEnd = 5;
/** Fields of the guest controller record that the query struct names differently. */
constexpr uint32_t kControllerBytes = sizeof(JoyController);
constexpr uint32_t kOldButtonsOffset = offsetof(JoyController, reserved) + 8;
/** The record stride and the offset as the Decomp layout states them. */
constexpr uint32_t kLayoutStrideBytes = 0x180, kLayoutOldButtonsBytes = 0x11C;
static_assert(kControllerBytes == kLayoutStrideBytes &&
              kOldButtonsOffset == kLayoutOldButtonsBytes);
constexpr uint32_t kControllers = 8;

/** Offsets in the match parameters. */
constexpr uint32_t kLevelOffset = 64;
/** The match flag of a demo level and the flag playback clears with it. A demo level gives every
 *  player the same fixed control settings and reads the character from the header. */
constexpr uint32_t kDemoFlag = 0x2000, kFlagDroppedByDemo = 0x2;
/** The word of the header with the character of the player, and the same word of a profile. */
constexpr uint32_t kCharacterOffset = 84;
constexpr uint32_t kProfileCharacterOffset = offsetof(Signon, preferences) + kCharacterOffset;
/** The level numbers of the credits and of the first menu. */
constexpr uint32_t kCreditsLevel = 6, kFirstMenuLevel = 100;
/** Guest stack bytes under the size word of a file load. */
constexpr uint32_t kLoadFrameBytes = 48, kSizeWordBelow = 16;
constexpr uint32_t kLoadAlign = 16;
/** The memory pool of a level. */
constexpr uint32_t kLevelPool = 1;
/** The records after which a recording is written and ends, one MiB of them. */
constexpr size_t kMaxRecords = (size_t(1) << 20) / demo::kRecordBytes;

/** The installed hooks and the recording in progress. */
struct State {
    GameDemoHooks hooks;
    demo::Demo recording;
    uint32_t character = 0;
    bool armed = false, active = false;
    bool host_file = false; // the demo that plays came from the host, so its look words are ours
};
State g_demo;

/** Hands a finished recording to the host and ends recording. */
void flush_recording() {
    if (g_demo.active && !g_demo.recording.records.empty()) {
        g_demo.hooks.recorded(demo::serialize(g_demo.recording));
    }
    if (g_demo.active) {
        g_demo.armed = false;
        g_demo.active = false;
        g_demo.recording = {};
    }
}

/** Runs a played level as a demo level with live input, so that playback gives the player the
 *  same settings and character as the recording had. The level keeps its own copy of the header,
 *  as playback keeps the file. */
void start_recording(GuestCall &call) {
    const GuestSymbols &at = call.globals;
    if (call.param(0) != 1) {
        dfs_write_text(stderr, "demo: only a level of one player is recorded\n");
        return;
    }
    const uint32_t profile =
        call.word(at.signonarray) + call.word(at.playersignon) * uint32_t(sizeof(Signon));
    g_demo.character = call.word(profile + kProfileCharacterOffset);
    uint32_t &flags = call.slot(at.game_params + kGameParamsFlagsOffset);
    flags = (flags & ~kFlagDroppedByDemo) | kDemoFlag;
    call.slot(at.game_params + kCharacterOffset) = g_demo.character;
    const uint32_t header =
        call.nestedCall(at.memAllocAlign64, 0, {uint32_t(demo::kHeaderBytes), kLevelPool});
    if (!header) {
        throw std::runtime_error("No level memory for the demo header");
    }
    std::copy_n(call.memory<uint8_t>(at.game_params, demo::kHeaderBytes), demo::kHeaderBytes,
                call.memory<uint8_t>(header, demo::kHeaderBytes));
    call.slot(at.demoheader) = header;
    util_newrndseed(call.memory<uint64_t>(at.seed), call.memory<uint32_t>(at.count), demo::kSeed);
    g_demo.active = true;
}

/** Reads the record of one player as playback writes it. */
demo::Record read_record(const GuestCall &call, uint32_t player) {
    const GuestSymbols &at = call.globals;
    const uint32_t port = call.word(at.playercontrollers + player * kWordBytes);
    if (port >= kControllers) {
        throw std::runtime_error("Demo recording found no controller for a player");
    }
    const uint32_t base = at.controllers + port * kControllerBytes;
    const auto *pad = call.memory<JoyController>(base);
    demo::Record r;
    r.tickframes = static_cast<uint8_t>(call.word(at.tickframesi));
    r.updateframes = static_cast<uint8_t>(call.word(at.updateframesi));
    r.gameframe = call.word(at.gameframe);
    r.oldbuts = static_cast<uint16_t>(call.word(base + kOldButtonsOffset));
    r.buts = static_cast<uint16_t>(pad->buttons);
    r.newbuts = static_cast<uint16_t>(pad->pressed);
    r.relbuts = static_cast<uint16_t>(pad->released);
    for (uint32_t i = 0; i < demo::kAxes; ++i) {
        r.axes[i] = static_cast<uint8_t>(pad->axes[i]);
    }
    r.seed = static_cast<uint32_t>(*call.memory<uint64_t>(at.seed));
    r.look = game_look_record(port);
    return r;
}

/** Puts a handler on a guest function, which may already hold it. */
bool hook(uint32_t address, game_native_fn handler) {
    return game_promote_lookup(address) == handler || game_promote_address(address, handler);
}
} // namespace

const GameDemoHooks &demo_hooks() {
    return g_demo.hooks;
}

void demo_begin_level(GuestCall &call) {
    flush_recording();
    const uint32_t level = call.word(call.globals.game_params + kLevelOffset);
    if (g_demo.armed && level < kFirstMenuLevel && level != kCreditsLevel) {
        start_recording(call);
    }
}

void demo_record_tick(GuestCall &call) {
    const GuestSymbols &at = call.globals;
    if (!g_demo.active || call.word(at.replaymode) != kReplayOff) {
        return;
    }
    if (call.word(at.local_count) != 1) {
        throw std::runtime_error("Demo recording lost its single player");
    }
    auto &recording = g_demo.recording;
    if (recording.records.empty()) {
        std::copy_n(call.memory<uint8_t>(at.game_params, demo::kHeaderBytes), demo::kHeaderBytes,
                    recording.header.begin());
        // The level may have reused this word since it read the character.
        std::memcpy(recording.header.data() + kCharacterOffset, &g_demo.character,
                    sizeof g_demo.character);
        if (recording.players() != 1) {
            throw std::runtime_error("Demo header and match disagree on the players");
        }
    }
    recording.records.push_back(read_record(call, 0));
    if (recording.records.size() >= kMaxRecords) {
        flush_recording();
    }
}

uint32_t demo_next_look(const GuestCall &call) {
    const GuestSymbols &at = call.globals;
    const uint32_t next = call.word(at.replayptr);
    const bool plays = g_demo.host_file && call.word(at.replayend) == 0;
    const bool held =
        next + demo::kRecordBytes <= call.word(at.replaybuf) + call.word(at.replaybuflen);
    if (!plays || !held || call.word(at.replaynumplayers) != 1) {
        return 0;
    }
    uint32_t look = 0;
    std::memcpy(&look, call.memory<uint8_t>(next + uint32_t(demo::kLookOffset), sizeof look),
                sizeof look);
    return look;
}

/** Returns the header of the demo. */
void DemoUnit::demoGetHeader() {
    result(word(globals.demoheader));
}

/** Sets the game state to the end of the demo. */
void DemoUnit::demoEnd() {
    slot(globals.gamestate) = kGameStateDemoEnd;
}

void DemoUnit::demoLoad() {
    const uint32_t number = arg(0);
    if (const auto bytes = g_demo.hooks.load(number)) {
        playHostFile(*bytes);
    } else {
        playDiscFile(number);
    }
}

void DemoUnit::playHostFile(const std::string &bytes) {
    const uint32_t players = demo::parse(bytes).players();
    const auto size = static_cast<uint32_t>(bytes.size());
    const uint32_t room = (size + kLoadAlign - 1) & ~(kLoadAlign - 1);
    const uint32_t buf = nestedCall(globals.memAllocAlign64, 0, {room, kLevelPool});
    if (!buf) {
        throw std::runtime_error("No level memory for the demo");
    }
    std::copy(bytes.begin(), bytes.end(), memory<uint8_t>(buf, size));
    slot(globals.demoheader) = buf;
    g_demo.host_file = true;
    nestedCall(globals.replayReset, 0, {kReplayPlay, players, buf, size});
}

void DemoUnit::playDiscFile(uint32_t number) {
    const uint32_t name = nestedCall(globals.demoFileName, 0, {number});
    const uint32_t size_word = getRegU32(ctx, kStackPointerRegister) - kSizeWordBelow;
    const uint32_t buf =
        nestedCall(globals.fileLoad, kLoadFrameBytes, {name, kLevelPool, size_word});
    if (!buf) {
        throw std::runtime_error("Demo " + std::to_string(number) +
                                 " is on neither the disc nor a demos folder");
    }
    slot(globals.demoheader) = buf;
    g_demo.host_file = false;
    nestedCall(globals.replayReset, 0, {kReplayPlay, word(buf), buf, word(size_word)});
}

bool game_demo_replaying(const uint8_t *ram) {
    const GuestSymbols *at = game_symbols();
    if (!at) {
        return false;
    }
    uint32_t mode = 0;
    std::memcpy(&mode, ram + at->replaymode, sizeof mode);
    return mode == kReplayPlay;
}

bool game_set_demo_hooks(const GameDemoHooks &hooks) {
    g_demo = State{};
    g_demo.hooks = hooks;
    const GuestSymbols *at = game_symbols();
    if (!at) {
        return false;
    }
    g_demo.armed = bool(g_demo.hooks.recorded);
    bool ok = true;
    if (g_demo.hooks.load) {
        const bool loads =
            !g_demo.hooks.cycle.empty() && hook(at->demoLoad, guest_function<&DemoUnit::demoLoad>);
        const bool cycles =
            loads && hook(at->demoplaybackTick, guest_function<&FrontMpgUnit::demoplaybackTick>);
        ok = cycles && hook(at->replayTick, guest_function<&JoyUnit::replayTick>);
    }
    if (ok && g_demo.armed) {
        ok = hook(at->replayReset, guest_function<&JoyUnit::replayReset>) &&
             hook(at->joyTick, guest_function<&JoyUnit::joyTick>);
    }
    return ok;
}

void game_finish_demo_recording() {
    flush_recording();
}

void game_demo_record_tick(uint8_t *ram) {
    GuestCall call{ram, nullptr, nullptr, *game_symbols()};
    demo_record_tick(call);
}
