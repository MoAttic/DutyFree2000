// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "native_vectors.h"
namespace {
constexpr uint32_t chrConfirmLastHitPart[] = {0x00285050, 0x00281FE8, 0x00285378};
constexpr uint32_t chrGetLastHitPart[] = {0x00285060, 0x00281FF8, 0x00285388};
constexpr uint32_t chrSetLastHitPart[] = {0x00285068, 0x00282000, 0x00285390};
constexpr uint32_t chrCountKills[] = {0x00288F68, 0x00285EE0, 0x00289290};
constexpr uint32_t chrCountLosses[] = {0x00289028, 0x00285FA0, 0x00289350};
constexpr uint32_t teamGetScore[] = {0x00289078, 0x00285FF0, 0x002893A0};
constexpr uint32_t chrGetScore[] = {0x00289160, 0x002860D8, 0x00289488};
constexpr uint32_t chrGetScale[] = {0x002891E0, 0x00286158, 0x00289508};
constexpr uint32_t chrGetChrHeadProp[] = {0x002886A0, 0x00285618, 0x002889C8};
constexpr uint32_t chrGetChrHeadPropUse[] = {0x00288460, 0x002853D8, 0x00288788};
constexpr uint32_t findlink[] = {0x002648E0, 0x00261B48, 0x00264C10};
constexpr uint32_t padGetLinkNum[] = {0x00264978, 0x00261BE0, 0x00264CA8};
constexpr uint32_t findpadslinked2pad[] = {0x00264A18, 0x00261C80, 0x00264D48};
constexpr uint32_t padvalid[] = {0x00264AC8, 0x00261D30, 0x00264DF8};
constexpr uint32_t counthallpads[] = {0x00264BE8, 0x00261E50, 0x00264F18};
constexpr uint32_t padFlagsToString[] = {0x00264C38, 0x00261EA0, 0x00264F68};
constexpr uint32_t padTogglePadFlag[] = {0x00264CD8, 0x00261F40, 0x00265008};
constexpr uint32_t linkEnable[] = {0x00264E48, 0x002620B0, 0x00265178};
constexpr uint32_t linkDisable[] = {0x00264E68, 0x002620D0, 0x00265198};
constexpr uint32_t findTwinPlugPad[] = {0x00264E90, 0x002620F8, 0x002651C0};
constexpr uint32_t padLinkTileSetPads[] = {0x00264FD0, 0x00262238, 0x00265300};
constexpr uint32_t enemyOnPad[] = {0x002C0E50, 0x002BD390, 0x002C11B8};
constexpr uint32_t enemyGetTargetPad[] = {0x002C1328, 0x002BD868, 0x002C1690};
constexpr uint32_t checkInFront[] = {0x002C6808, 0x002C2E58, 0x002C6B70};
constexpr uint32_t checkInFrontOfPad[] = {0x002C6980, 0x002C2FD0, 0x002C6CE8};
constexpr uint32_t checkInFrontOfDir[] = {0x002C6B00, 0x002C3150, 0x002C6E68};
constexpr uint32_t checkAimingFront[] = {0x002C6B50, 0x002C31A0, 0x002C6EB8};
constexpr uint32_t checkSide[] = {0x002C6CC8, 0x002C3318, 0x002C7030};
constexpr uint32_t propControlPanelActivated[] = {0x00266D58, 0x00263FC0, 0x00267088};
constexpr uint32_t propGetOriginalWalls[] = {0x00266E48, 0x002640B0, 0x00267178};
constexpr uint32_t propGetOriginalFloors[] = {0x00266E70, 0x002640D8, 0x002671A0};
constexpr uint32_t propGetName[] = {0x002671A0, 0x00264408, 0x002674D0};
constexpr uint32_t propSetOb[] = {0x002671C0, 0x00264428, 0x002674F0};
constexpr uint32_t propSetHandler[] = {0x002671E0, 0x00264448, 0x00267510};
constexpr uint32_t getPropType[] = {0x00267200, 0x00264468, 0x00267530};
constexpr uint32_t propNeedsWallsFloorsCalculating[] = {0x002684B8, 0x00265720, 0x002687E8};
constexpr uint32_t rtcFormatTime[] = {0x002B3C90, 0x002B0308, 0x002B3FF8};
constexpr uint32_t challengeIsBestScore[] = {0x0021F088, 0x0021E418, 0x0021F078};
constexpr uint32_t cheatsChrSelect[] = {0x002255A8, 0x002247D8, 0x00225598};
constexpr uint32_t cheatsArcade[] = {0x002255B0, 0x002247E0, 0x002255A0};
constexpr uint32_t cheatsStory[] = {0x00225610, 0x00224840, 0x00225600};
constexpr uint32_t padNumFromExtref[] = {0x00264E00, 0x00262068, 0x00265130};
constexpr uint32_t chrs[] = {0x003650E0, 0x00359F20, 0x00365470};
constexpr uint32_t levelpads[] = {0x003AEADC, 0x003A3154, 0x003C8D44};
constexpr uint32_t levellinks[] = {0x003AEAE0, 0x003A3158, 0x003C8D48};
constexpr uint32_t numpads[] = {0x003AEB38, 0x003A31B0, 0x003C8DA0};
constexpr uint32_t numlinks[] = {0x003AEB3C, 0x003A31B4, 0x003C8DA4};
constexpr uint32_t numactivehalllinks[] = {0x003B00A8, 0x003A47A0, 0x003CA2B0};
constexpr uint32_t bases[] = {0x00382488, 0x00377328, 0x00382888};
constexpr uint32_t currentbase[] = {0x003AFCF0, 0x003A4400, 0x003C9F58};
constexpr uint32_t controlPanelActivated[] = {0x003AEB50, 0x003A31C8, 0x003C8DB8};
constexpr uint32_t PropWallsFloors[] = {0x0035EBD8, 0x00353A08, 0x0035EF68};
constexpr uint32_t statsGetPlayer[] = {0x0021FFB8, 0x0021F218, 0x0021FFA8};
constexpr uint32_t lastHit[] = {0x003AFA2C, 0x003A40F8, 0x003C9C94};
constexpr uint32_t possibleHit[] = {0x003AFA30, 0x003A40FC, 0x003C9C98};
constexpr uint32_t scaleStride[] = {0x0000002C, 0x00000030, 0x0000002C};
constexpr uint32_t padOne[] = {0x003AEB18, 0x003A3190, 0x003C8D80};
constexpr uint32_t enemyForward[] = {0x003A9D30, 0x0039E770, 0x003C2880};
constexpr uint32_t enemyPi[] = {0x003AD980, 0x003A20D4, 0x003C6538};
constexpr uint32_t printString[] = {0x002E5838, 0x002E12D8, 0x002E5BB8};
constexpr uint32_t rtcBuffer[] = {0x003AFC30, 0x003A4338, 0x003C9E98};
constexpr uint32_t rtcFormat[] = {0x003A9A60, 0x0039E480, 0x003C25B0};
constexpr uint32_t rtcInvalid[] = {0x003AFC38, 0x003A4340, 0x003C9EA0};
constexpr uint32_t chrinfo[] = {0x003AFA28, 0x003A40A8, 0x003C9C90};
constexpr uint32_t proptable[] = {0x003590C0, 0x0034DEF0, 0x00359450};
constexpr uint32_t cheatdefs[] = {0x00333868, 0x00328640, 0x00333BE8};
constexpr uint32_t allowedcheats[] = {0x003AE744, 0x003A2954, 0x003C8994};
constexpr uint32_t selectedcheats[] = {0x003AE740, 0x003A2950, 0x003C8990};
constexpr uint32_t unlockedcheats[] = {0x003AE73C, 0x003A294C, 0x003C898C};
constexpr uint32_t challengedefs[] = {0x0032DAE0, 0x00322858, 0x0032DE60};
constexpr uint32_t challengescore[] = {0x003AFF00, 0x003A4600, 0x003CA100};
constexpr uint32_t guestPlayer[] = {0x1fbc168, 0x1fb4868, 0x1fb8be8};
struct CharactersPaths : NativeVectors {
    using NativeVectors::NativeVectors;
    static constexpr uint32_t actor = 0x500000, other = actor + 4624, pads = 0x504000,
                              links = 0x505000, out = 0x506000, enemy = 0x507000, target = 0x508000,
                              data = 0x509000;

