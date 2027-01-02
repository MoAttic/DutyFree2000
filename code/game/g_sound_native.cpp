// SPDX-License-Identifier: GPL-3.0-or-later
// The sounds of the game: the sound memory and what lies in it, the voices a sound takes, the
// sounds that wait, the loops and the announcer. Its records stand at their guest addresses. The
// host voices play what the batch of a tick sends. MoTech places a sound of the world for the
// nearest player, and the game keeps its own volume range, pan law and option volume.
#include "g_sound_native.h"
extern "C" {
#include "g_environment.h"
#include "g_util.h"
}
#include "client/snd_public.h"
#include "g_cast.h"
#include "sys/sys_diagnostics.h"
#include "sys/sys_ps2_float.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <optional>
#include <span>
#include <vector>

extern "C" {
#include <motech/audio_spatial.h>
}

namespace {
/** One row of the sound table, with the place of its sample while a level plays. */
struct SoundEntry {
    uint32_t name, file;
    uint16_t attack, decay, sustain_rate, sustain_level, release, pitch, volume, flags;
    /** Where the sample lies in sound memory, zero for a sound that is not loaded. */
    uint32_t address;
    /** The sample file in main memory, zero while nobody needed it. */
    uint32_t data;
    int32_t size;
};
/** One sound that plays on and on, with the place that it follows when it has one. */
struct LoopSound {
    uint32_t entry, placed;
    MoTechVec3 place;
    float distance;
};
/** One sound that waits for its start. Its slot is free while it is idle and nobody holds it. */
struct DelaySound {
    uint32_t stage, sound;
    uint16_t placed, held;
    MoTechVec3 place;
    int32_t ticks, channel;
};
/** One file that preload.c keeps, as far as a sound reads it. */
struct PreloadedFile {
    uint32_t type, next, sector, name, data;
    int32_t size;
};
constexpr size_t kSoundEntryBytes = 36, kLoopBytes = 24, kDelayBytes = 32, kPreloadedBytes = 24;
static_assert(sizeof(SoundEntry) == kSoundEntryBytes);
static_assert(sizeof(LoopSound) == kLoopBytes);
static_assert(sizeof(DelaySound) == kDelayBytes);
static_assert(sizeof(PreloadedFile) == kPreloadedBytes);

/** The rows and slots of the tables. */
constexpr uint32_t kSounds = 1215, kDelays = 10, kLoops = 6, kPlayedLimit = 100;
constexpr int kSoundBatchLimit = 200;

/** The flags of a sound. The level of a level sound stands above them. */
constexpr uint32_t kFlagGun = 0x1, kFlagCharacter = 0x2, kFlagFront = 0x4, kFlagLevel = 0x8,
                   kFlagSpecial = 0x10, kFlagPreloaded = 0x80, kFlagLevelShift = 8;
/** The sounds that come into sound memory right before they play. */
constexpr uint32_t kFlagsStreamed = kFlagCharacter | kFlagSpecial;

/** The stages of a sound that waits. */
enum DelayStage : uint32_t { kIdle, kWaiting, kFetching, kFetched, kSending, kSent, kReady };

/** The buffers of sound memory: the sounds of the level, two that take turns for the voices of
 *  characters, and the one for a special sound. */
constexpr uint32_t kLevelBuffer = 0, kCharacterBuffer = 1, kSecondCharacterBuffer = 2,
                   kSpecialBuffer = 3;
/** The bounds of the buffers in sound memory. */
constexpr uint32_t kMemoryStart = 20496, kFrontVoices = 0x138000, kFrontSecondVoices = 0x178000,
                   kSpecialStart = 0x168000, kVoices = 0x1a8000, kSecondVoices = 0x1b0000,
                   kMemoryEnd = 0x1b8000;

/** The levels that are menus, and the loading screen, which has no sound. */
constexpr uint32_t kFirstMenuLevel = 101, kFrontLevel = 102, kLastMenuLevel = 103,
                   kLoadingLevel = 104, kExtraMenuLevel = 105;

/** A sample file starts with a header, and a sample fills whole blocks of sound memory. */
constexpr uint32_t kSampleHeaderBytes = 64, kSampleAlign = 64, kSampleTailBytes = 16;

/** The commands of the batch and the registers that they write. */
constexpr uint16_t kCommandVoice = 1, kCommandSwitch = 2, kCommandAddress = 3;
constexpr uint32_t kRegVolumeLeft = 0x000, kRegVolumeRight = 0x100, kRegPitch = 0x200,
                   kRegAttack = 0x300, kRegRelease = 0x400, kRegKeyOn = 0x1500, kRegKeyOff = 0x1600,
                   kRegSample = 0x2040;
/** The low bits of a register name the core and the voice. */
constexpr uint32_t kRegChannelMask = 0x3f, kVoiceBits = 31;

/** The envelope fields of a sound in the two envelope registers of a voice. */
constexpr uint32_t kRateMask = 0x7f, kLevelMask = 0xf, kReleaseMask = 0x1f, kAttackShift = 8,
                   kDecayShift = 4, kSustainShift = 6, kAttackBase = 0x8000, kReleaseBase = 0xc020;

/** Every voice of a core, and the level that a core plays them at. */
constexpr uint32_t kAllVoices = 0xffffff;
constexpr uint16_t kMasterLevel = 0x3fff;

/** The voices: the first ones are for special sounds, characters and loops, and the rest take
 *  turns. */
constexpr int32_t kNoChannel = -1;
constexpr uint32_t kFirstCharacterVoice = 3, kSecondCharacterVoice = 2, kSpecialVoice = 4,
                   kFirstLoopVoice = 5, kFirstTurnVoice = 11;

/** The fade distance and the least level of a sound that names none. */
constexpr float kUsualDistance = 50.0f;
constexpr int32_t kUsualFloor = 1024;

/** The place in a player record of the eye and of the view matrix. */
constexpr uint32_t kPlayerRecordBytes = 1820;
constexpr uint32_t kPlayerEyeOffset = 0x98;
constexpr uint32_t kPlayerViewOffset = 0x6e4;

/** The loudest level of a sound and the parts of the volume percentage and the option volume. */
constexpr int32_t kLoudest = 8191;
constexpr float kPercent = 100.0f;
constexpr int kVolumeShift = 4;

/** The rows of a view matrix that turn a direction, for the x, y and z of the world. */
constexpr uint32_t kTurnRows = 3;

/** The lines that the announcer of a level picks from. */
struct Announcer {
    uint32_t level, first, count;
};
constexpr std::array<Announcer, 6> kAnnouncers = {
    {{27, 302, 26}, {18, 328, 13}, {16, 341, 16}, {12, 357, 24}, {10, 381, 2}, {11, 383, 2}}};
/** The pause between two lines: one part of 2^32, half a span more, and the span in seconds. */
constexpr float kRandomUnit = 2.3283064e-10f, kHalfSpan = 0.5f, kSpanSeconds = 40.0f;
constexpr int32_t kNtscFields = 60, kPalFields = 50;

/** The levels of the two sides of a sound. */
struct Levels {
    int32_t left = 0, right = 0;
};

/** One voice of the chip, as the game names it in one number. */
struct Channel {
    uint32_t core = 0, voice = 0;
    uint32_t number() const {
        return core | (voice << 1);
    }
};

/** Ends the run on a state the game never has. */
[[noreturn]] void stop(const char *what, uint32_t value) {
    (void)std::fprintf(stderr, "sound: %s %u\n", what, value);
    std::abort();
}

/** The sound table. */
std::span<SoundEntry> sound_table(const GuestCall &c) {
    return {c.memory<SoundEntry>(c.globals.sounds, kSounds), kSounds};
}

/** One sound by its number, which the game does not check. */
SoundEntry &sound_entry(const GuestCall &c, uint32_t sound) {
    return *c.memory<SoundEntry>(c.globals.sounds + sound * uint32_t{sizeof(SoundEntry)});
}

/** The level a level sound belongs to. */
uint32_t sound_level(const SoundEntry &entry) {
    return uint32_t{entry.flags} >> kFlagLevelShift;
}

/** The guest address of a sound buffer. */
uint32_t buffer_address(const GuestCall &c, uint32_t index) {
    return c.globals.soundbuffers + index * uint32_t{sizeof(SoundBuffer)};
}

/** Sets the range of a sound buffer and empties it. */
void lay_out(const GuestCall &c, uint32_t index, uint32_t start, uint32_t end) {
    auto *const b = c.memory<SoundBuffer>(buffer_address(c, index));
    b->start = start;
    b->size = end - start;
    dfs_resetBuffer(b);
}

/** Makes every start take one voice, until the voices take turns again. */
void force_voice(GuestCall &c, Channel channel) {
    c.slot(c.globals.sound_core) = channel.core;
    c.slot(c.globals.sound_voice) = channel.voice;
}

/** Lets the voices take turns again. */
void free_voice(GuestCall &c) {
    c.slot(c.globals.sound_core) = static_cast<uint32_t>(kNoChannel);
    c.slot(c.globals.sound_voice) = static_cast<uint32_t>(kNoChannel);
}

/** Gives the next voice of those that take turns. A voice that still plays is not passed over. */
Channel take_turn(GuestCall &c) {
    uint32_t &core = c.slot(c.globals.nextcore), &voice = c.slot(c.globals.nextvoice);
    const Channel channel{core, voice};
    if (++voice >= kSoundVoices) {
        core = core + 1 < kSoundCores ? core + 1 : 0;
        voice = core != 0 ? 0 : kFirstTurnVoice;
    }
    return channel;
}

/** Adds a command to the batch of this tick while it has room. */
void queue(GuestCall &c, uint16_t command, uint32_t reg, uint32_t value) {
    uint32_t &count = c.slot(c.globals.soundbatchlen);
    if (static_cast<int32_t>(count) < kSoundBatchLimit) {
        *c.memory<SoundCommand>(c.globals.soundbatch + count * uint32_t{sizeof(SoundCommand)}) = {
            command, static_cast<uint16_t>(reg), value};
        ++count;
    }
}

/** Adds the two levels of a voice to the batch. */
void queue_levels(GuestCall &c, uint32_t channel, const Levels &levels) {
    queue(c, kCommandVoice, channel | kRegVolumeLeft, static_cast<uint32_t>(levels.left));
    queue(c, kCommandVoice, channel | kRegVolumeRight, static_cast<uint32_t>(levels.right));
}

/** Adds the release of a voice to the batch. */
void queue_release(GuestCall &c, uint32_t channel) {
    queue(c, kCommandSwitch, kRegKeyOff | (channel & 1u), 1u << ((channel >> 1) & kVoiceBits));
}

/** Starts or releases the voices of a batch command. */
void send_switch(const SoundCommand &command) {
    const unsigned core = command.reg & 1u;
    switch (command.reg & ~1u) {
    case kRegKeyOn:
        return sound_key_on(core, command.value);
    case kRegKeyOff:
        return sound_key_off(core, command.value);
    default:
        stop("no switch", command.reg);
    }
}

/** Sends one command of the batch to the voice that it names. */
void send(const SoundCommand &command) {
    if (command.command == kCommandSwitch) {
        return send_switch(command);
    }
    SoundVoiceTone &tone = sound_voice_tone(command.reg & 1u, (command.reg >> 1) & kVoiceBits);
    const auto value = static_cast<uint16_t>(command.value);
    switch (command.reg & ~kRegChannelMask) {
    case kRegVolumeLeft:
        tone.voll = value;
        break;
    case kRegVolumeRight:
        tone.volr = value;
        break;
    case kRegPitch:
        tone.pitch = value;
        break;
    case kRegAttack:
        tone.adsr1 = value;
        break;
    case kRegRelease:
        tone.adsr2 = value;
        break;
    case kRegSample:
        tone.ssa = command.value;
        break;
    default:
        stop("no voice register", command.reg);
    }
}

/** One row of a guest view matrix. */
struct ViewRow {
    MoTechVec3 to;
    float w;
};

/** A listener at a place that looks along -z with y up, so its right is +x. */
MoTechSpatialListener level_listener(MoTechVec3 at) {
    return {.position = at, .forward = {0.0f, 0.0f, -1.0f}, .up = {0.0f, 1.0f, 0.0f}};
}

/** Places a point of the world for the nearest listener. The game gave a sound that MoTech cannot
 *  place, such as one with no fade distance, so it fails fast. */
MoTechSpatialPlacement place(const MoTechSpatialListener *listeners, size_t count,
                             const MoTechSpatialEmitter &emitter) {
    const MoTechSpatialScene scene{.listeners = listeners, .count = count, .hooks = nullptr};
    MoTechSpatialPlacement placed{};
    if (const int status = motech_spatial_place(&scene, &emitter, &placed); status != MOTECH_OK) {
        (void)std::fprintf(stderr, "sound: MoTech cannot place a sound, status %d\n", status);
        std::abort();
    }
    return placed;
}

/** The share of its headroom that a sound keeps for the nearest of the players, 1 at an eye and 0
 *  from the fade distance on. */
float nearest_fade(const GuestCall &call, const MoTechVec3 &source, uint32_t players,
                   float distance) {
    std::vector<MoTechSpatialListener> ears(players);
    const uint32_t records = call.word(call.globals.players);
    for (uint32_t i = 0; i < players; ++i) {
        ears[i] = level_listener(
            *call.memory<MoTechVec3>(records + i * kPlayerRecordBytes + kPlayerEyeOffset));
    }
    return place(ears.data(), players,
                 {.position = source,
                  .radius = 0.0f,
                  .gain = 1.0f,
                  .curve = MOTECH_SPATIAL_CURVE_LINEAR,
                  .distance = distance,
                  .power = 0.0f,
                  .floor = 0.0f})
        .attenuation;
}

/** The sine of the azimuth of a sound in the view of the one player, positive to the right. */
float view_pan(const GuestCall &call, const MoTechVec3 &source, uint32_t view) {
    const ViewRow *const row = call.memory<ViewRow>(view, kTurnRows);
    const MoTechVec3 eye =
        *call.memory<MoTechVec3>(call.word(call.globals.players) + kPlayerEyeOffset);
    const float x = source.x - eye.x, y = source.y - eye.y, z = source.z - eye.z;
    const MoTechVec3 seen = {row[0].to.x * x + row[1].to.x * y + row[2].to.x * z,
                             row[0].to.y * x + row[1].to.y * y + row[2].to.y * z,
                             row[0].to.z * x + row[1].to.z * y + row[2].to.z * z};
    const MoTechSpatialListener head = level_listener({0.0f, 0.0f, 0.0f});
    return std::sin(place(&head, 1,
                          {.position = seen,
                           .radius = 0.0f,
                           .gain = 1.0f,
                           .curve = MOTECH_SPATIAL_CURVE_NONE,
                           .distance = 0.0f,
                           .power = 0.0f,
                           .floor = 0.0f})
                        .azimuth);
}

/** The levels of a sound at a place of the world, or in the middle without one. The floor is what
 *  no distance takes away. Nothing when the sound has a place and no player hears it. */
std::optional<Levels> levels_of(const GuestCall &c, const SoundEntry &entry, uint32_t pos,
                                float distance, int32_t floor) {
    const float scale = static_cast<float>(entry.volume) / kPercent;
    const float headroom = scale * static_cast<float>(kLoudest - floor);
    const uint32_t players = pos ? c.word(c.globals.local_count) : 0;
    if (pos && players == 0) {
        return std::nullopt;
    }
    const MoTechVec3 source = pos ? *c.memory<MoTechVec3>(pos) : MoTechVec3{};
    const float fade = pos ? nearest_fade(c, source, players, distance) : 1.0f;
    const int32_t range = floor + static_cast<int32_t>(headroom * fade);
    const uint32_t view =
        players == 1 ? c.word(c.word(c.globals.currentplayer) + kPlayerViewOffset) : uint32_t{0};
    const float pan = view ? view_pan(c, source, view) : 0.0f;
    // The pan takes the far side down and leaves the near one at the whole range.
    const auto whole = static_cast<float>(range);
    const int32_t left = pan > 0.0f ? static_cast<int32_t>(whole * (1.0f - pan)) : range;
    const int32_t right = pan < 0.0f ? static_cast<int32_t>(pan * whole + whole) : range;
    const int32_t volume = c.sword(c.globals.soundVolume);
    return Levels{(left * volume) >> kVolumeShift, (right * volume) >> kVolumeShift};
}

/** Notes a sound for this tick. False for one that was asked for in the same tick before. */
bool first_in_tick(GuestCall &c, uint32_t sound) {
    uint32_t &tick = c.slot(c.globals.lastsoundframenum), &count = c.slot(c.globals.numsounds);
    if (const uint32_t now = c.word(c.globals.tickframenum); tick != now) {
        tick = now;
        count = 0;
    }
    const std::span played(c.memory<uint32_t>(c.globals.soundsplayed, kPlayedLimit), kPlayedLimit);
    const auto asked = played.first(std::min(count, kPlayedLimit));
    if (std::ranges::find(asked, sound) != asked.end()) {
        return false;
    }
    if (count < kPlayedLimit) {
        played[count++] = sound;
    }
    return true;
}

/** Puts a sound on a voice through the batch. Gives its channel, or none for a sound that is off,
 *  played in this tick or not loaded. */
int32_t play_sound(GuestCall &c, uint32_t sound, uint32_t pos, int32_t floor, float distance) {
    if (!c.word(c.globals.gv_playsound) || !first_in_tick(c, sound)) {
        return kNoChannel;
    }
    const SoundEntry &entry = sound_entry(c, sound);
    if (!entry.address) {
        return kNoChannel;
    }
    const bool forced = c.sword(c.globals.sound_voice) >= 0;
    const Channel channel =
        forced ? Channel{c.word(c.globals.sound_core), c.word(c.globals.sound_voice)}
               : take_turn(c);
    const uint32_t at = channel.number();
    queue_levels(c, at, levels_of(c, entry, pos, distance, floor).value_or(Levels{}));
    queue(c, kCommandVoice, at | kRegPitch, entry.pitch);
    queue(c, kCommandVoice, at | kRegAttack,
          kAttackBase | (entry.attack & kRateMask) << kAttackShift |
              (entry.decay & kLevelMask) << kDecayShift | (entry.sustain_level & kLevelMask));
    queue(c, kCommandVoice, at | kRegRelease,
          kReleaseBase | (entry.sustain_rate & kRateMask) << kSustainShift |
              (entry.release & kReleaseMask));
    queue(c, kCommandAddress, at | kRegSample, entry.address);
    queue(c, kCommandSwitch, channel.core | kRegKeyOn, 1u << channel.voice);
    return static_cast<int32_t>(at);
}

/** The slots of the sounds that wait. */
std::span<DelaySound> delays(const GuestCall &c) {
    return {c.memory<DelaySound>(c.globals.delaysounds, kDelays), kDelays};
}

/** What a caller wants of a sound that waits. */
struct DelayOrder {
    uint32_t sound = 0, pos = 0;
    int32_t ticks = 0;
    uint16_t held = 0;
};

/** Lets a sound wait for its start. Gives its slot, or none when all are taken. */
int32_t take_slot(GuestCall &c, const DelayOrder &order) {
    const auto slots = delays(c);
    const auto free = std::ranges::find_if(
        slots, [](const DelaySound &d) { return d.stage == kIdle && d.held == 0; });
    if (free == slots.end()) {
        return kNoChannel;
    }
    free->stage = kWaiting;
    free->sound = order.sound;
    free->ticks = order.ticks;
    free->channel = kNoChannel;
    free->held = order.held;
    free->placed = order.pos ? 1 : 0;
    if (order.pos) {
        free->place = *c.memory<MoTechVec3>(order.pos);
    }
    return static_cast<int32_t>(free - slots.begin());
}

/** Finds the sample of a waiting sound in main memory. One sound at a time is on its way. */
void fetch(GuestCall &c, DelaySound &d) {
    uint32_t &busy = c.slot(c.globals.transinprogress);
    if (busy) {
        return;
    }
    busy = 1;
    SoundEntry &entry = sound_entry(c, d.sound);
    if (!entry.data) {
        if (const uint32_t data = c.nestedCall(c.globals.fileGetMem, 0, {entry.file})) {
            entry.data = data;
            entry.size = static_cast<int32_t>(c.nestedCall(c.globals.fileSize, 0, {entry.file}));
        } else {
            d.held = 0;
        }
    }
    // The table forgets a voice of the host at the next tick, so the slot of the old transfer
    // buffer keeps where the sample lies until it is sent.
    c.slot(c.globals.ioploadbuf) = entry.data;
    d.stage = kFetched;
}

/** Copies the sample of a waiting sound into the buffer of its kind. */
void send_sample(GuestCall &c, DelaySound &d) {
    SoundEntry &entry = sound_entry(c, d.sound);
    uint32_t index = kSpecialBuffer;
    if (!(entry.flags & kFlagSpecial)) {
        uint32_t &turn = c.slot(c.globals.demandbuf);
        turn = 1 - turn;
        index = turn + kCharacterBuffer;
    }
    auto *const room = c.memory<SoundBuffer>(buffer_address(c, index));
    dfs_resetBuffer(room);
    entry.address = room->current;
    c.slot(c.globals.thissoundbuf) = buffer_address(c, kLevelBuffer);
    if (entry.size <= 0) {
        d.stage = kIdle;
        return;
    }
    const auto size = static_cast<uint32_t>(entry.size);
    const uint32_t sample = c.word(c.globals.ioploadbuf) + kSampleHeaderBytes;
    sound_spu_write(entry.address, c.memory<uint8_t>(sample, size), size);
    d.stage = kSent;
}

/** Starts a sound that waited, on the voice of its kind. */
void play_waited(GuestCall &c, DelaySound &d, uint32_t pos) {
    const uint32_t flags = sound_entry(c, d.sound).flags;
    if (flags & kFlagCharacter) {
        const bool second = c.word(c.globals.demandbuf) != 0;
        force_voice(c, {0, second ? kSecondCharacterVoice : kFirstCharacterVoice});
    } else if (flags & kFlagSpecial) {
        force_voice(c, {0, kSpecialVoice});
    }
    d.channel = play_sound(c, d.sound, d.placed ? pos : 0, kUsualFloor, kUsualDistance);
    if (flags & kFlagsStreamed) {
        free_voice(c);
    }
    d.stage = kIdle;
}

/** Moves the sound of a slot one stage on. */
void advance_delay(GuestCall &c, uint32_t index) {
    const uint32_t at = c.globals.delaysounds + index * uint32_t{sizeof(DelaySound)};
    auto &d = *c.memory<DelaySound>(at);
    switch (d.stage) {
    case kWaiting:
        d.ticks -= c.sword(c.globals.tickframesi);
        if (d.ticks <= 0) {
            d.stage = sound_entry(c, d.sound).flags & kFlagsStreamed ? kFetching : kReady;
        }
        break;
    case kFetching:
        fetch(c, d);
        break;
    case kFetched:
        d.stage = kSending;
        break;
    case kSending:
        send_sample(c, d);
        break;
    case kSent:
        c.slot(c.globals.transinprogress) = 0;
        d.stage = kReady;
        break;
    case kReady:
        play_waited(c, d, at + uint32_t{offsetof(DelaySound, place)});
        break;
    default:
        break;
    }
}

/** Gives every loop with a place its levels of this tick. */
void follow_loops(GuestCall &c) {
    const uint32_t count = c.word(c.globals.numloopsounds);
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t at = c.globals.loopsounds + i * uint32_t{sizeof(LoopSound)};
        const auto &loop = *c.memory<LoopSound>(at);
        if (!loop.placed) {
            continue;
        }
        const auto levels = levels_of(c, *c.memory<SoundEntry>(loop.entry),
                                      at + uint32_t{offsetof(LoopSound, place)}, loop.distance, 0);
        if (levels) {
            queue_levels(c, Channel{0, i + kFirstLoopVoice}.number(), *levels);
        }
    }
}

