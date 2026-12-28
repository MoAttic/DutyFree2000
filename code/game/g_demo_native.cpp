// SPDX-License-Identifier: GPL-3.0-or-later
// The guest hooks of host demos. Loading takes a host file in place of the disc file, the title
// screen timer cycles through the host list, and the recorder reads the inputs where playback
// writes them. The layouts and addresses follow the Decomp demo.c, joy.c and front_mpg.c.
#include "g_demo.h"
#include "g_native.h"
#include "g_public.h"
extern "C" {
#include "g_session.h"
}
#include "sys/sys_report.h"
#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

namespace {
namespace demo = dfs::demo;

/** The guest functions and data of one edition, from the Decomp symbol maps. */
struct DemoSymbols {
    const char *version;
    uint32_t demo_load, demo_file_name, demo_start, playback_tick, replay_reset, replay_tick,
        joy_tick, joy_mtap_tick, controller_tick, cheat_tick, joy_but, mem_alloc, file_load;
    uint32_t controllers, playercontrollers, curgameparms, justdisconnected, replaybuf,
        replaybuflen, replaymode, replaynumplayers, replayend, replayptr, gameframe, demoheader,
        lvnumplayers, curdemo, tickframesi, updateframesi, seed, count, mpg, signonarray,
        playersignon;
};
constexpr DemoSymbols kEditions[] = {
    {"us-2.0",   0x00225740, 0x00225718, 0x00225790, 0x00240EA0, 0x00202D58, 0x00202D90,
     0x002037F8, 0x002035A8, 0x002031A8, 0x002036B0, 0x00203860, 0x00201D38, 0x0021A3F8,
     0x0031C740, 0x0031DF68, 0x0032C4A8, 0x003AE2C8, 0x003AE2CC, 0x003AE2D0, 0x003AE2D4,
     0x003AE2D8, 0x003AE2DC, 0x003AFE1C, 0x003AE598, 0x003AE748, 0x003AE764, 0x003AE896,
     0x003AFC48, 0x003AFC50, 0x003AFC70, 0x003AFC78, 0x01FC11F8, 0x003AE5C8, 0x01FBC158},
    {"us-1.1",   0x00224970, 0x00224948, 0x002249C0, 0x0023EF90, 0x00202AF0, 0x00202B28,
     0x002035A0, 0x00203350, 0x00202F50, 0x00203458, 0x00203600, 0x00201D88, 0x002198E8,
     0x00311480, 0x00312CA8, 0x00321220, 0x003A2328, 0x003A232C, 0x003A2330, 0x003A2334,
     0x003A2338, 0x003A233C, 0x003A4518, 0x003A2768, 0x003A2958, 0x003A2A34, 0x003A2CFC,
     0x003A4350, 0x003A4358, 0x003A4378, 0x003A4380, 0x01FB98C8, 0x003A2790, 0x01FB4858},
    {"eu",       0x00225730, 0x00225708, 0x00225780, 0x002411E0, 0x00202D58, 0x00202D90,
     0x002037F8, 0x002035A8, 0x002031A8, 0x002036B0, 0x00203860, 0x00201D38, 0x0021A3F0,
     0x0031CAC0, 0x0031E2E8, 0x0032C828, 0x003C8518, 0x003C851C, 0x003C8520, 0x003C8524,
     0x003C8528, 0x003C852C, 0x003CA01C, 0x003C87E8, 0x003C8998, 0x003C89B4, 0x003C8AFE,
     0x003C9EB0, 0x003C9EB8, 0x003C9ED8, 0x003C9EE0, 0x01FBDC78, 0x003C8818, 0x01FB8BD8},
};

/** Fields of the guest controller record that the query struct names differently. */
constexpr uint32_t kControllerBytes = sizeof(JoyController);
constexpr uint32_t kOldButtonsOffset = offsetof(JoyController, reserved) + 8;
constexpr uint32_t kButtonsOffset = offsetof(JoyController, buttons);
constexpr uint32_t kPressedOffset = offsetof(JoyController, pressed);
constexpr uint32_t kReleasedOffset = offsetof(JoyController, released);
constexpr uint32_t kAxesOffset = offsetof(JoyController, axes);
constexpr uint32_t kClearedOffset = offsetof(JoyController, cleared);
/** The record stride and the two offsets as the Decomp layout states them. */
constexpr uint32_t kLayoutStrideBytes = 0x180, kLayoutOldButtonsBytes = 0x11C,
                   kLayoutClearedBytes = 0x154;
static_assert(kControllerBytes == kLayoutStrideBytes &&
              kOldButtonsOffset == kLayoutOldButtonsBytes && kClearedOffset == kLayoutClearedBytes);
constexpr uint32_t kControllers = 8;

/** Offsets in the match parameters and in the front end state. */
constexpr uint32_t kLevelOffset = 64;
/** The match flag of a demo level and the flag playback clears with it. A demo level gives every
 *  player the same fixed control settings and reads the character from the header. */
constexpr uint32_t kDemoFlag = 0x2000, kFlagDroppedByDemo = 0x2;
/** The word of the header with the character of the player, and the same word of a profile. */
constexpr uint32_t kCharacterOffset = 84;
constexpr uint32_t kProfileCharacterOffset = offsetof(Signon, preferences) + kCharacterOffset;
constexpr uint32_t kLastModeOffset = 0;
constexpr uint32_t kDemoTimerOffset = 52;
/** The level numbers of the credits and of the first menu. */
constexpr uint32_t kCreditsLevel = 6, kFirstMenuLevel = 100;
/** Front end modes: nothing chosen since the start, and a demo. */
constexpr uint32_t kModeBoot = 0, kModeDemo = 1;
/** Fields the title screen stays idle before a demo, 90 seconds on each video standard. */
constexpr int32_t kNtscIdleFields = 5400, kPalIdleFields = 4500;
/** Bytes playback skips before the first record, and the mode that plays. */
constexpr uint32_t kReplayPlay = 1, kReplayOff = 0;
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
    const DemoSymbols *at = nullptr;
    demo::Demo recording;
    uint32_t character = 0;
    bool armed = false, active = false;
    bool host_file = false; // the demo that plays came from the host, so its look words are ours
};
State g_demo;
/** The handlers use the guest helpers of Call, which reads no global of this table. */
constexpr UtilGlobals kNoGlobals{};