    void dependencies() {
#ifndef WITH_GENERATED_TABLE
        g_ps2RecompiledFunctionTable[(statsGetPlayer[index] - 0x200000) / 4] =
            [](uint8_t *, R5900Context *c, PS2Runtime *) {
                for (unsigned i = 0; i < std::size(versions); ++i)
                    if (versions[i].gp == getRegU32(c, 28))
                        c->r[2] = _mm_cvtsi32_si128(guestPlayer[i]);
                c->pc = getRegU32(c, 31);
            };
        g_ps2RecompiledFunctionTable[(printString[index] - 0x200000) / 4] =
            [](uint8_t *mem, R5900Context *c, PS2Runtime *) {
                auto dest = reinterpret_cast<char *>(mem + getRegU32(c, 4));
                auto format = reinterpret_cast<char *>(mem + getRegU32(c, 5));
                if (*format == '%')
                    std::sprintf(dest, "%02x/%02x/%02x %02x:%02x:%02x", getRegU32(c, 6),
                                 getRegU32(c, 7), getRegU32(c, 8), getRegU32(c, 9),
                                 getRegU32(c, 10), getRegU32(c, 11));
                else
                    std::memmove(dest, format, std::strlen(format) + 1);
                c->pc = getRegU32(c, 31);
            };
        word(padOne[index], '1');
        word(padOne[index] + 8, '0');
        word(padOne[index] + 12, bits(100));
        word(rtcFormat[index], '%');
        std::memcpy(&ram[rtcInvalid[index]], "Invalid", 8);
#endif
    }