/** Plays a loop on one of the six voices for them. Gives the voice, or zero when all are taken. */
uint32_t play_loop(GuestCall &c, uint32_t sound, uint32_t pos, float distance) {
    uint32_t &count = c.slot(c.globals.numloopsounds);
    if (static_cast<int32_t>(count) >= static_cast<int32_t>(kLoops)) {
        return 0;
    }
    auto &loop = *c.memory<LoopSound>(c.globals.loopsounds + count * uint32_t{sizeof(LoopSound)});
    loop.placed = pos ? 1 : 0;
    if (pos) {
        loop.place = *c.memory<MoTechVec3>(pos);
    }
    loop.distance = distance;
    loop.entry = c.globals.sounds + sound * uint32_t{sizeof(SoundEntry)};
    const uint32_t voice = count + kFirstLoopVoice;
    force_voice(c, {0, voice});
    (void)play_sound(c, sound, pos, kUsualFloor, kUsualDistance);
    free_voice(c);
    ++count;
    return voice;
}

/** A random number of the game. */
uint32_t random_number(GuestCall &c) {
    return util_newrnd(c.memory<uint64_t>(c.globals.seed), c.memory<uint32_t>(c.globals.count));
}

/** The seconds until the next line of the announcer, in the float unit of the console. */
int32_t announcer_pause(uint32_t random) {
    const auto bits = [](float value) { return std::bit_cast<uint32_t>(value); };
    // The console has no conversion of an unsigned number, so a large one is halved and doubled.
    const bool large = static_cast<int32_t>(random) < 0;
    const uint32_t half = ps2fp::itof(random >> 1 | (random & 1u), 0);
    const uint32_t number = large ? ps2fp::add(half, half) : ps2fp::itof(random, 0);
    const uint32_t share = ps2fp::add(ps2fp::mul(number, bits(kRandomUnit)), bits(kHalfSpan));
    return static_cast<int32_t>(ps2fp::ftoi(ps2fp::mul(share, bits(kSpanSeconds)), 0));
}

