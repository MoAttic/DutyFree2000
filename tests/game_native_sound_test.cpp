// SPDX-License-Identifier: GPL-3.0-or-later
// The sounds and the music of the game on made up records: the volume of a sound in the world, the
// voices that a sound takes, the sounds that wait, the loops, the announcer, the sound memory and
// the track of a level. The host voices of the sound chip tell what was sent.
#include "client/snd_public.h"
#include "dfs_check.h"
#include "g_guest.h"
#include "g_public.h"
#include "native_vectors.h"
#include <algorithm>
#include <array>
#include <string>
namespace {
constexpr uint32_t soundCalcVol[] = {0x002049C0, 0x00204760, 0x002049C0};
constexpr uint32_t players[] = {0x003AFA20, 0x003A40A0, 0x003C9C88};
constexpr uint32_t currentplayer[] = {0x003AFA24, 0x003A40A4, 0x003C9C8C};
constexpr uint32_t gv_soundvolume[] = {0x003537E8, 0x003485E0, 0x00353B80};
/** The guest records of the test. */
constexpr uint32_t kEntry = 0x500000, kPosition = 0x501000, kLeft = 0x502000, kRight = 0x502004,
                   kRecords = 0x600000, kView = 0x700000;
constexpr uint32_t kRecordBytes = 1820, kEye = 0x98, kViewPointer = 0x6e4, kRangeScale = 20;
/** The full option volume, which keeps a level as it is. */
constexpr uint32_t kFullVolume = 16;
/** The tables, the flags and the sizes of sound.c. */
constexpr uint32_t kSounds = 1215, kEntryBytes = 36, kGun = 1, kCharacter = 2, kFront = 4,
                   kOneLevel = 8, kSpecial = 16, kPreloaded = 0x80;
/** The made up guest memory of a pack, of a preload record and of the record of a map. */
constexpr uint32_t kPack = 0x710000, kPreload = 0x720000, kMap = 0x721000, kMapTune = 8;
/** What an output holds before a call. */
constexpr uint32_t kUntouched = 0xdeadbeef;

struct Levels {
    uint32_t left, right;
    bool operator==(const Levels &) const = default;
};

/** The file that the made up guest file code knows, and what it was asked. */
struct Files {
    std::vector<uint8_t> bytes;
    unsigned loads = 0;
    std::vector<uint32_t> preloads;
} g_files;

/** Ends a made up guest function with a result. */
void answer(R5900Context *c, uint32_t value) {
    c->r[2] = _mm_cvtsi32_si128(static_cast<int32_t>(value));
    c->pc = getRegU32(c, 31);
}

/** Stands in for the file functions, over the one file. */
void file_body(uint8_t *ram, R5900Context *c, PS2Runtime *) {
    const GuestSymbols &at = *game_symbols();
    if (c->pc == at.fileGetMem) {
        return answer(c, kPack);
    }
    if (c->pc == at.fileLoadTo) {
        ++g_files.loads;
        assert(getRegU32(c, 6) == g_files.bytes.size());
        std::ranges::copy(g_files.bytes, ram + getRegU32(c, 5));
    } else {
        assert(c->pc == at.fileSize);
    }
    answer(c, static_cast<uint32_t>(g_files.bytes.size()));
}

struct Sound : NativeVectors {
    using NativeVectors::NativeVectors;

    /** The addresses of the edition under test. */
    const GuestSymbols &at() const {
        assert(game_promote_select(v.name));
        return *game_symbols();
    }
    /** Runs a function of the unit by its name. */
    int32_t sound(const char *name, std::initializer_list<uint32_t> args = {},
                  std::initializer_list<float> floats = {}) {
        assert(game_promote_select(v.name));
        std::array<uint32_t, std::size(versions)> address{};
        address.fill(game_symbol_address(name));
        return static_cast<int32_t>(run(address.data(), Integer, args, floats));
    }
    void attach(uint32_t address, game_native_fn function) {
        g_ps2RecompiledFunctionTable[(address - g_ps2RecompiledFunctionTableBase) / 4] = function;
    }
    void halfword(uint32_t address, uint16_t value) {
        std::memcpy(&ram[address], &value, sizeof value);
    }
    uint32_t entry(uint32_t sound) const {
        return at().sounds + sound * kEntryBytes;
    }
    uint32_t address_of(uint32_t sound) {
        return word_at(entry(sound) + 24);
    }
    void flags(uint32_t sound, uint32_t value) {
        halfword(entry(sound) + 22, static_cast<uint16_t>(value));
    }
    uint16_t flags_of(uint32_t sound) const {
        return half(entry(sound) + 22);
    }
    /** A sound with known envelope numbers at full volume. */
    void define(uint32_t sound, uint32_t flag, uint32_t address) {
        constexpr uint16_t fields[] = {0x11, 3, 0x22, 0xa, 0x15, 0x777, 100};
        std::memcpy(&ram[entry(sound) + 8], fields, sizeof fields);
        word(entry(sound) + 4, 0x40000 + sound);
        flags(sound, flag);
        word(entry(sound) + 24, address);
    }