    void characters() {
        word(possibleHit[index], 7);
        run(chrSetLastHitPart, None, {uint32_t(-2)});
        assert(run(chrGetLastHitPart, Integer, {}) == -2);
        run(chrConfirmLastHitPart, None, {});
        assert(word_at(lastHit[index]) == 7);
        word(chrinfo[index], actor);
        word(v.players, 1);
        word(v.active, 1);
        word(v.params + 72, 3);
        word(v.params + 80, 16);
        word(actor + 24, 1);
        word(other + 24, 2);
        word(other, 1);
        word(actor + 32, 5 << 16);
        word(other + 32, 2);
        assert(run(chrCountLosses, Integer, {actor}) == 2);
        assert(run(chrCountKills, Integer, {actor}) == 3);
        assert(run(chrGetScore, Integer, {1}) == -3);
        assert(run(teamGetScore, Integer, {1}) == 3);
        word(v.params + 80, 0);
        assert(run(chrCountKills, Integer, {actor}) == 5);
        word(v.params + 72, 2);
        word(actor + 248, 9);
        assert(run(chrGetScore, Integer, {0}) == 9);
        assert(run(teamGetScore, Integer, {1}) == 9);
        word(v.params + 72, 0);
        assert(run(chrGetScore, Integer, {1}) == 0);
        word(chrs[index] + 3 * scaleStride[index] - 4, bits(1.25f));
        assert(run(chrGetScale, Float, {2}) == bits(1.25f));
        word(allowedcheats[index], 0);
        assert(run(chrGetChrHeadProp, Integer, {26, 40}) == 456);
        assert(run(chrGetChrHeadProp, Integer, {26, 50}) == -1);
        for (auto p : {allowedcheats, selectedcheats, unlockedcheats})
            word(p[index], 0x4000);
        assert(run(chrGetChrHeadProp, Integer, {72, 50}) == 496);
        for (unsigned i : {25, 39, 59, 65, 68, 73})
            assert(run(chrGetChrHeadPropUse, Integer, {i, 0}) == -1);
        assert(run(chrGetChrHeadPropUse, Integer, {60, 0}) == 488);
    }