/** Asks for the file of a sound with the files of the level. */
void want_file(GuestCall &c, SoundEntry &entry) {
    c.nestedCall(c.globals.preloadAddFile, 0, {entry.file, 0});
    entry.flags |= kFlagPreloaded;
}

/** Brings a sound into the selected buffer of sound memory, unless it lies there. */
void bring_in(GuestCall &c, SoundEntry &entry) {
    if (entry.address) {
        return;
    }
    const uint32_t file_bytes = c.nestedCall(c.globals.fileSize, 0, {entry.file});
    if (file_bytes < kSampleHeaderBytes + kSampleTailBytes) {
        stop("no sample in a file of bytes", file_bytes);
    }
    const uint32_t scratch = c.globals.scratchbuffer;
    c.nestedCall(c.globals.fileLoadTo, 0, {entry.file, scratch, file_bytes});
    const uint32_t bytes = file_bytes - kSampleHeaderBytes;
    const uint32_t whole = (bytes + kSampleAlign - 1) & ~(kSampleAlign - 1);
    auto *const sample = c.memory<uint8_t>(scratch + kSampleHeaderBytes, whole);
    // The end of the sample repeats until the last block is full.
    for (uint32_t at = bytes; at < whole; ++at) {
        sample[at] = sample[at - kSampleTailBytes];
    }
    SoundBuffer &room = *c.memory<SoundBuffer>(c.word(c.globals.thissoundbuf));
    entry.address = room.current;
    entry.size = static_cast<int32_t>(whole);
    room.current += whole;
    room.remaining -= whole;
    sound_spu_write(entry.address, sample, whole);
}

