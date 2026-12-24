// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "native_vectors.h"
namespace {
constexpr uint32_t bgTileSetRoomNums[] = {0x00254BD0, 0x002520E0, 0x00254F00};
constexpr uint32_t bgTileSetTextureNums[] = {0x00254D88, 0x00252298, 0x002550B8};
constexpr uint32_t leveltextures[] = {0x003AEA2C, 0x003A3098, 0x003C8C94};
constexpr uint32_t roomseals[] = {0x01FC4828, 0x01FBCE40, 0x01FC12A8};
constexpr uint32_t proptable[] = {0x003590C0, 0x0034DEF0, 0x00359450};
constexpr uint32_t bgRoomGetLevel[] = {0x00256FA0, 0x002544B0, 0x002572D0};
constexpr uint32_t bgRoomBBIntersection[] = {0x00256FD0, 0x002544E0, 0x00257300};
constexpr uint32_t bgFloorBBIntersection[] = {0x002570D0, 0x002545E0, 0x00257400};
constexpr uint32_t bgFloorBBIntersectionXZ[] = {0x002571C8, 0x002546D8, 0x002574F8};
constexpr uint32_t bgWallBBIntersection[] = {0x002572B0, 0x002547C0, 0x002575E0};
constexpr uint32_t bgPortalBBIntersection[] = {0x002573B0, 0x002548C0, 0x002576E0};
constexpr uint32_t bgGetNeighbours[] = {0x00257520, 0x00254A30, 0x00257850};
constexpr uint32_t bgGetFloors[] = {0x002575F0, 0x00254B00, 0x00257920};
constexpr uint32_t bgGetWalls[] = {0x00257608, 0x00254B18, 0x00257938};
constexpr uint32_t bgGetGlass[] = {0x00257620, 0x00254B30, 0x00257950};
constexpr uint32_t bgGetVolume[] = {0x00257638, 0x00254B48, 0x00257968};
constexpr uint32_t moveFindFloorHeight[] = {0x0027C578, 0x00279540, 0x0027C8A0};
constexpr uint32_t anim_LoadMatrix[] = {0x00215700, 0x00214D48, 0x002156F8};
constexpr uint32_t anim_SetMatrixArray[] = {0x00215718, 0x00214D60, 0x00215710};
constexpr uint32_t anim_SetModelview[] = {0x00215720, 0x00214D68, 0x00215718};
constexpr uint32_t anim_PopModelview[] = {0x002157E8, 0x00214E30, 0x002157E0};
constexpr uint32_t anim_GetModelview[] = {0x00215800, 0x00214E48, 0x002157F8};
constexpr uint32_t curAnim[] = {0x00215820, 0x00214E68, 0x00215818};
constexpr uint32_t curAnimSlot1[] = {0x00215A10, 0x00214F00, 0x00215A08};
constexpr uint32_t curAnimSlot2[] = {0x00215A88, 0x00214F78, 0x00215A80};
constexpr uint32_t curAnimComplete[] = {0x00215B00, 0x00214FF0, 0x00215AF8};
constexpr uint32_t curAnimSpeed[] = {0x00215B20, 0x00215010, 0x00215B18};
constexpr uint32_t obRelocate[] = {0x0025E930, 0x0025BCE0, 0x0025EC60};
constexpr uint32_t partSetTextureOffset[] = {0x00260128, 0x0025D4D8, 0x00260458};
constexpr uint32_t obSetTexList[] = {0x00260220, 0x0025D5D0, 0x00260550};
constexpr uint32_t obInstResetOverride[] = {0x00260918, 0x0025DCB8, 0x00260C48};
constexpr uint32_t challengeGetSetupNum[] = {0x0021F048, 0x0021E3D8, 0x0021F038};
constexpr uint32_t challengeGetSetup[] = {0x0021F060, 0x0021E3F0, 0x0021F050};
constexpr uint32_t challengeGetScore[] = {0x0021F080, 0x0021E410, 0x0021F070};
constexpr uint32_t challengeGetScoreCondition[] = {0x0021F2B0, 0x0021E600, 0x0021F2A0};
constexpr uint32_t GetChallengeTimeLeft[] = {0x0021F318, 0x0021E668, 0x0021F308};
constexpr uint32_t cheatsReset[] = {0x00225680, 0x002248B0, 0x00225670};
constexpr uint32_t bgNumVolumes[] = {0x003AEA5C, 0x003A30C8, 0x003C8CC4};
constexpr uint32_t levelvolumes[] = {0x003AEA38, 0x003A30A4, 0x003C8CA0};
constexpr uint32_t lastfloorheight[] = {0x003AF9C4, 0x003A404C, 0x003C9C2C};
constexpr uint32_t animMTX[] = {0x01FB37B0, 0x01FABEB0, 0x01FB0230};
constexpr uint32_t animMTXarray[] = {0x003AFE7C, 0x003A4574, 0x003CA07C};
constexpr uint32_t animMTX_stackpos[] = {0x003AE538, 0x003A26D0, 0x003C8788};
constexpr uint32_t animMTX_offset[] = {0x003AE53C, 0x003A26D4, 0x003C878C};
constexpr uint32_t challengescore[] = {0x003AFF00, 0x003A4600, 0x003CA100};
constexpr uint32_t cheatdefs[] = {0x00333868, 0x00328640, 0x00333BE8};
constexpr uint32_t roomdata[] = {0x00357330, 0x0034C140, 0x003576C0};
constexpr uint32_t currentplayer[] = {0x003AFA24, 0x003A40A4, 0x003C9C8C};
constexpr uint32_t levelrooms[] = {0x003AEA30, 0x003A309C, 0x003C8C98};
constexpr uint32_t bgNumRooms[] = {0x003AEA54, 0x003A30C0, 0x003C8CBC};
constexpr uint32_t roombb[] = {0x003AEA24, 0x003A3090, 0x003C8C8C};
constexpr uint32_t portaldata[] = {0x003AEA20, 0x003A308C, 0x003C8C88};
constexpr uint32_t levelportals[] = {0x003AEA34, 0x003A30A0, 0x003C8C9C};
constexpr uint32_t bgNumPortals[] = {0x003AEA58, 0x003A30C4, 0x003C8CC0};
constexpr uint32_t challengedefs[] = {0x0032DAE0, 0x00322858, 0x0032DE60};
constexpr uint32_t gameframe[] = {0x003AE598, 0x003A2768, 0x003C87E8};
constexpr uint32_t unlockedcheats[] = {0x003AE73C, 0x003A294C, 0x003C898C};
constexpr uint32_t allowedcheats[] = {0x003AE744, 0x003A2954, 0x003C8994};
struct RoomQueries : NativeVectors {
    using NativeVectors::NativeVectors;
    static constexpr uint32_t a = 0x500000, b = 0x501000, c = 0x502000, d = 0x503000, e = 0x504000,
                              f = 0x505000, g = 0x506000, h = 0x507000;
    void spatial() {
        word(currentplayer[index], a);
        word(a, 1);
        word(roomdata[index] + 4, b);
        word(b + 20, -3);
        assert(run(bgRoomGetLevel, Integer, {1}) == -3);
        word(levelrooms[index], c);
        word(bgNumRooms[index], 2);
        word(roombb[index], d);
        word(c + 48, e);
        word(c + 52, f);
        word(c + 56, g);
        word(c + 60, h);
        assert(run(bgGetFloors, Integer, {1}) == f);
        assert(run(bgGetWalls, Integer, {1}) == g);
        assert(run(bgGetGlass, Integer, {1}) == h);
        put(a, {0, 0, 0, 2, 2, 2});
        put(c + 64, {2, 2, 2, 3, 3, 3});
        put(c + 108, {1, 1, 1, 2, 2, 2});
        put(d + 48, {0, 0, 0, 1, 1, 1, 3, 3, 3, 4, 4, 4});
        put(d + 96, {1, 1, 1, 2, 2, 2, 0, 0, 0, 1, 1, 1});
        assert(run(bgRoomBBIntersection, Integer, {a, b, 1}) == 1 && word_at(b) == 1);
        assert(run(bgRoomBBIntersection, Integer, {a, b, 3}) == 2 && word_at(b + 4) == 2);
        assert(run(bgFloorBBIntersection, Integer, {a, b, 2}) == 1 && word_at(b) == 2);
        assert(run(bgFloorBBIntersectionXZ, Integer, {a, b, 2}) == 2);
        assert(run(bgWallBBIntersection, Integer, {a, b, 2}) == 1 && word_at(b) == 2);
        word(portaldata[index], d);
        word(levelportals[index], f);
        word(bgNumPortals[index], 2);
        word(f + 4, g);
        word(f + 8, g + 32);
        word(g, 1);
        word(g + 4, 3);
        word(g + 32, 4);
        word(g + 36, 1);
        word(e, 3);
        word(e + 4, 1);
        word(e + 8, 1);
        word(e + 12, 2);
        assert(run(bgGetNeighbours, Integer, {1, b, 2}) == 1 && word_at(b) == 3);
        assert(run(bgGetNeighbours, Integer, {1, b, 3}) == 2 && word_at(b + 4) == 4);
        assert(run(bgPortalBBIntersection, Integer, {a, b, 3}) == 3 && word_at(b + 8) == 4);
        assert(run(bgPortalBBIntersection, Integer, {a, b, 1}) == 1 && word_at(b) == 1);
        word(bgNumVolumes[index], 2);
        word(levelvolumes[index], h);
        word(h + 44, 42);
        assert(run(bgGetVolume, Integer, {42}) == h + 44);
        assert(run(bgGetVolume, Integer, {43}) == 0);
    }
    void movement() {
        put(lastfloorheight[index] - 4, {-999});
        word(a, b);
        word(a + 4, c);
        word(a + 8, 0);
        word(b, 3);
        word(b + 4, 0x100002);
        put(b + 8, {0, 4, 0, 6, 4, 0, 0, 4, 6});
        word(c, 3);
        word(c + 4, 0);
        put(c + 8, {0, 1, 0, 6, 7, 0, 0, 1, 6});
        put(d, {1, 5, 1});
        assert(run(moveFindFloorHeight, Float, {a, 2, d, e}) == bits(4) && word_at(e) == b);
        assert(run(moveFindFloorHeight, Float, {a, 1, d, e}) == bits(2) && word_at(e) == c);
        put(d, {1, 4, 1});
        assert(run(moveFindFloorHeight, Float, {a, 2, d, 0}) == bits(2));
        put(d, {4, 5, 4});
        assert(run(moveFindFloorHeight, Float, {a, 2, d, e}) == bits(-999) && !word_at(e));
    }
    void animation() {
        word(animMTX_stackpos[index], 0);
        word(animMTX_offset[index], 0);
        put(a, {2, 0, 0, 0, 0, 3, 0, 0, 0, 0, 4, 0, 1, 2, 3, 1});
        put(a + 64, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 5, 6, 7, 1});
        run(anim_SetMatrixArray, None, {a});
        assert(word_at(animMTXarray[index]) == a);
        run(anim_SetModelview, None, {a, 0});
        run(anim_LoadMatrix, None, {1});
        assert(run(anim_GetModelview, Integer, {}) == animMTX[index] + 64);
        expect(animMTX[index] + 112, {11, 20, 31, 1});
        run(anim_SetModelview, None, {a + 64, 1});
        run(anim_SetModelview, None, {a, 3});
        assert(run(anim_GetModelview, Integer, {}) == animMTX[index] + 128);
        run(anim_PopModelview, None, {});
        assert(word_at(animMTX_stackpos[index]) == 1 && !word_at(animMTX_offset[index]));
        word(b + 32, c);
        word(b + 352, d);
        word(d + 8, 0);
        word(b + 344, 2);
        word(c + 96, 25);
        word(c + 160, 135);
        assert(run(curAnim, Integer, {b, 3}) == 1);
        assert(run(curAnimSlot1, Integer, {b, 113}) == 0);
        assert(run(curAnimSlot2, Integer, {b, 113}) == 1);
        word(c + 88, e);
        word(e + 12, 1);
        word(c + 96, 481);
        assert(run(curAnimSlot1, Integer, {b, 443}) == 1);
        word(b + 352, 0);
        assert(run(curAnim, Integer, {b, 113}) == 0);
        word(c + 152, 9);
        word(c + 216, 17);
        assert(run(curAnimComplete, Integer, {c}) == 17);
        word(c + 160, 0);
        assert(run(curAnimComplete, Integer, {c}) == 9);
        put(c + 140, {-1});
        run(curAnimSpeed, None, {c}, {-2.5f});
        expect(c + 140, {-2.5f});
    }
    void objects() {
        word(a, 2);
        for (unsigned i = 0; i < 40; ++i)
            word(a - 160 + 4 * i, i % 3 ? i : 0);
        run(obRelocate, None, {a, 100});
        assert(word_at(a - 160 + 8) == 102 && word_at(a - 4) == 0);
        std::memset(&ram[a - 160], 0, 160);
        ram[a - 160 + 3] = 1;
        ram[a - 160 + 4] = 255;
        ram[a - 80 + 3] = 255;
        ram[a - 80 + 4] = 255;
        word(a - 160 + 8, b);
        word(a - 80 + 12, b + 24);
        word(b, 3);
        word(b + 20, 0);
        word(b + 24, 5);
        word(b + 44, 0);
        word(b + 68, -1);
        run(partSetTextureOffset, None, {a, 0, 2});
        assert(word_at(b) == 5 && word_at(b + 24) == 9);
        run(obSetTexList, None, {a, d, 4});
        assert(word_at(a + 12) == d && word_at(b) == 9);
        std::memset(&ram[e + 296], 42, 32);
        run(obInstResetOverride, None, {e});
        assert(word_at(e + 296) == (index == 1 ? 0u : UINT32_MAX) && word_at(e + 324) == 0);
    }
    void challenges() {
        auto def = challengedefs[index] + 128;
        word(v.params + 68, 2);
        word(challengescore[index], -4);
        assert(run(challengeGetSetupNum, Integer, {2}) == def);
        assert(run(challengeGetSetup, Integer, {}) == def);
        assert(run(challengeGetScore, Integer, {}) == -4);
        word(def + 16, a);
        word(def + 20, 2);
        word(a, 0);
        word(a + 4, 1);
        word(a + 20, 8);
        word(a + 24, 0);
        word(a + 36, 50);
        word(gameframe[index], 55);
        assert(run(challengeGetScoreCondition, Integer, {2}) == a + 20);
        assert(run(GetChallengeTimeLeft, Integer, {}) == -5);
        word(def + 20, 0);
        assert(!run(challengeGetScoreCondition, Integer, {2}));
        assert(!run(GetChallengeTimeLeft, Integer, {}));
        word(unlockedcheats[index], 7);
        for (unsigned i = 0; i < 3; i++)
            word(cheatdefs[index] + 12 * i + 4, i + 1);
        word(v.params + 80, 0);
        word(v.params + 72, 7);
        run(cheatsReset, None, {});
        assert(word_at(allowedcheats[index]) == 5);
        word(v.params + 72, 1);
        run(cheatsReset, None, {});
        assert(word_at(allowedcheats[index]) == 6);
        word(v.params + 80, 32);
        run(cheatsReset, None, {});
        assert(!word_at(allowedcheats[index]));
    }
    void tiles() {
        word(c, d);
        word(c + 4, e);
        word(c + 12, f);
        word(c + 16, 1);
        word(c + 20, 1);
        word(c + 28, 1);
        word(c + 32, 6);
        word(c + 40, 3);
        word(c + 52, 21);
        word(d + 44, a);
        word(d + 60, h);
        word(e + 4, g);
        word(g, -1);
        word(g + 4, 1);
        word(f + 4, 2);
        word(h, g + 64);
        word(h + 4, 0);
        word(g + 68, 10);
        word(leveltextures[index], b);
        run(bgTileSetRoomNums, None, {c});
        assert(word_at(g) == UINT32_MAX && word_at(g + 4) == 7 && word_at(f + 4) == 8);
        assert(word_at(proptable[index] + 519 * 28 + 4) == a);
        assert((word_at(roomseals[index] + 12) & 65535) == 21);
        run(bgTileSetTextureNums, None, {c});
        assert(word_at(a + 12) == b && word_at(g + 68) == 13 && word_at(b) == 12);
    }
    void vectors() {
        spatial();
        movement();
        animation();
        objects();
        tiles();
        challenges();
        std::printf("%s room_queries vectors=%u\n", v.name, calls);
    }
};
} // namespace
static int test_main(int argc, char **argv) {
    return runVectors<RoomQueries>(argc, argv);
}

int main(int argc, char **argv) {
    test_begin();
    const int status = test_main(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