    void navigation() {
        word(levelpads[index], pads);
        word(levellinks[index], links);
        word(numpads[index], 2);
        word(numlinks[index], 1);
        word(numactivehalllinks[index], 0);
        word(pads, 13);
        word(pads + 4, 0x21);
        word(pads + 8, 3);
        word(pads + 28, 17);
        word(pads + 32, 0x81);
        word(pads + 36, 4);
        put(pads + 40, {3, 0, 0});
        assert(run(padvalid, Integer, {0}) == 0);
        assert(run(padvalid, Integer, {pads}) == 1);
        assert(run(counthallpads, Integer, {3}) == 1);
        assert(run(padNumFromExtref, Integer, {17}) == 1);
        assert(run(padNumFromExtref, Integer, {0}) == -1);
        put(pads + 40, {3.5f, 0, 0});
        assert(run(findTwinPlugPad, Integer, {pads + 12, 128, 3}) == -1);
        put(pads + 40, {3, 0, 0});
        assert(run(findTwinPlugPad, Integer, {pads + 12, 128, 3}) == 1);
        run(padLinkTileSetPads, None, {});
        assert(word_at(numlinks[index]) == 2 && word_at(numactivehalllinks[index]) == 1);
        assert(word_at(links + 20) == 1 && word_at(links + 28) == 1);
        assert(run(findlink, Integer, {pads + 28, pads}) == links + 20);
        run(linkDisable, None, {1});
        assert(run(findlink, Integer, {pads, pads + 28}) == 0);
        assert(run(padGetLinkNum, Integer, {17, 13}) == 1);
        run(linkEnable, None, {1});
        assert(run(findpadslinked2pad, Integer, {1, out, 1}) == 1 && word_at(out) == 0);
        word(links + 20, 3);
        assert(run(findpadslinked2pad, Integer, {1, out, 2}) == 0);
        assert(run(findpadslinked2pad, Integer, {0, out, 2}) == 1 && word_at(out) == 1);
        word(links, 1);
        assert(run(findpadslinked2pad, Integer, {0, out, 1}) == 2);
        assert(word_at(out) == 0 && word_at(out + 4) == 0);
        run(padTogglePadFlag, None, {pads, 3});
        assert(word_at(pads + 4) == 0x220);
        run(padTogglePadFlag, None, {pads, 3});
        assert(word_at(pads + 4) == 0x223);
        assert(run(padFlagsToString, Integer, {5, 4, out}) == out);
        assert(!std::memcmp(&ram[out], "0101", 5));
    }

    void enemies() {
        word(v.active, 2);
        word(enemy + 352, actor);
        word(other + 684, 14);
        assert(run(enemyOnPad, Integer, {enemy, 14}) == 1);
        assert(run(enemyOnPad, Integer, {enemy, 17}) == 0);
        word(actor + 2788, target);
        word(target + 352, data);
        word(data + 36, 5);
        word(data + 680, 7);
        word(data + 100, 9);
        word(currentbase[index], 1);
        word(bases[index] + 8, 11);
        word(v.params + 72, 6);
        for (auto [kind, pad] : {std::pair{64, 5}, {8, 7}, {256, 9}, {1, 11}, {0, -1}}) {
            word(target + 8, kind);
            assert(run(enemyGetTargetPad, Integer, {enemy}) == pad);
        }
        word(actor + 484, 1);
        word(actor + 684, 15);
        word(v.params + 72, 1);
        assert(run(enemyGetTargetPad, Integer, {enemy}) == 15);
        put(enemyForward[index], {0, 0, 1});
        put(enemyForward[index] + 304, {1, 0, 0});
        put(enemyPi[index], {3.1415927f, 3.1415927f, 3.1415927f, 3.1415927f});
        put(target + 48, {3, 0, 4});
        assert(run(checkInFront, Integer, {enemy, target + 48}, {0.7f}) == 1);
        assert(run(checkInFrontOfPad, Integer, {0, target + 48}, {0.9f}) == 0);
        assert(run(checkAimingFront, Integer, {target, enemy}, {0.7f}) == 1);
        assert(run(checkSide, Integer, {enemy, target + 48}, {2}) == 1);
        put(enemy + 80, {180});
        assert(run(checkInFront, Integer, {enemy, target + 48}, {0}) == 0);
        assert(run(checkInFrontOfDir, Float, {target + 48, target + 48}, {24}) == bits(25));
        assert(run(checkInFrontOfDir, Float, {target + 48, target + 48}, {25}) == bits(-1));
    }