    /** The unit as the program has it after the boot, on a level of its own. */
    void boot(uint32_t level) {
        const GuestSymbols &to = at();
        for (const uint32_t file : {to.fileGetMem, to.fileSize, to.fileLoadTo}) {
            fake(file, file_body);
        }
        fake(to.preloadAddFile, [](uint8_t *, R5900Context *c, PS2Runtime *) {
            g_files.preloads.push_back(getRegU32(c, 4));
            answer(c, 0);
        });
        fake(to.preloadGetFile,
             [](uint8_t *, R5900Context *c, PS2Runtime *) { answer(c, kPreload); });
        g_files = {};
        for (uint32_t i = 0; i < kSounds; ++i) {
            flags(i, kGun);
        }
        word(to.nextvoice, 11);
        word(to.sound_core, UINT32_MAX);
        word(to.sound_voice, UINT32_MAX);
        word(to.lastsoundframenum, UINT32_MAX);
        word(to.gv_playsound, 1);
        word(to.soundVolume, kFullVolume);
        word(to.tickframesi, 1);
        word(to.updateframesi, 0);
        word(to.level, level);
        sound("soundMake");
        sound("soundReset");
        word(to.announcecountdown, 1000);
    }

    /** A start takes the next voice, once in a tick, and reaches the chip with the batch. */
    void starts() {
        boot(5);
        const GuestSymbols &to = at();
        define(7, 0, 0x6000);
        assert(sound("soundStart", {7, 0}) == 11 << 1);
        assert(sound("soundStart", {7, 0}) == -1 && sound("soundStart", {8, 0}) == -1);
        word(to.tickframenum, 1);
        assert(sound("soundStartRange", {7, 0, 1024}, {50.0f}) == 12 << 1);
        word(to.gv_playsound, 0);
        assert(sound("soundStart", {9, 0}) == -1);
        assert(!sound_voice(0, 11).active && word_at(to.soundbatchlen) == 14);
        sound("soundBatchExec");
        const SoundVoiceState &voice = sound_voice(0, 11);
        assert(voice.active && voice.key_on_seq == 1 && sound_voice(0, 12).active);
        assert(voice.voll == 8191 && voice.volr == 8191 && voice.pitch == 0x777);
        assert(voice.adsr1 == 0x913a && voice.adsr2 == 0xc8b5 && voice.ssa == 0x6000);
        assert(sound_master(0).left == 0x3fff && sound_master(1).right == 0x3fff);
        sound("soundBatchReset");
        sound("soundStop", {11 << 1});
        sound("soundBatchExec");
        assert(!voice.active && voice.key_off_seq == 2 && sound_voice(0, 12).active);
        sound("soundEnd");
        assert(!sound_voice(0, 12).active);

        // The voices of the first core from 11 on and then all of the second take turns.
        constexpr uint32_t turns[][2] = {{0, 23}, {1, 0}, {1, 1}};
        word(to.nextvoice, 23);
        for (const auto &turn : turns) {
            sound("getNextChannel", {kLeft, kRight});
            assert(word_at(kLeft) == turn[0] && word_at(kRight) == turn[1]);
        }
        word(to.nextvoice, 23);
        sound("getNextChannel", {kLeft, kRight});
        assert(word_at(to.nextcore) == 0 && word_at(to.nextvoice) == 11);
    }