/** Tells whether a level that is no menu needs a sound from its start. */
bool level_needs(const SoundEntry &entry, uint32_t level) {
    if (entry.flags & kFlagLevel) {
        return !(entry.flags & kFlagSpecial) && sound_level(entry) == level;
    }
    return !(entry.flags & (kFlagGun | kFlagCharacter | kFlagSpecial));
}
} // namespace

void sound_changed(const char *what) {
    if (dfs::sys::diagnostics().sound_log) {
        sound_log_state(what);
    }
}

/** Clears the sound chip at the boot. */
void SoundUnit::soundMake() {
    sound_spu_reset();
    sound_changed("boot");
}

/** soundSelectBuffer(index): makes a sound buffer the one that loads go to. */
void SoundUnit::soundSelectBuffer() {
    slot(globals.thissoundbuf) = buffer_address(*this, arg(0));
}

/** soundResetBuffer(index): empties a sound buffer. */
void SoundUnit::soundResetBuffer() {
    dfs_resetBuffer(memory<SoundBuffer>(buffer_address(*this, arg(0))));
}

/** soundCreateBuffer(index, start, end): sets the range of a sound buffer and empties it. */
void SoundUnit::soundCreateBuffer() {
    lay_out(*this, arg(0), arg(1), arg(2));
}