/** Returns to the caller of the hooked guest function. */
void finish_call(Call &c) {
    c.ctx->pc = getRegU32(c.ctx, kReturnAddressRegister);
}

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
void start_recording(Call &c, const DemoSymbols &at) {
    if (c.word(at.curgameparms) != 1) {
        dfs_write_text(stderr, "demo: only a level of one player is recorded\n");
        return;
    }
    const uint32_t profile =
        c.word(at.signonarray) + c.word(at.playersignon) * uint32_t(sizeof(Signon));
    g_demo.character = c.word(profile + kProfileCharacterOffset);
    uint32_t &flags = c.slot(at.curgameparms + kGameParamsFlagsOffset);
    flags = (flags & ~kFlagDroppedByDemo) | kDemoFlag;
    c.slot(at.curgameparms + kCharacterOffset) = g_demo.character;
    const uint32_t header =
        c.nestedCall(at.mem_alloc, 0, {uint32_t(demo::kHeaderBytes), kLevelPool});
    if (!header) {
        throw std::runtime_error("No level memory for the demo header");
    }
    std::copy_n(c.memory<uint8_t>(at.curgameparms, demo::kHeaderBytes), demo::kHeaderBytes,
                c.memory<uint8_t>(header, demo::kHeaderBytes));
    c.slot(at.demoheader) = header;
    util_newrndseed(c.memory<uint64_t>(at.seed), c.memory<uint32_t>(at.count), demo::kSeed);
    g_demo.active = true;
}

/** replayReset: ends a recording when a new level starts, and starts one for a played level with
 *  the seed that playback uses. */
void hook_replay_reset(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime) {
    Call c{ram, ctx, runtime, kNoGlobals};
    const DemoSymbols &at = *g_demo.at;
    const uint32_t mode = c.arg(0);
    c.slot(at.replaymode) = mode;
    if (mode == kReplayPlay) {
        c.slot(at.replaybuflen) = c.arg(kArg3);
        c.slot(at.replayptr) = c.arg(2) + uint32_t(demo::kHeaderBytes);
        c.slot(at.replaynumplayers) = c.arg(1);
        c.slot(at.replaybuf) = c.arg(2);
        c.slot(at.replayend) = 0;
        util_newrndseed(c.memory<uint64_t>(at.seed), c.memory<uint32_t>(at.count), demo::kSeed);
    }
    if (mode == kReplayOff) {
        flush_recording();
        const uint32_t level = c.word(at.curgameparms + kLevelOffset);
        if (g_demo.armed && level < kFirstMenuLevel && level != kCreditsLevel) {
            start_recording(c, at);
        }
    }
    finish_call(c);
}

