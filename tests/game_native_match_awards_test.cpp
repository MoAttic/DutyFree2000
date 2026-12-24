// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "native_vectors.h"
namespace {
constexpr uint32_t StatsTick[] = {0x00220BA8, 0x0021FE08, 0x00220B98};
constexpr uint32_t StatsKillMade[] = {0x00220BC8, 0x0021FE28, 0x00220BB8};
constexpr uint32_t StatsBodyPartHit[] = {0x002211A8, 0x00220408, 0x00221198};
constexpr uint32_t StatsCalc[] = {0x00221468, 0x002206C8, 0x00221458};
constexpr uint32_t StatsLifeReset[] = {0x00224428, 0x00223658, 0x00224418};
constexpr uint32_t StatsAddToLife[] = {0x002244D0, 0x00223700, 0x002244C0};
constexpr uint32_t StatsGetOverallLifestats[] = {0x00224878, 0x00223AA8, 0x00224868};
constexpr uint32_t StatsGetAward[] = {0x00224B20, 0x00223D50, 0x00224B10};
constexpr uint32_t StatsGetNumAwards[] = {0x00224B60, 0x00223D90, 0x00224B50};
constexpr uint32_t gameModeDisplayRank[] = {0x0021CC30, 0x0021C088, 0x0021CC20};
constexpr uint32_t UnlockCombo[] = {0x0021CCC8, 0x0021C120, 0x0021CCB8};
constexpr uint32_t UnlockCombo2[] = {0x0021CCD0, 0x0021C128, 0x0021CCC0};
constexpr uint32_t lvGetTuneNum[] = {0x00225950, 0x00224AC0, 0x00225940};
constexpr uint32_t lvIsValidGunCombo[] = {0x00227960, 0x00226E00, 0x00227950};
constexpr uint32_t lvGetGunComboNums[] = {0x00227790, 0x00226C30, 0x00227780};
constexpr uint32_t weatherGetWindAtPosition[] = {0x002A8450, 0x002A4FD8, 0x002A87A8};
constexpr uint32_t weatherCalcWindStrengthInDir[] = {0x002A8488, 0x002A5000, 0x002A87E0};
constexpr uint32_t decalGetRoomFromProp[] = {0x002A30C0, 0x0029FEA8, 0x002A3418};
constexpr uint32_t decalGetBulletTexScaleCol[] = {0x002A4758, 0x002A1348, 0x002A4AB0};
constexpr uint32_t disconnect[] = {0x002892D0, 0x00286248, 0x002895F8};
constexpr uint32_t isroomvisible[] = {0x00253F80, 0x00251490, 0x002542B0};
constexpr uint32_t isRoomVisibleByAnyPlayer[] = {0x00253FD0, 0x002514E0, 0x00254300};
constexpr uint32_t bgRoomBBIntersectionNumRooms[] = {0x00254048, 0x00251558, 0x00254378};
constexpr uint32_t bgCalcRoomArray[] = {0x00254118, 0x00251628, 0x00254448};
constexpr uint32_t bgIsAnyRoomsVisibleByPlayer[] = {0x002541D8, 0x002516E8, 0x00254508};
constexpr uint32_t awards[] = {0x00333178, 0x00327F50, 0x003334F8};
constexpr uint32_t medals[] = {0x003331A8, 0x00327F80, 0x00333528};
constexpr uint32_t gameframe[] = {0x003AE598, 0x003A2768, 0x003C87E8};
constexpr uint32_t challengedefs[] = {0x0032DAE0, 0x00322858, 0x0032DE60};
constexpr uint32_t gunpresets[] = {0x003340F8, 0x00328EE0, 0x00334478};
constexpr uint32_t temporary[] = {0x01FBCC60, 0x01FB54A0, 0x01FB96E0};
constexpr uint32_t bossCheckParm[] = {0x002000C0, 0x002000D0, 0x002000C0};
constexpr uint32_t unlockedcheats[] = {0x003AE73C, 0x003A294C, 0x003C898C};
constexpr uint32_t selectedcheats[] = {0x003AE740, 0x003A2950, 0x003C8990};
constexpr uint32_t allowedcheats[] = {0x003AE744, 0x003A2954, 0x003C8994};
constexpr uint32_t weather[] = {0x0036A6D0, 0x0035F750, 0x0036AA60};
constexpr uint32_t g_SinTable[] = {0x00375C60, 0x0036ABE0, 0x00376020};
constexpr uint32_t s_MovingPropRoom[] = {0x003AFAFC, 0x003A4214, 0x003C9D64};
constexpr uint32_t chrinfo[] = {0x003AFA28, 0x003A40A8, 0x003C9C90};
constexpr uint32_t roomdata[] = {0x00357330, 0x0034C140, 0x003576C0};
constexpr uint32_t currentplayer[] = {0x003AFA24, 0x003A40A4, 0x003C9C8C};
constexpr uint32_t levelrooms[] = {0x003AEA30, 0x003A309C, 0x003C8C98};
constexpr uint32_t bgNumRooms[] = {0x003AEA54, 0x003A30C0, 0x003C8CBC};
constexpr uint32_t frameSeconds[] = {0x003AC874, 0x003A0FF4, 0x003C53FC};
constexpr uint32_t lvlevelnum[] = {0x003AE760, 0x003A2A30, 0x003C89B0};
constexpr uint32_t lvinfo[] = {0x00333920, 0x003286F8, 0x00333CA0};
constexpr uint32_t languages[] = {0x002F2C18, 0, 0x002F2F98};
constexpr uint32_t cur_language[] = {0x003ADB44, 0, 0x003C66C4};

constexpr uint32_t seed[] = {0x3afc70, 0x3a4378, 0x3c9ed8};
struct MatchAwards : NativeVectors {
    using NativeVectors::NativeVectors;
    static constexpr uint32_t a = 0x500000, b = 0x501000, c = 0x502000, d = 0x503000;
    void stats() {
        word(v.players, 2);
        word(v.active, 0);
        word(v.params + 72, 0);
        word(v.params + 80, 0);
        word(gameframe[index], 120);
#ifndef WITH_GENERATED_TABLE
        put(frameSeconds[index], {index == 2 ? 1.0f / 50 : 1.0f / 60});
#endif
        std::memset(&ram[v.stats], 0, 1368 * 2);
        word(a, 0);
        word(b, 1);
        word(a + 260, 4);
        word(b + 8, 2);
        run(StatsTick, None, {});
        for (unsigned part : {0, 3, 11, 17, 18})
            run(StatsBodyPartHit, None, {a, b, part});
        run(StatsBodyPartHit, None, {0, b, 11});
        expect(v.stats + 60, {1, 1, 1});
        expect(v.stats + 1368 + 108, {2});
        put(v.stats + 1368 + 260, {5, 10, 1});
        run(StatsKillMade, None, {a, b});
        expect(v.stats + 1368 + 260, {0, 5, 5});
        run(StatsKillMade, None, {a, b});
        expect(v.stats + 20, {2, 2});
        word(a + 260, -1);
        word(v.stats + 1360, 0);
        word(v.stats + 1356, 19);
        run(StatsKillMade, None, {a, b});
        assert(word_at(v.stats + 1356) == 0);
        run(StatsKillMade, None, {b, b});
        run(StatsKillMade, None, {0, b});
        put(v.stats + 32, {8, 4});
        put(v.stats + 276, {3.75f, 0, 0, 9, 12});
        run(StatsCalc, None, {});
        expect(v.stats + 40, {0.5f, 0.5f});
        expect(v.stats + 172, {0, 4, 0.5f});
        word(gameframe[index], 0);
        put(v.stats + 248, {6, 10});
        run(StatsCalc, None, {});
        expect(v.stats + 172, {33, 6, 0.75f});
        for (auto p : {a, b, c}) {
            std::memset(&ram[p], 0, 396);
            put(p + 200, {2.5f});
            word(p + 12, 88);
            run(StatsLifeReset, None, {p});
            assert(!word_at(p + 12));
            expect(p + 200, {2.5f});
        }
        word(gameframe[index], 37);
        word(medals[index], 47);
        word(medals[index] + 4, 48);
        word(medals[index] + 8, -1);
        run(StatsAddToLife, None, {b, 0});
        assert(word_at(b + 4) == 37 && ram[b + 395] == 1);
        word(v.params + 72, 7);
        run(StatsAddToLife, None, {a, 0});
        assert(!ram[a + 395]);
        word(c + 16, 21);
        run(StatsGetOverallLifestats, None, {d, a, b, c});
        assert(word_at(d + 4) == 74 && word_at(d + 16) == 21 && ram[d + 395] == 1);
        expect(d + 200, {25.5f});
        word(awards[index] + 36, 7);
        word(awards[index] + 40, 0);
        word(awards[index] + 44, -2);
        assert(run(StatsGetAward, Integer, {3, 2}) == -2);
        assert(!run(StatsGetAward, Integer, {3, 3}));
        assert(run(StatsGetNumAwards, Integer, {3}) == 2);
        assert(!run(StatsGetNumAwards, Integer, {4}));
    }
    void rules() {
        assert(!run(UnlockCombo, Integer, {}));
        assert(!run(UnlockCombo2, Integer, {}));
        assert(!run(gameModeDisplayRank, Integer, {}));
        word(v.params + 80, 32);
        for (unsigned id : {0, 2, 3, 17, 26}) {
            word(v.params + 68, id);
            word(challengedefs[index] + 64 * id + 48, a);
            word(a + 16, 0);
            assert(run(gameModeDisplayRank, Integer, {}) == (id != 0 && id != 17));
        }
#ifndef WITH_GENERATED_TABLE
        g_ps2RecompiledFunctionTable[(bossCheckParm[index] - 0x200000) / 4] =
            [](uint8_t *, R5900Context *ctx, PS2Runtime *) {
                ctx->r[2] = _mm_setzero_si128();
                ctx->pc = getRegU32(ctx, 31);
            };
#endif
        word(lvlevelnum[index], 5);
        auto info = lvinfo[index];
        word(info, index == 1 ? a : 1);
        if (index != 1) {
            word(cur_language[index], 0);
            word(languages[index], b);
            word(b + 4, a);
        }
        word(info + 4, 5);
        word(info + 8, 12);
        word(info + 24, 0);
        assert(run(lvGetTuneNum, Integer, {}) == 12);
        word(lvlevelnum[index], 9);
        assert(!run(lvGetTuneNum, Integer, {}));
        word(lvlevelnum[index], 5);
        word(v.params + 72, 6);
        uint32_t preset = gunpresets[index] + 80;
        for (unsigned i = 0; i < 5; i++)
            word(preset + i * 4, 10 + i);
        assert(run(lvGetGunComboNums, Integer, {}) == preset);
        assert(run(lvIsValidGunCombo, Integer, {14}));
        assert(!run(lvIsValidGunCombo, Integer, {9}));
        word(v.params + 72, 1);
        word(v.params + 68, 3);
        auto challenge = challengedefs[index] + 192;
        word(challenge + 24, -1);
        assert(run(lvGetGunComboNums, Integer, {}) == challenge + 28);
        word(v.params + 72, 7);
        cheats(64);
        assert(run(lvGetGunComboNums, Integer, {}) == temporary[index]);
        assert(word_at(temporary[index] + 16) == 11);
        cheats(128);
        assert(run(lvGetGunComboNums, Integer, {}) == gunpresets[index] + 340);
#ifdef WITH_GENERATED_TABLE
        cheats(0);
        word(v.params + 80, 0);
        word(v.params + 72, 1);
        assert(run(lvGetGunComboNums, Integer, {}) == temporary[index]);
#endif
    }
    void cheats(unsigned mask) {
        for (auto p : {allowedcheats[index], selectedcheats[index], unlockedcheats[index]})
            word(p, mask);
    }
    void effects() {
        if (index == 1)
            put(weather[index] + 24, {2, -4, 6});
        else {
            put(weather[index] + 48, {2, 4, 8, 1});
            for (unsigned i = 0; i < 2048; i++)
                word(g_SinTable[index] + 4 * i, bits((int(i % 19) - 5) * 0.125f));
        }
        put(c, {2, -1, 3});
        for (float x : {0.f, 2.5f, -7.25f}) {
            put(a, {x, 4, 8});
            run(weatherGetWindAtPosition, None, {a, 0, b});
            auto strength = run(weatherCalcWindStrengthInDir, Float, {a, 0, c});
            if (index == 1) {
                expect(b, {2, -4, 6});
                assert(strength == bits(6));
            } else
                assert(strength == bits(2 * std::bit_cast<float>(word_at(b)) +
                                        3 * std::bit_cast<float>(word_at(b + 8))));
        }
        word(a + 8, 1);
        word(a + 12, 19);
        word(s_MovingPropRoom[index], 41);
        assert(run(decalGetRoomFromProp, Integer, {a}) == 19);
        word(a + 8, 256);
        assert(run(decalGetRoomFromProp, Integer, {a}) == 41);
        word(seed[index], 123);
        word(seed[index] + 4, 0);
        word(seed[index] + 8, 0);
        for (unsigned paint : {0, 16}) {
            cheats(paint);
            for (unsigned t : {2, 3, 4, 5, 6, 7, 8, 10, 14, 18, 19}) {
                run(decalGetBulletTexScaleCol, None, {t, a, b, c});
                if (paint)
                    assert(word_at(a) == 10 || word_at(a) == 11);
                else
                    assert(word_at(c) == 0xffffff);
            }
        }
        assert(word_at(seed[index] + 8) == 33);
    }
    void bullets() {
        word(v.bullets, a);
        word(chrinfo[index], b);
        std::memset(&ram[a], 0, 3 * 276);
        uint32_t node = a + 276;
        word(node + 4, 2);
        word(node + 8, 0);
        word(b + 0x11c0, node);
        word(b + 0x11c0 + 76, node);
        word(node + 204, d);
        word(d + 20, 1);
        word(d + 44, 5);
        run(disconnect, None, {1, 0});
        assert(!word_at(b + 0x11c0) && !word_at(b + 0x11c0 + 76) && !word_at(d + 20) &&
               !word_at(d + 44));
        assert(word_at(a + 4) == 2 && !word_at(a + 552 + 8));
        word(node + 108, -1);
        run(disconnect, None, {1, 1});
        assert(word_at(v.head + 4) == UINT32_MAX && word_at(v.tail + 4) == UINT32_MAX);
#ifdef WITH_GENERATED_TABLE
        // Exercise both generated cleanup calls on detached guest objects.
        std::memset(&ram[c], 0, 1024);
        std::memset(&ram[d], 0, 128);
        word(node + 96, c);
        word(node + 112, d);
        run(disconnect, None, {1, 1});
        assert(!word_at(node + 96) && !word_at(node + 112));
        assert((word_at(c + 16) & 0x80000000) && word_at(d) == UINT32_MAX);
#endif
    }
    void world() {
        word(bgNumRooms[index], 2);
        word(levelrooms[index], a);
        put(a + 44 + 20, {0, 1, 2, 3, 4, 5});
        put(a + 88 + 20, {4, 0, 0, 5, 5, 5});
        put(b, {3, 0, 0, 3, 4, 5});
        assert(run(bgRoomBBIntersectionNumRooms, Integer, {b}) == 1);
        run(bgCalcRoomArray, None, {b}, {3, 3, 0, 4, 0, 5});
        assert(word_at(b) == 1 && !word_at(b + 4));
        word(currentplayer[index], a);
        word(a, 0);
        word(roomdata[index], c);
        word(roomdata[index] + 4, d);
        word(c + 24, 640);
        word(c + 32, 650);
        word(d + 24, -5);
        word(d + 32, 0);
        assert(!run(isroomvisible, Integer, {1}));
        assert(run(isRoomVisibleByAnyPlayer, Integer, {1}));
        assert(run(bgIsAnyRoomsVisibleByPlayer, Integer, {b, 1}));
        word(d + 32, -1);
        assert(!run(bgIsAnyRoomsVisibleByPlayer, Integer, {b, 1}));
        word(bgNumRooms[index], 0);
        assert(!run(bgRoomBBIntersectionNumRooms, Integer, {0}));
    }
    void vectors() {
        stats();
        rules();
        effects();
        bullets();
        world();
        std::printf("%s match_awards vectors=%u\n", v.name, calls);
    }
};
} // namespace
static int test_main(int argc, char **argv) {
    return runVectors<MatchAwards>(argc, argv);
}

int main(int argc, char **argv) {
    test_begin();
    const int status = test_main(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