/** Brings the sound to the start of a level: silences the chip, forgets the waiting sounds, the
 *  loops and the announcer, and asks for the special sounds of the level. */
void SoundUnit::soundRestart() {
    for (DelaySound &d : delays(*this)) {
        d.stage = kIdle;
        d.held = 0;
    }
    slot(globals.transinprogress) = 0;
    slot(globals.numloopsounds) = 0;
    for (unsigned core = 0; core < kSoundCores; ++core) {
        sound_key_off(core, kAllVoices);
        sound_set_master(core, {kMasterLevel, kMasterLevel});
    }
    constexpr uint32_t wanted = kFlagSpecial | kFlagLevel;
    for (SoundEntry &entry : sound_table(*this)) {
        if ((entry.flags & wanted) == wanted && sound_level(entry) == word(globals.level)) {
            want_file(*this, entry);
        }
    }
    slot(globals.lastannounce) = static_cast<uint32_t>(kNoChannel);
    *memory<int32_t>(globals.announcecountdown) = -1;
    sound_changed("restart");
}

/** Lays out sound memory for a new level and forgets what lies in it. */
void SoundUnit::soundReset() {
    if (word(globals.level) == kFrontLevel) {
        lay_out(*this, kLevelBuffer, kMemoryStart, kFrontVoices);
        lay_out(*this, kCharacterBuffer, kFrontVoices, kFrontSecondVoices);
        lay_out(*this, kSecondCharacterBuffer, kFrontSecondVoices, kMemoryEnd);
    } else {
        lay_out(*this, kLevelBuffer, kMemoryStart, kVoices);
        lay_out(*this, kCharacterBuffer, kVoices, kSecondVoices);
        lay_out(*this, kSecondCharacterBuffer, kSecondVoices, kMemoryEnd);
        lay_out(*this, kSpecialBuffer, kSpecialStart, kVoices);
    }
    for (SoundEntry &entry : sound_table(*this)) {
        entry.address = 0;
        entry.flags &= static_cast<uint16_t>(~kFlagPreloaded);
    }
    soundRestart();
}

