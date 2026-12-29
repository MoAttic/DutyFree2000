// SPDX-License-Identifier: GPL-3.0-or-later
// The volume of a sound in the world: the fade of the nearest player, the pan of a single view and
// the option volume.
#include "dfs_check.h"
#include "native_vectors.h"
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
/** What an output holds before a call. */
constexpr uint32_t kUntouched = 0xdeadbeef;

struct Levels {
    uint32_t left, right;
    bool operator==(const Levels &) const = default;
};

struct Sound : NativeVectors {
    using NativeVectors::NativeVectors;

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