    /** The voice of a character comes into sound memory over six ticks and keeps its slot until the
     *  game gives it back. */
    void waits() {
        boot(5);
        const GuestSymbols &to = at();
        define(9, kCharacter, 0);
        g_files.bytes.resize(96);
        for (uint32_t i = 0; i < 32; ++i) {
            ram[kPack + 64 + i] = static_cast<uint8_t>(i + 1);
        }
        assert(sound("soundDelayStartEx", {9, 0, 1, 1}) == 0);
        for (int tick = 0; tick < 3; ++tick) {
            sound("soundTick");
        }
        assert(word_at(to.transinprogress) == 1 && address_of(9) == 0);
        // The host forgets its voices at every tick, and the sample still arrives.
        word(entry(9) + 28, 0);
        sound("soundTick");
        assert(address_of(9) == 0x1b0000 && word_at(entry(9) + 32) == 96);
        assert(std::equal(&ram[kPack + 64], &ram[kPack + 160], sound_spu_ram() + 0x1b0000));
        sound("soundTick");
        assert(word_at(to.transinprogress) == 0 && !sound_voice(0, 2).active);
        sound("soundTick");
        assert(sound_voice(0, 2).active && sound_voice(0, 2).ssa == 0x1b0000);
        assert(word_at(to.sound_voice) == UINT32_MAX && word_at(to.soundbatchlen) == 0);
        assert(sound("soundDelayStartEx", {7, 0, 9, 0}) == 1);
        sound("soundDelayStop", {UINT32_MAX});
        sound("soundDelayStop", {0});
        sound("soundTick");
        assert(!sound_voice(0, 2).active && sound("soundDelayStartEx", {7, 0, 9, 0}) == 0);
        for (int32_t slot = 2; slot < 10; ++slot) {
            assert(sound("soundDelayStartEx", {7, 0, 9, 0}) == slot);
        }
        assert(sound("soundDelayStartEx", {7, 0, 9, 0}) == -1);

        // A special sound has a buffer and a voice of its own.
        sound("soundRestart");
        define(10, kSpecial, 0);
        sound("soundDelayStartEx", {10, 0, 0, 0});
        for (int tick = 0; tick < 6; ++tick) {
            sound("soundTick");
        }
        assert(address_of(10) == 0x168000 && sound_voice(0, 4).active);
    }

    /** Six loops have voices of their own, and one with a place follows it at every tick. */
    void loops() {
        boot(5);
        scene(1, 100);
        eye(0, 0.0f, 0.0f, 0.0f);
        define(7, 0, 0x6000);
        put(kPosition, {0.0f, 0.0f, -100.0f});
        assert(sound("soundStartLoop", {7, 0}) == 5);
        assert(sound("soundStartLoopRange", {7, kPosition}, {200.0f}) == 6);
        for (int32_t voice = 7; voice <= 10; ++voice) {
            assert(sound("soundStartLoop", {7, 0}) == voice);
        }
        assert(sound("soundStartLoop", {7, 0}) == 0);
        sound("soundTick");
        assert(sound_voice(0, 5).active && sound_voice(0, 5).voll == 8191);
        assert(sound_voice(0, 6).voll == 4095);
        put(kPosition, {0.0f, 0.0f, -50.0f});
        sound("soundSetLoopPos", {6, kPosition});
        sound("soundTick");
        assert(sound_voice(0, 6).voll == 6143 && sound_voice(0, 6).volr == 6143);
        // The loop without a place keeps the level of its start.
        assert(sound_voice(0, 5).voll == 8191);
    }

    /** The announcer waits 20 to 60 seconds and never says one line twice in a row. */
    void announces() {
        boot(11);
        const GuestSymbols &to = at();
        const int32_t fields = std::string_view(v.name) == "eu" ? 50 : 60;
        for (const uint32_t seed : {1u, 0x80000001u, 0xffffffffu, 0x12345678u}) {
            word(to.seed, seed);
            word(to.announcecountdown, UINT32_MAX);
            sound("announceTick");
            const auto wait = static_cast<int32_t>(word_at(to.announcecountdown));
            assert(wait % fields == 0 && wait >= 20 * fields && wait <= 60 * fields);
        }
        uint32_t last = UINT32_MAX;
        for (uint32_t slot = 0; slot < 8; ++slot) {
            word(to.announcecountdown, 0);
            sound("announceTick");
            const uint32_t line = word_at(to.lastannounce);
            assert((line == 383 || line == 384) && line != last);
            assert(word_at(to.delaysounds + slot * 32 + 4) == line);
            last = line;
        }
        word(to.level, 5);
        sound("announceTick");
        assert(word_at(to.lastannounce) == UINT32_MAX);
    }

