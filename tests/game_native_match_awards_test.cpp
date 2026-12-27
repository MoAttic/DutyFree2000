// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "native_vectors.h"
namespace {
constexpr uint32_t StatsTick[] = {0x00220BA8, 0x0021FE08, 0x00220B98};
constexpr uint32_t StatsLifeReset[] = {0x00224428, 0x00223658, 0x00224418};
constexpr uint32_t StatsGetAward[] = {0x00224B20, 0x00223D50, 0x00224B10};
constexpr uint32_t StatsGetNumAwards[] = {0x00224B60, 0x00223D90, 0x00224B50};
constexpr uint32_t gameModeDisplayRank[] = {0x0021CC30, 0x0021C088, 0x0021CC20};
constexpr uint32_t UnlockCombo[] = {0x0021CCC8, 0x0021C120, 0x0021CCB8};
constexpr uint32_t UnlockCombo2[] = {0x0021CCD0, 0x0021C128, 0x0021CCC0};
constexpr uint32_t lvGetTuneNum[] = {0x00225950, 0x00224AC0, 0x00225940};
constexpr uint32_t lvIsValidGunCombo[] = {0x00227960, 0x00226E00, 0x00227950};
constexpr uint32_t lvGetGunComboNums[] = {0x00227790, 0x00226C30, 0x00227780};
constexpr uint32_t decalGetRoomFromProp[] = {0x002A30C0, 0x0029FEA8, 0x002A3418};
constexpr uint32_t decalGetBulletTexScaleCol[] = {0x002A4758, 0x002A1348, 0x002A4AB0};
constexpr uint32_t isroomvisible[] = {0x00253F80, 0x00251490, 0x002542B0};
constexpr uint32_t isRoomVisibleByAnyPlayer[] = {0x00253FD0, 0x002514E0, 0x00254300};
constexpr uint32_t bgIsAnyRoomsVisibleByPlayer[] = {0x002541D8, 0x002516E8, 0x00254508};
constexpr uint32_t awards[] = {0x00333178, 0x00327F50, 0x003334F8};
constexpr uint32_t gameframe[] = {0x003AE598, 0x003A2768, 0x003C87E8};
constexpr uint32_t challengedefs[] = {0x0032DAE0, 0x00322858, 0x0032DE60};
constexpr uint32_t gunpresets[] = {0x003340F8, 0x00328EE0, 0x00334478};
constexpr uint32_t temporary[] = {0x01FBCC60, 0x01FB54A0, 0x01FB96E0};
constexpr uint32_t bossCheckParm[] = {0x002000C0, 0x002000D0, 0x002000C0};
constexpr uint32_t unlockedcheats[] = {0x003AE73C, 0x003A294C, 0x003C898C};
constexpr uint32_t selectedcheats[] = {0x003AE740, 0x003A2950, 0x003C8990};
constexpr uint32_t allowedcheats[] = {0x003AE744, 0x003A2954, 0x003C8994};
constexpr uint32_t s_MovingPropRoom[] = {0x003AFAFC, 0x003A4214, 0x003C9D64};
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
        for (auto p : {a, b, c}) {
            std::memset(&ram[p], 0, 396);
            put(p + 200, {2.5f});
            word(p + 12, 88);
            run(StatsLifeReset, None, {p});
            assert(!word_at(p + 12));
            expect(p + 200, {2.5f});
        }
        word(awards[index] + 36, 7);
        word(awards[index] + 40, 0);
        word(awards[index] + 44, -2);
        assert(run(StatsGetAward, Integer, {3, 2}) == -2);
        assert(!run(StatsGetAward, Integer, {3, 3}));
        assert(run(StatsGetNumAwards, Integer, {3}) == 2);
        assert(!run(StatsGetNumAwards, Integer, {4}));
    }
    void rules() {
        word(v.params + 72, 7);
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
    void world() {
        word(bgNumRooms[index], 2);
        word(levelrooms[index], a);
        put(a + 44 + 20, {0, 1, 2, 3, 4, 5});
        put(a + 88 + 20, {4, 0, 0, 5, 5, 5});
        put(b, {3, 0, 0, 3, 4, 5});
        word(b, 1);
        word(b + 4, 0);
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
    }
    void vectors() {
        stats();
        rules();
        effects();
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