/** Reads the record of one player as playback writes it. */
demo::Record read_record(Call &c, const DemoSymbols &at, uint32_t player) {
    const uint32_t pad = c.word(at.playercontrollers + player * uint32_t(sizeof(uint32_t)));
    if (pad >= kControllers) {
        throw std::runtime_error("Demo recording found no controller for a player");
    }
    const uint32_t base = at.controllers + pad * kControllerBytes;
    demo::Record r;
    r.tickframes = static_cast<uint8_t>(c.word(at.tickframesi));
    r.updateframes = static_cast<uint8_t>(c.word(at.updateframesi));
    r.gameframe = c.word(at.gameframe);
    r.oldbuts = static_cast<uint16_t>(c.word(base + kOldButtonsOffset));
    r.buts = static_cast<uint16_t>(c.word(base + kButtonsOffset));
    r.newbuts = static_cast<uint16_t>(c.word(base + kPressedOffset));
    r.relbuts = static_cast<uint16_t>(c.word(base + kReleasedOffset));
    for (uint32_t i = 0; i < demo::kAxes; ++i) {
        r.axes[i] =
            static_cast<uint8_t>(c.word(base + kAxesOffset + i * uint32_t(sizeof(int32_t))));
    }
    r.seed = static_cast<uint32_t>(*c.memory<uint64_t>(at.seed));
    r.look = game_look_record(pad);
    return r;
}

/** Adds the record of one tick to the recording, with the header before the first. */
void record_tick(Call &c, const DemoSymbols &at) {
    if (!g_demo.active || c.word(at.replaymode) != kReplayOff) {
        return;
    }
    if (c.word(at.lvnumplayers) != 1) {
        throw std::runtime_error("Demo recording lost its single player");
    }
    auto &recording = g_demo.recording;
    if (recording.records.empty()) {
        std::copy_n(c.memory<uint8_t>(at.curgameparms, demo::kHeaderBytes), demo::kHeaderBytes,
                    recording.header.begin());
        // The level may have reused this word since it read the character.
        std::memcpy(recording.header.data() + kCharacterOffset, &g_demo.character,
                    sizeof g_demo.character);
        if (recording.players() != 1) {
            throw std::runtime_error("Demo header and match disagree on the players");
        }
    }
    recording.records.push_back(read_record(c, at, 0));
    if (recording.records.size() >= kMaxRecords) {
        flush_recording();
    }
}

/** The look word of the record that playback reads next. Zero past the end, for a demo of the disc
 *  and for one of more players, which no recorder of the host writes. */
uint32_t next_look(const Call &c, const DemoSymbols &at) {
    const uint32_t next = c.word(at.replayptr);
    const bool plays = g_demo.host_file && c.word(at.replayend) == 0;
    const bool held = next + demo::kRecordBytes <= c.word(at.replaybuf) + c.word(at.replaybuflen);
    if (!plays || !held || c.word(at.replaynumplayers) != 1) {
        return 0;
    }
    uint32_t look = 0;
    std::memcpy(&look, c.memory<uint8_t>(next + uint32_t(demo::kLookOffset), sizeof look),
                sizeof look);
    return look;
}

/** replayTick: the guest plays the record of a tick, and the view turns by its look word. */
void hook_replay_tick(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime) {
    Call c{ram, ctx, runtime, kNoGlobals};
    const DemoSymbols &at = *g_demo.at;
    if (c.word(at.replaymode) == kReplayPlay) {
        game_look_replay(next_look(c, at));
    }
    c.runBody();
    finish_call(c);
}

/** joyTick: polls the controllers as the game does, then records what the tick read. */
void hook_joy_tick(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime) {
    Call c{ram, ctx, runtime, kNoGlobals};
    const DemoSymbols &at = *g_demo.at;
    c.nestedCall(at.joy_mtap_tick, 0, {});
    c.slot(at.justdisconnected) = 0;
    for (uint32_t i = 0; i < kControllers; ++i) {
        const uint32_t controller = at.controllers + i * kControllerBytes;
        c.slot(controller + kClearedOffset) = 0;
        c.nestedCall(at.controller_tick, 0, {controller});
    }
    // The first American release scans for no cheats.
    if (std::string_view(at.version) != "us-1.1") {
        c.nestedCall(at.cheat_tick, 0, {});
    }
    c.nestedCall(at.replay_tick, 0, {});
    record_tick(c, at);
    finish_call(c);
}

/** Copies a host demo file into guest memory and arms playback of it. */
void play_host_file(Call &c, const DemoSymbols &at, const std::string &bytes) {
    const uint32_t players = demo::parse(bytes).players();
    const auto size = static_cast<uint32_t>(bytes.size());
    const uint32_t room = (size + kLoadAlign - 1) & ~(kLoadAlign - 1);
    const uint32_t buf = c.nestedCall(at.mem_alloc, 0, {room, kLevelPool});
    if (!buf) {
        throw std::runtime_error("No level memory for the demo");
    }
    std::copy(bytes.begin(), bytes.end(), c.memory<uint8_t>(buf, size));
    c.slot(at.demoheader) = buf;
    g_demo.host_file = true;
    c.nestedCall(at.replay_reset, 0, {kReplayPlay, players, buf, size});
}