    /** A level lays out sound memory, asks for its special sounds and loads what it needs. */
    void loads() {
        boot(102);
        const GuestSymbols &to = at();
        assert(word_at(to.soundbuffers + 16) == 0x138000 &&
               word_at(to.soundbuffers + 20) == 0x40000);
        word(to.level, 5);
        define(11, kSpecial | kOneLevel | 5 << 8, 0x1234);
        define(12, kSpecial | kOneLevel | 6 << 8, 0x1234);
        define(13, kOneLevel | 5 << 8, 0x1234);
        define(14, kFront, 0x1234);
        sound("soundReset");
        assert(word_at(to.soundbuffers + 16) == 0x1a8000 && address_of(11) == 0);
        assert(g_files.preloads == std::vector<uint32_t>{0x40000 + 11});
        assert(flags_of(11) & kPreloaded && !(flags_of(12) & kPreloaded));
        word(kPreload + 16, kPack);
        word(kPreload + 20, 777);
        sound("soundResetAfter");
        assert(word_at(entry(11) + 28) == kPack && word_at(entry(11) + 32) == 777);
        assert(word_at(entry(12) + 28) == 0 && word_at(entry(12) + 32) == 0);

        // The end of a sample repeats until its last block is full.
        g_files.bytes.resize(64 + 80);
        for (size_t i = 0; i < g_files.bytes.size(); ++i) {
            g_files.bytes[i] = static_cast<uint8_t>(i);
        }
        sound("soundSelectBuffer", {0});
        word(to.level, 104);
        sound("soundPreload");
        assert(g_files.loads == 0);
        word(to.level, 5);
        sound("soundPreload");
        assert(g_files.loads == 2 && address_of(13) == 20496 && address_of(14) == 20496 + 128);
        assert(word_at(entry(13) + 32) == 128 && word_at(to.soundbuffers + 8) == 20496 + 256);
        const uint8_t *sample = sound_spu_ram() + 20496;
        assert(sample[0] == 64 && sample[79] == 143 && sample[80] == 128 && sample[127] == 143);
        sound("soundLoad", {13});
        assert(g_files.loads == 2);
        word(to.level, 101);
        word(entry(14) + 24, 0);
        sound("soundPreload");
        assert(g_files.loads == 3 && address_of(14) == 20496 + 256);
        sound("soundAddPreLoad", {13});
        assert(g_files.preloads.back() == 0x40000 + 13);
    }

    /** The tune of a level plays, pauses, changes its level in steps and ends. */
    void music() {
        boot(100);
        const GuestSymbols &to = at();
        attach(to.bossCheckParm, [](uint8_t *, R5900Context *c, PS2Runtime *) { answer(c, 0); });
        attach(to.mmfileGetInfo, [](uint8_t *, R5900Context *c, PS2Runtime *) { answer(c, kMap); });
        halfword(kMap + kMapTune, 3);
        halfword(kMap + kMapTune + 2, 77);
        word(to.gv_musicvolume, 16);
        sound("musicMake");
        sound("musicRestart");
        assert(word_at(to.tunenum) == 0 && !sound_stream_playing());
        word(to.gv_playmusic, 1);
        sound("musicReset");
        assert(std::string(sound_stream_track()) == "cdrom0:\\MUSIC\\1077.MSC;1");
        assert(word_at(to.tunenum) == 77 && word_at(to.musicopened) == 1);
        assert(sound_stream_playing() && sound_stream_volume() == 0x3fff3fff);
        assert(sound("musicGetState") == 2 && sound("musicDefinitelyStopped") == 0);
        sound("musicStop");
        assert(sound("musicGetState") == 1 && sound("musicDefinitelyStopped") == 1);
        sound("musicStart");
        assert(sound_stream_playing());
        word(to.curvol, 0x3000);
        word(to.destvol, 0x3180);
        sound("musicTick");
        assert(sound_stream_volume() == 0x31003100);
        sound("musicTick");
        sound("musicTick");
        assert(sound_stream_volume() == 0x31803180);
        word(to.destvol, 0x3100);
        sound("musicTick");
        assert(sound_stream_volume() == 0x31003100);
        sound("musicEnd");
        assert(!sound_stream_playing() && sound_stream_track()[0] == 0);
        assert(sound("musicGetState") == 0 && word_at(to.tunenum) == 0);
        sound("musicOpen", {0});
        assert(sound_stream_track()[0] == 0);
        sound("musicOpen", {5});
        assert(std::string(sound_stream_track()) == "cdrom0:\\MUSIC\\1005.MSC;1");
        sound("musicClose");
        assert(sound_stream_track()[0] == 0 && word_at(to.musicopened) == 0);
    }