/** The game has nothing to do after a restart. */
void SoundUnit::soundRestartAfter() {}

/** Finds the files that came with the level. */
void SoundUnit::soundResetAfter() {
    for (SoundEntry &entry : sound_table(*this)) {
        entry.data = 0;
        entry.size = 0;
        if (entry.flags & kFlagPreloaded) {
            const auto *const file =
                memory<PreloadedFile>(nestedCall(globals.preloadGetFile, 0, {entry.file}));
            entry.data = file->data;
            entry.size = file->size;
        }
    }
}

/** Loads the sounds that the level needs from its start. */
void SoundUnit::soundPreload() {
    const uint32_t level = word(globals.level);
    if (level == kLoadingLevel) {
        return;
    }
    const bool usual_menu = level >= kFirstMenuLevel && level <= kLastMenuLevel;
    const bool menu = usual_menu || level == kExtraMenuLevel;
    for (SoundEntry &entry : sound_table(*this)) {
        if (menu ? (entry.flags & kFlagFront) != 0 : level_needs(entry, level)) {
            bring_in(*this, entry);
        }
    }
}

/** Releases every voice at the end of a level. */
void SoundUnit::soundEnd() {
    for (unsigned core = 0; core < kSoundCores; ++core) {
        sound_key_off(core, kAllVoices);
    }
    sound_changed("end");
}