    void props() {
        word(controlPanelActivated[index], 13);
        assert(run(propControlPanelActivated, Integer, {}) == 13);
        for (unsigned i = 0; i < 4; ++i)
            word(PropWallsFloors[index] + 16 + i * 4, data + i * 16);
        run(propGetOriginalWalls, None, {1, out, out + 4});
        assert(word_at(out) == data && word_at(out + 4) == data + 16);
        run(propGetOriginalFloors, None, {1, out, out + 4});
        assert(word_at(out) == data + 32 && word_at(out + 4) == data + 48);
        run(propGetOriginalFloors, None, {1, out, out});
        assert(word_at(out) == data + 32);
        run(propGetOriginalWalls, None, {1, out, out});
        assert(word_at(out) == data + 16);
        auto row = proptable[index] + 56;
        word(row, 43);
        word(row + 8, out);
        word(row + 24, 7);
        assert(run(propGetName, Integer, {2}) == out);
        assert(run(getPropType, Integer, {2}) == 43);
        assert(run(propNeedsWallsFloorsCalculating, Integer, {2}) == 6);
        run(propSetOb, None, {2, data});
        assert(word_at(row + 4) == data);
        run(propSetHandler, None, {target, 2, out, data});
        assert(word_at(target + 384) == out && word_at(target + 392) == data);
    }

    void game() {
        word(rtcBuffer[index], out);
        assert(run(rtcFormatTime, Integer, {3661}) == out);
        assert(!std::memcmp(&ram[out], "00/00/00 01:01:01", 18));
        assert(run(rtcFormatTime, Integer, {UINT32_MAX}) == out);
        assert(!std::memcmp(&ram[out], "Invalid", 8));
        word(v.params + 68, 1);
        word(v.params + 80, 0x10002000);
        auto record = guestPlayer[index] + 1408;
        word(record, 0);
        assert(run(challengeIsBestScore, Integer, {}) == 1);
        word(record, 1);
        word(record + 4, 11);
        word(challengescore[index], 10);
        word(challengedefs[index] + 80, data);
        word(challengedefs[index] + 84, 1);
        word(data, 8);
        for (unsigned i = 0; i < 6; ++i) {
            word(data + 12, i);
            assert(run(challengeIsBestScore, Integer, {}) == (i < 2));
        }
        word(data + 12, 2);
        word(challengescore[index], 11);
        assert(run(challengeIsBestScore, Integer, {}) == 1);
        word(data + 12, 4);
        word(challengescore[index], 12);
        assert(run(challengeIsBestScore, Integer, {}) == 1);
        word(v.params + 80, 0x2000);
        assert(run(challengeIsBestScore, Integer, {}) == 0);
        word(unlockedcheats[index], 7);
        for (unsigned i = 0; i < 4; ++i)
            word(cheatdefs[index] + 12 * i + 4, i);
        assert(run(cheatsArcade, Integer, {}) == 4);
        assert(run(cheatsStory, Integer, {}) == 2);
        assert(run(cheatsChrSelect, Integer, {}) == 8199);
    }
    void vectors() {
        dependencies();
        characters();
        navigation();
        enemies();
        props();
        game();
        std::printf("%s characters_paths vectors=%u\n", v.name, calls);
    }
};
} // namespace
static int test_main(int argc, char **argv) {
    return runVectors<CharactersPaths>(argc, argv);
}

int main(int argc, char **argv) {
    test_begin();
    const int status = test_main(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