    void scene(unsigned count, uint32_t scale) {
        word(v.players, count);
        word(players[index], kRecords);
        word(currentplayer[index], kRecords);
        word(kEntry + kRangeScale, scale);
        word(gv_soundvolume[index], kFullVolume);
        word(kRecords + kViewPointer, 0);
    }
    void eye(unsigned player, float x, float y, float z) {
        put(kRecords + player * kRecordBytes + kEye, {x, y, z});
    }
    /** A view matrix from the rows that the x, y and z of the world go to. */
    void view(std::initializer_list<float> rows) {
        put(kView, rows);
        word(kRecords + kViewPointer, kView);
    }
    Levels play(float x, float y, float z, uint32_t floor = 0) {
        put(kPosition, {x, y, z});
        return call(kPosition, floor);
    }
    Levels call(uint32_t position, uint32_t floor) {
        word(kLeft, kUntouched);
        word(kRight, kUntouched);
        run(soundCalcVol, None, {kEntry, position, kLeft, kRight, floor}, {200.0f});
        return {word_at(kLeft), word_at(kRight)};
    }

    void vectors() {
        volumes();
        starts();
        waits();
        loops();
        announces();
        loads();
        music();
    }

    /** The volume of a sound in the world. */
    void volumes() {
        // No position: full and centred, over the floor, under the option volume.
        scene(1, 100);
        assert((call(0, 0) == Levels{8191, 8191}));
        scene(1, 50);
        assert((call(0, 1024) == Levels{4607, 4607}));
        word(gv_soundvolume[index], 8);
        assert((call(0, 1024) == Levels{2303, 2303}));

        // The nearest of two players, 50 away, fades a quarter and never pans.
        scene(2, 100);
        eye(0, 0.0f, 0.0f, -100.0f);
        eye(1, 30.0f, 0.0f, 40.0f);
        view({1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0});
        assert((play(0.0f, 0.0f, 0.0f) == Levels{6143, 6143}));
        assert((play(0.0f, 0.0f, 900.0f, 1024) == Levels{1024, 1024}));

        // One view takes the far side down by the sine of the azimuth.
        scene(1, 100);
        eye(0, 0.0f, 0.0f, 0.0f);
        assert((play(30.0f, 0.0f, -40.0f) == Levels{6143, 6143}));
        view({1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0});
        assert((play(30.0f, 0.0f, -40.0f) == Levels{2457, 6143}));
        assert((play(-30.0f, 0.0f, -40.0f) == Levels{6143, 2457}));
        // A turned view: the z of the world is its right and the x of the world is behind.
        view({0, 0, -1, 0, 0, 1, 0, 0, 1, 0, 0, 0});
        assert((play(40.0f, 0.0f, 30.0f) == Levels{2457, 6143}));
        // On the listener and straight above it there is no side.
        assert((play(0.0f, 0.0f, 0.0f) == Levels{8191, 8191}));
        assert((play(0.0f, 50.0f, 0.0f) == Levels{6143, 6143}));

        // Without a player a sound in the world keeps the levels the caller had.
        scene(0, 100);
        assert((play(1.0f, 2.0f, 3.0f) == Levels{kUntouched, kUntouched}));
    }
};
} // namespace
static int test_main(int argc, char **argv) {
    return runVectors<Sound>(argc, argv);
}

int main(int argc, char **argv) {
    test_begin();
    const int status = test_main(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