/** soundSetChannel(core, voice): makes every start take one voice. A negative voice lets the voices
 *  take turns again. */
void SoundUnit::soundSetChannel() {
    force_voice(*this, {arg(0), arg(1)});
}

/** soundBatchAdd(command, reg, value): adds a sound command to the batch while it has room. */
void SoundUnit::soundBatchAdd() {
    queue(*this, static_cast<uint16_t>(arg(0)), arg(1), arg(2));
}

/** Sends the batch of this tick to the voices. It stays until the next reset. */
void SoundUnit::soundBatchExec() {
    const int32_t count = sword(globals.soundbatchlen);
    if (count <= 0) {
        return;
    }
    const auto size = static_cast<uint32_t>(count);
    const std::span commands(memory<SoundCommand>(globals.soundbatch, size), size);
    std::ranges::for_each(commands, send);
    sound_changed("batch");
}

/** Empties the sound command batch. */
void SoundUnit::soundBatchReset() {
    slot(globals.soundbatchlen) = 0;
}

/** soundCalcVol(entry, pos, left, right, dist, range): the stereo volume of a sound. */
void SoundUnit::soundCalcVol() {
    const auto levels =
        levels_of(*this, *memory<SoundEntry>(arg(0)), arg(1), ctx->f[kFpArg0], sarg(kArg4));
    if (levels) {
        *memory<int32_t>(arg(2)) = levels->left;
        *memory<int32_t>(arg(kArg3)) = levels->right;
    }
}

