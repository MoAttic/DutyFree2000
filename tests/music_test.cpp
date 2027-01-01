// SPDX-License-Identifier: GPL-3.0-or-later
// The stream music against a disc held in memory: one current track through every replace, stop and
// hold, and a loop that wraps at one exact frame with no drift, for a track of the disc and for an
// Ogg file of the pack.
#include "client/snd_music.h"
#include "dfs_check.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>
#include <numbers>
#include <utility>
#include <vector>

using dfs::client::Music;
using dfs::client::StereoLevel;

namespace {
/** The bytes of a test track: five ADPCM blocks a side, 140 source frames. */
constexpr uint32_t kBlocks = 5, kTrackBytes = kBlocks * 2 * dfs::client::kAdpcmBlockBytes;
/** The output frames of its loop, 140 frames of 44.1 kHz at 48 kHz. */
constexpr uint64_t kLoop = 152;
/** The output frames of the shortest ramp, 5 ms. */
constexpr size_t kRamp = kAudioRateHz * MOTECH_MUSIC_DECLICK_MS / 1000;
/** The sectors of the test disc: a steady quiet track, a steady loud one and one that moves. */
constexpr uint32_t kQuiet = 1, kLoud = 2, kMoving = 3, kMissing = 4;
/** The sector from which on the disc holds an Ogg file, and the frames of its track. */
constexpr uint32_t kSong = 100;
constexpr size_t kSongFrames = 2205;
constexpr int kQuietLevel = 1024, kLoudLevel = 1792;

/** A track whose block at index holds nibble(index) on the left and its negative on the right. */
template <class Nibble> std::vector<uint8_t> track(Nibble &&nibble) {
    constexpr uint8_t shift = 4; // a nibble of one is 256
    std::vector<uint8_t> bytes(kTrackBytes);
    for (uint32_t block = 0; block < kBlocks * 2; ++block) {
        const int value = block < kBlocks ? nibble(block) : -nibble(block - kBlocks);
        uint8_t *at = bytes.data() + size_t{block} * dfs::client::kAdpcmBlockBytes;
        at[0] = shift;
        const auto low = static_cast<uint8_t>(value & 0x0f);
        std::memset(at + 2, low | (low << 4), dfs::client::kAdpcmBlockBytes - 2);
    }
    return bytes;
}

/** The bytes of the track at a sector, null past the disc. */
const std::vector<uint8_t> *on_disc(uint32_t sector) {
    static const std::vector<uint8_t> quiet = track([](uint32_t) { return 4; });
    static const std::vector<uint8_t> loud = track([](uint32_t) { return 7; });
    static const std::vector<uint8_t> moving =
        track([](uint32_t block) { return static_cast<int>(block) - 2; });
    switch (sector) {
    case kQuiet:
        return &quiet;
    case kLoud:
        return &loud;
    case kMoving:
        return &moving;
    default:
        return nullptr;
    }
}

/** The Ogg file on the disc, which a case replaces. */
std::vector<uint8_t> &song() {
    static std::vector<uint8_t> file;
    return file;
}

/** An Ogg file with a tone on the left and a lower one on the right. */
std::vector<uint8_t> song_at(uint32_t rate) {
    std::vector<int16_t> samples;
    for (size_t i = 0; i < kSongFrames; ++i) {
        const double turn = 2 * std::numbers::pi * static_cast<double>(i) / kSongFrames;
        samples.push_back(static_cast<int16_t>(std::lround(8000 * std::sin(turn * 20))));
        samples.push_back(static_cast<int16_t>(std::lround(4000 * std::sin(turn * 10))));
    }
    dfs::client::OggWriter writer(rate);
    writer.put(samples);
    return writer.finish();
}

/** Reads sectors of the Ogg file, the last one filled up with zeros. */
uint32_t read_song(size_t sector, uint32_t count, uint8_t *dst) {
    for (uint32_t i = 0; i < count; ++i, dst += dfs::client::kDiscSectorBytes) {
        const size_t at = (sector + i) * dfs::client::kDiscSectorBytes;
        if (at >= song().size()) {
            return i;
        }
        std::memset(dst, 0, dfs::client::kDiscSectorBytes);
        std::memcpy(dst, song().data() + at,
                    std::min<size_t>(song().size() - at, dfs::client::kDiscSectorBytes));
    }
    return count;
}

uint32_t read_disc(uint32_t sector, uint32_t count, uint8_t *dst) {
    if (sector >= kSong) {
        return read_song(sector - kSong, count, dst);
    }
    const std::vector<uint8_t> *bytes = on_disc(sector);
    if (bytes == nullptr) {
        return 0;
    }
    std::memcpy(dst, bytes->data(), bytes->size());
    return count;
}

constexpr AudioDisc kDisc{nullptr, read_disc};

/** A disc whose reads end in an error, as a song that finds no memory does. */
constexpr AudioDisc kBrokenDisc{
    nullptr, [](uint32_t, uint32_t, uint8_t *) -> uint32_t { throw std::bad_alloc(); }};

/** The left levels of the next frames under a stream state. */
std::vector<int> play(Music &music, size_t frames, unsigned state = kStreamPlaying) {
    std::vector<int> left;
    for (size_t i = 0; i < frames; ++i) {
        const StereoLevel out = music.frame(state, {1.0f, 1.0f}, true);
        left.push_back(static_cast<int>(out.left));
    }
    return left;
}

/** True when every level from a place on equals the wanted one. */
bool steady_from(const std::vector<int> &levels, size_t from, int wanted) {
    return std::all_of(levels.begin() + static_cast<std::ptrdiff_t>(from), levels.end(),
                       [wanted](int level) { return level == wanted; });
}

int loudest(const std::vector<int> &levels) {
    int most = 0;
    for (const int level : levels) {
        most = std::max(most, std::abs(level));
    }
    return most;
}

/** The left channel of the moving track as one loop at the mix rate. */
std::vector<int> moving_loop() {
    const auto moving =
        dfs::client::load_song({kDisc, kMoving, kTrackBytes, 0}, [] { return false; });
    std::vector<int> left;
    for (size_t i = 0; i < moving->samples.size(); i += dfs::client::kChannels) {
        left.push_back(moving->samples[i]);
    }
    return left;
}

/** True when the levels from a place on follow the loop, the first level being its frame start. */
bool follows_loop(const std::vector<int> &levels, size_t from, uint64_t start) {
    const std::vector<int> loop = moving_loop();
    for (size_t i = from; i < levels.size(); ++i) {
        if (levels[i] != loop[(start + i) % loop.size()]) {
            return false;
        }
    }
    return true;
}

void replace_leaves_one_track() {
    Music music;
    music.open(kDisc, kQuiet, kTrackBytes, 0);
    CHECK(steady_from(play(music, kRamp * 2), kRamp, kQuietLevel));
    music.open(kDisc, kLoud, kTrackBytes, 0);
    const std::vector<int> crossed = play(music, kRamp * 2);
    CHECK(loudest(crossed) <= kLoudLevel);
    CHECK(steady_from(crossed, kRamp, kLoudLevel));
}

void rapid_replaces_never_stack() {
    Music music;
    music.open(kDisc, kLoud, kTrackBytes, 0);
    play(music, kRamp);
    std::vector<int> all;
    for (const uint32_t sector : {kQuiet, kLoud, kQuiet, kLoud, kQuiet}) {
        music.open(kDisc, sector, kTrackBytes, 0);
        const std::vector<int> part = play(music, kRamp / 3);
        all.insert(all.end(), part.begin(), part.end());
    }
    CHECK(loudest(all) <= kLoudLevel);
    CHECK(steady_from(play(music, kRamp * 2), kRamp, kQuietLevel));
    // Asked for but replaced before a frame: only the last one sounds.
    music.open(kDisc, kQuiet, kTrackBytes, 0);
    music.open(kDisc, kLoud, kTrackBytes, 0);
    CHECK(steady_from(play(music, kRamp * 2), kRamp, kLoudLevel));
}

void stop_is_clean() {
    Music music;
    music.open(kDisc, kLoud, kTrackBytes, 0);
    play(music, kRamp * 2);
    const uint64_t at = music.frames();
    const std::vector<int> ending = play(music, kRamp * 2, kStreamStopped);
    CHECK(ending.front() > 0 && ending.front() < kLoudLevel);
    CHECK(std::is_sorted(ending.rbegin(), ending.rend()));
    CHECK(steady_from(ending, kRamp, 0));
    CHECK(music.frames() <= at + kRamp);
    // A short file holds no music and ends the track that plays.
    music.open(kDisc, kQuiet, kTrackBytes, 0);
    play(music, kRamp * 2);
    music.open(kDisc, kQuiet, kStreamMinBytes - 1, 0);
    CHECK(steady_from(play(music, kRamp * 2), kRamp, 0));
}

void hold_keeps_the_place() {
    Music music;
    music.open(kDisc, kMoving, kTrackBytes, 0);
    play(music, kRamp * 2);
    CHECK(steady_from(play(music, kRamp * 2, kStreamPaused), kRamp, 0));
    const uint64_t held = music.frames();
    CHECK(steady_from(play(music, kRamp * 2, kStreamPaused), 0, 0));
    CHECK(music.frames() == held);
    // The transport has moved as many frames as were counted, so the song goes on from there.
    CHECK(follows_loop(play(music, kRamp * 3), kRamp, held));
    CHECK(music.frames() == held + kRamp * 3);
}

void a_stop_while_held_stays_silent() {
    Music music;
    music.open(kDisc, kLoud, kTrackBytes, 0);
    play(music, kRamp * 2);
    play(music, kRamp * 2, kStreamPaused);
    CHECK(steady_from(play(music, kRamp, kStreamStopped), 0, 0));
    music.open(kDisc, kQuiet, kTrackBytes, 0);
    const std::vector<int> next = play(music, kRamp * 2);
    CHECK(loudest(next) <= kQuietLevel);
    CHECK(steady_from(next, kRamp, kQuietLevel));
}

void loop_wraps_without_drift() {
    CHECK(moving_loop().size() == kLoop);
    Music music;
    music.open(kDisc, kMoving, kTrackBytes, 0);
    constexpr size_t frames = kLoop * 200;
    const std::vector<int> levels = play(music, frames);
    CHECK(follows_loop(levels, kRamp, 0));
    CHECK(music.frames() == frames);
}

void a_seek_starts_inside_the_loop() {
    Music music;
    constexpr uint64_t start = kLoop * 1000 + 17;
    music.open(kDisc, kMoving, kTrackBytes, start);
    CHECK(follows_loop(play(music, kRamp * 3), kRamp, start));
    CHECK(music.frames() == start + kRamp * 3);
}

void an_unreadable_track_is_silent() {
    Music music;
    music.open(kDisc, kMissing, kTrackBytes, 0);
    CHECK(steady_from(play(music, kRamp), 0, 0));
    CHECK(music.frames() == 0);
}

void an_error_while_loading_drops_the_song() {
    Music music;
    music.open(kDisc, kLoud, kTrackBytes, 0);
    play(music, kRamp * 2);
    music.open(kBrokenDisc, kQuiet, kTrackBytes, 0);
    CHECK(steady_from(play(music, kRamp * 2), kRamp, 0));
    // The loader lives on and takes the next song.
    music.open(kDisc, kQuiet, kTrackBytes, 0);
    CHECK(steady_from(play(music, kRamp * 2), kRamp, kQuietLevel));
}

/** Starts the Ogg file on the disc. */
void open_song(Music &music) {
    music.open(kDisc, kSong, static_cast<uint32_t>(song().size()), 0);
}

void an_ogg_file_loops_at_its_exact_length() {
    // The same frames at two rates, so the loops have another length at the mix rate.
    for (const auto &[rate, loop] : {std::pair<uint32_t, size_t>{44100, 2400}, {48000, 2205}}) {
        song() = song_at(rate);
        CHECK(song().size() > dfs::client::kDiscSectorBytes);
        Music music;
        open_song(music);
        const std::vector<int> levels = play(music, loop * 3);
        const int top = loudest(levels);
        CHECK(top > 7000 && top < 9000);
        bool same = true;
        for (size_t i = kRamp; i + loop < levels.size(); ++i) {
            same = same && levels[i] == levels[i + loop];
        }
        CHECK(same && music.frames() == loop * 3);
    }
}

void a_broken_ogg_file_is_silent() {
    const std::vector<uint8_t> whole = song_at(44100);
    std::vector<uint8_t> half = whole, torn = whole;
    half.resize(half.size() / 2);
    std::fill(torn.begin() + 200, torn.end(), uint8_t{7});
    for (const auto &bytes : {half, torn, std::vector<uint8_t>{'O', 'g', 'g', 'S', 1, 2, 3, 4}}) {
        song() = bytes;
        song().resize(std::max<size_t>(song().size(), kStreamMinBytes));
        Music music;
        open_song(music);
        CHECK(steady_from(play(music, kRamp), 0, 0));
    }
}

void a_loaded_state_finds_its_track_again() {
    static uint32_t place = 0;
    constexpr AudioDisc moved{[](const char *, uint32_t *size, uint32_t *sector) {
                                  *size = 64;
                                  *sector = place;
                                  return place != 0;
                              },
                              nullptr};
    sound_clock_reset();
    const auto &stream = sound_clock().stream;
    sound_track("MUSIC/1001.MSC");
    sound_clock().rebased = false;
    place = 7;
    sound_clock_sync_stream(moved);
    CHECK(stream.disc_lsn == 7 && stream.file_size == 64);
    // Nothing looks for a track that plays on.
    place = 9;
    sound_clock_sync_stream(moved);
    CHECK(stream.disc_lsn == 7);
    sound_clock().stream.frames = 5;
    sound_clock().rebased = true;
    sound_clock_sync_stream(moved);
    CHECK(stream.disc_lsn == 9 && stream.frames == 5);
    place = 0;
    sound_clock_sync_stream(moved);
    CHECK(stream.disc_lsn == 0 && stream.file_size == 0);
}
} // namespace

int main(int argc, char **argv) {
    test_begin();
    CaseGroup cases(argc, argv);
    cases.run("replace", replace_leaves_one_track);
    cases.run("rapid_replace", rapid_replaces_never_stack);
    cases.run("stop", stop_is_clean);
    cases.run("hold", hold_keeps_the_place);
    cases.run("held_stop", a_stop_while_held_stays_silent);
    cases.run("loop", loop_wraps_without_drift);
    cases.run("seek", a_seek_starts_inside_the_loop);
    cases.run("unreadable", an_unreadable_track_is_silent);
    cases.run("load_error", an_error_while_loading_drops_the_song);
    cases.run("ogg", an_ogg_file_loops_at_its_exact_length);
    cases.run("broken_ogg", a_broken_ogg_file_is_silent);
    cases.run("loaded_state", a_loaded_state_finds_its_track_again);
    return test_finish();
}