/** Loads the demo file of the disc packs and arms playback of it. */
void play_disc_file(Call &c, const DemoSymbols &at, uint32_t number) {
    const uint32_t name = c.nestedCall(at.demo_file_name, 0, {number});
    const uint32_t size_word = getRegU32(c.ctx, kStackPointerRegister) - kSizeWordBelow;
    const uint32_t buf = c.nestedCall(at.file_load, kLoadFrameBytes, {name, kLevelPool, size_word});
    if (!buf) {
        throw std::runtime_error("Demo " + std::to_string(number) +
                                 " is on neither the disc nor a demos folder");
    }
    c.slot(at.demoheader) = buf;
    g_demo.host_file = false;
    c.nestedCall(at.replay_reset, 0, {kReplayPlay, c.word(buf), buf, c.word(size_word)});
}

/** demoLoad: a mod or user file of the number wins over the disc file. */
void hook_demo_load(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime) {
    Call c{ram, ctx, runtime, kNoGlobals};
    const DemoSymbols &at = *g_demo.at;
    const uint32_t number = c.arg(0);
    if (const auto bytes = g_demo.hooks.load(number)) {
        play_host_file(c, at, *bytes);
    } else {
        play_disc_file(c, at, number);
    }
    finish_call(c);
}

/** demoplaybackTick: the idle timer of the title screen over the host list. The position in the
 *  list is the guest's own demo counter, so a saved state holds it. */
void hook_playback_tick(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime) {
    Call c{ram, ctx, runtime, kNoGlobals};
    const DemoSymbols &at = *g_demo.at;
    const int32_t idle = std::string_view(at.version) == "eu" ? kPalIdleFields : kNtscIdleFields;
    int32_t &timer = *c.memory<int32_t>(at.mpg + kDemoTimerOffset);
    uint32_t &mode = c.slot(at.mpg + kLastModeOffset);
    if (c.nestedCall(at.joy_but, 0, {0})) {
        timer = idle;
    }
    auto start = [&](uint32_t number) {
        c.nestedCall(at.demo_start, 0, {number});
        mode = kModeDemo;
        timer = idle;
    };
    if (g_demo.hooks.play_first && mode == kModeBoot) {
        start(g_demo.hooks.play_first);
    } else if (--timer == -1) {
        const auto &cycle = g_demo.hooks.cycle;
        uint8_t &counter = *c.memory<uint8_t>(at.curdemo);
        const size_t position = counter >= 1 && counter <= cycle.size() ? counter - 1 : 0;
        start(cycle.at(position));
        counter = static_cast<uint8_t>((position + 1) % cycle.size() + 1);
    }
    finish_call(c);
}

/** Puts a handler on a guest function, which may already hold it. */
bool hook(uint32_t address, game_native_fn handler) {
    return game_promote_lookup(address) == handler || game_promote_address(address, handler);
}
} // namespace

bool game_demo_replaying(const uint8_t *ram) {
    const std::string_view version = game_version();
    for (const auto &edition : kEditions) {
        if (version == edition.version) {
            uint32_t mode = 0;
            std::memcpy(&mode, ram + edition.replaymode, sizeof mode);
            return mode == kReplayPlay;
        }
    }
    return false;
}

bool game_set_demo_hooks(const GameDemoHooks &hooks) {
    g_demo = State{};
    g_demo.hooks = hooks;
    for (const auto &edition : kEditions) {
        if (std::string_view(edition.version) == game_version()) {
            g_demo.at = &edition;
        }
    }
    if (!g_demo.at) {
        return false;
    }
    g_demo.armed = bool(g_demo.hooks.recorded);
    bool ok = true;
    if (g_demo.hooks.load) {
        const bool loads =
            !g_demo.hooks.cycle.empty() && hook(g_demo.at->demo_load, hook_demo_load);
        const bool cycles = loads && hook(g_demo.at->playback_tick, hook_playback_tick);
        ok = cycles && hook(g_demo.at->replay_tick, hook_replay_tick);
    }
    if (ok && g_demo.armed) {
        ok = hook(g_demo.at->replay_reset, hook_replay_reset) &&
             hook(g_demo.at->joy_tick, hook_joy_tick);
    }
    return ok;
}

void game_finish_demo_recording() {
    flush_recording();
}

void game_demo_record_tick(uint8_t *ram) {
    Call c{ram, nullptr, nullptr, kNoGlobals};
    record_tick(c, *g_demo.at);
}