/** Counts down to the next line of the announcer and picks one that differs from the last. */
void SoundUnit::announceTick() {
    auto &countdown = *memory<int32_t>(globals.announcecountdown);
    if (countdown < 0) {
        const bool pal = std::string_view(game_version()) == "eu";
        countdown = announcer_pause(random_number(*this)) * (pal ? kPalFields : kNtscFields);
    }
    countdown -= sword(globals.updateframesi);
    if (countdown > 0) {
        return;
    }
    uint32_t &last = slot(globals.lastannounce);
    const auto *const lines =
        std::ranges::find(kAnnouncers, word(globals.level), &Announcer::level);
    if (lines == kAnnouncers.end()) {
        last = static_cast<uint32_t>(kNoChannel);
        return;
    }
    uint32_t sound = last;
    while (sound == last) {
        sound = random_number(*this) % lines->count + lines->first;
    }
    (void)take_slot(*this, {.sound = sound});
    last = sound;
}

/** Plays the sounds of a tick, with every voice of the host looked up again. */
void SoundUnit::soundTick() {
    cast_forget_voices(*this);
    announceTick();
    for (uint32_t i = 0; i < kDelays; ++i) {
        advance_delay(*this, i);
    }
    follow_loops(*this);
    soundBatchExec();
    soundBatchReset();
}

/** soundLoad(sound): loads a sound into the selected buffer. */
void SoundUnit::soundLoad() {
    bring_in(*this, sound_entry(*this, arg(0)));
}

/** soundStop(channel): releases a voice. */
void SoundUnit::soundStop() {
    queue_release(*this, arg(0));
}

/** soundDelayStop(slot): gives the slot of a waiting sound back and releases its voice. */
void SoundUnit::soundDelayStop() {
    if (sarg(0) < 0) {
        return;
    }
    auto &d = *memory<DelaySound>(globals.delaysounds + arg(0) * uint32_t{sizeof(DelaySound)});
    if (d.channel >= 0) {
        queue_release(*this, static_cast<uint32_t>(d.channel));
    }
    d.held = 0;
}

/** soundStart(sound, pos): starts a sound and gives its channel, or -1. */
void SoundUnit::soundStart() {
    result(play_sound(*this, arg(0), arg(1), kUsualFloor, kUsualDistance));
}

/** getNextChannel(core, voice): gives the next voice of those that take turns. */
void SoundUnit::getNextChannel() {
    const Channel channel = take_turn(*this);
    slot(arg(0)) = channel.core;
    slot(arg(1)) = channel.voice;
}

/** soundStartRange(sound, pos, range, dist): starts a sound with its own floor and fade
 *  distance. */
void SoundUnit::soundStartRange() {
    result(play_sound(*this, arg(0), arg(1), sarg(2), ctx->f[kFpArg0]));
}

/** soundDelayStartEx(sound, pos, ticks, held): starts a sound later and gives its slot, or -1. */
void SoundUnit::soundDelayStartEx() {
    result(take_slot(*this, {.sound = arg(0),
                             .pos = arg(1),
                             .ticks = sarg(2),
                             .held = static_cast<uint16_t>(arg(kArg3))}));
}

/** soundStartLoop(sound, pos): starts a loop and gives its voice, or 0. */
void SoundUnit::soundStartLoop() {
    result(play_loop(*this, arg(0), arg(1), kUsualDistance));
}

/** soundStartLoopRange(sound, pos, dist): starts a loop with its own fade distance. */
void SoundUnit::soundStartLoopRange() {
    result(play_loop(*this, arg(0), arg(1), ctx->f[kFpArg0]));
}

/** soundSetLoopPos(voice, pos): moves a loop. */
void SoundUnit::soundSetLoopPos() {
    auto &loop = *memory<LoopSound>(globals.loopsounds +
                                    (arg(0) - kFirstLoopVoice) * uint32_t{sizeof(LoopSound)});
    loop.place = *memory<MoTechVec3>(arg(1));
    loop.placed = 1;
}

/** soundAddPreLoad(sound): asks for the file of a sound with the files of the level. */
void SoundUnit::soundAddPreLoad() {
    want_file(*this, sound_entry(*this, arg(0)));
}
