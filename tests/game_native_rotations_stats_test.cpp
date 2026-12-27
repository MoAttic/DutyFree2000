// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "native_vectors.h"

constexpr uint32_t StatsSet[] = {0x00223DE0, 0x00223010, 0x00223DD0};
constexpr uint32_t StatsAdd[] = {0x00223E60, 0x00223090, 0x00223E50};
constexpr uint32_t StatsGet[] = {0x00223EE8, 0x00223118, 0x00223ED8};
constexpr uint32_t camSetMode[] = {0x0027E310, 0x0027B2D8, 0x0027E638};
constexpr uint32_t camGetMode[] = {0x0027E318, 0x0027B2E0, 0x0027E640};
constexpr uint32_t timePause[] = {0x002B6818, 0x002B2E90, 0x002B6B80};
constexpr uint32_t timeGetPause[] = {0x002B6850, 0x002B2EC8, 0x002B6BB8};
constexpr uint32_t bulletGetGroupType[] = {0x00289490, 0x00286408, 0x002897B8};
constexpr uint32_t bulletTypeExplosive[] = {0x002894B0, 0x00286428, 0x002897D8};
constexpr uint32_t addhead[] = {0x002894D0, 0x00286448, 0x002897F8};
constexpr uint32_t addtail[] = {0x00289518, 0x00286490, 0x00289840};

struct StatsVectors : NativeVectors {
    using NativeVectors::NativeVectors;
    void vectors() {
        word(v.players, 2);
        word(v.active, 1);
        word(v.params + 72, 0);
        word(v.params + 80, 0);
        word(v.limit, bits(100));
        run(StatsSet, None, {3, 0}, {6});
        run(StatsSet, None, {3, 1}, {-2});
        run(StatsSet, None, {3, 2}, {4});
        run(StatsAdd, None, {3, 2}, {2});
        expect(v.stats + 2 * 1368 + 12, {6});
        assert(run(StatsGet, Float, {3, 2}) == bits(6));
        run(StatsSet, None, {3, 3}, {9});
        assert(run(StatsGet, Float, {3, 3}) == 0);
        word(v.params + 72, 6);
        run(StatsSet, None, {3, 3}, {12});
        word(v.params + 72, 7);
        assert(run(StatsGet, Float, {3, 3}) == bits(12));
        word(v.params + 72, 0);
        word(v.params + 80, 32);
        run(StatsAdd, None, {3, 3}, {1});
        assert(run(StatsGet, Float, {3, 3}) == bits(13));
        word(v.params + 80, 0);
        word(v.active, 15);
        run(StatsAdd, None, {3, 14}, {77});
        assert(run(StatsGet, Float, {3, 14}) == 0);

        run(camSetMode, None, {0xfffffffe});
        assert(word_at(v.camera) == 0xfffffffe);
        assert(run(camGetMode, Integer, {}) == -2);
        word(v.paused, 0);
        assert(run(timeGetPause, Integer, {}) == 0);
        run(timePause, None, {1});
        assert(word_at(v.paused) == 1);
        run(timePause, None, {0});
        assert(word_at(v.paused) == UINT32_MAX);
        run(timePause, None, {1});
        assert(run(timeGetPause, Integer, {}) == 1);
        for (unsigned type : {7, 8, 13, 14, 16, 17, 18, 19}) {
            assert(run(bulletGetGroupType, Integer, {type}) == (type >= 14 && type < 17));
            assert(run(bulletTypeExplosive, Integer, {type}) == (type >= 8 && type < 19));
        }
        constexpr unsigned pool = 0x8000;
        word(v.bullets, pool);
        word(v.head + 4, 21);
        word(v.tail + 4, 48);
        run(addhead, None, {20, 1});
        assert(word_at(v.head + 4) == 20 && word_at(pool + 21 * 276 + 8) == 20);
        assert(word_at(pool + 20 * 276 + 4) == 21 && word_at(pool + 20 * 276 + 8) == UINT32_MAX);
        run(addtail, None, {49, 1});
        assert(word_at(v.tail + 4) == 49 && word_at(pool + 48 * 276 + 4) == 49);
        assert(word_at(pool + 49 * 276 + 8) == 48 && word_at(pool + 49 * 276 + 4) == UINT32_MAX);
        std::printf("%s rotations_stats vectors=%u\n", v.name, calls);
    }
};

static int test_main(int argc, char **argv) {
    return runVectors<StatsVectors>(argc, argv);
}

int main(int argc, char **argv) {
    test_begin();
    const int status = test_main(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
