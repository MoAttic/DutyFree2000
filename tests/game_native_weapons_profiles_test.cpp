// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "native_vectors.h"
#include "sys/sys_controls.h"
namespace {
constexpr uint32_t chrMuzzleFlash[] = {0x0028E348, 0x0028B2B0, 0x0028E670};
constexpr uint32_t gunChrMuzzleOff[] = {0x002944F0, 0x00291358, 0x002947F8};
constexpr uint32_t gunShouldKeepWithNoAmmo[] = {0x00295050, 0x00291EB8, 0x00295358};
constexpr uint32_t gunCanDetonateMines[] = {0x00295088, 0x00291EF0, 0x00295390};
constexpr uint32_t gunLeftHandAble[] = {0x002950B8, 0x00291F20, 0x002953C0};
constexpr uint32_t gunRightHandAble[] = {0x002950C8, 0x00291F30, 0x002953D0};
constexpr uint32_t gunLeftHandActive[] = {0x002950F0, 0x00291F58, 0x002953F8};
constexpr uint32_t gunRightHandActive[] = {0x00295140, 0x00291FA8, 0x00295448};
constexpr uint32_t gunBothHandsActive[] = {0x00295190, 0x00291FF8, 0x00295498};
constexpr uint32_t gunDoesAutoAim[] = {0x00295238, 0x002920A0, 0x00295540};
constexpr uint32_t statsGet[] = {0x0021FFB0, 0x0021F210, 0x0021FFA0};
constexpr uint32_t settingsGet[] = {0x002201D8, 0x0021F438, 0x002201C8};
constexpr uint32_t settingsNew[] = {0x00220208, 0x0021F468, 0x002201F8};
constexpr uint32_t signonFileGetFree[] = {0x00220210, 0x0021F470, 0x00220200};
constexpr uint32_t signonGetFree[] = {0x00220240, 0x0021F4A0, 0x00220230};
constexpr uint32_t signonFileCount[] = {0x00220708, 0x0021F968, 0x002206F8};
constexpr uint32_t signonFileSize[] = {0x00220790, 0x0021F9F0, 0x00220780};
constexpr uint32_t signonCount[] = {0x00220890, 0x0021FAF0, 0x00220880};
constexpr uint32_t signonMemCount[] = {0x002208C8, 0x0021FB28, 0x002208B8};
constexpr uint32_t signonSet[] = {0x00220930, 0x0021FB90, 0x00220920};
constexpr uint32_t signonGet[] = {0x00220A30, 0x0021FC90, 0x00220A20};
constexpr uint32_t chrPlayable[] = {0x00224BB0, 0x00223DE0, 0x00224BA0};
constexpr uint32_t challengeModeAvail[] = {0x00225010, 0x00224240, 0x00225000};
constexpr uint32_t demoGetHeader[] = {0x00225788, 0x002249B8, 0x00225778};
constexpr uint32_t demoEnd[] = {0x002257D8, 0x00224A08, 0x002257C8};
constexpr uint32_t mcseqWindowClose[] = {0x00244A60, 0x00242938, 0x00244DA0};
constexpr uint32_t mcseqGetRequiredSpace[] = {0x00244A80, 0x00242958, 0x00244DC0};
constexpr uint32_t mcseqGetResult[] = {0x00244A88, 0x00242960, 0x00244DC8};
constexpr uint32_t mcseqController[] = {0x00244CF0, 0x00242BC8, 0x00245030};
constexpr uint32_t mcseqAddOption[] = {0x00244CF8, 0x00242BD0, 0x00245038};
constexpr uint32_t mcseqPollLoop[] = {0x00244D18, 0x00242BF0, 0x00245058};
constexpr uint32_t mcseqPollCount[] = {0x00244D48, 0x00242C20, 0x00245088};
constexpr uint32_t mcseqUnvalidateCards[] = {0x00244D50, 0x00242C28, 0x00245090};
constexpr uint32_t mcseqGetCurCard[] = {0x00244DA0, 0x00242C78, 0x002450E0};
constexpr uint32_t mcseqSetCurCard[] = {0x00244DA8, 0x00242C80, 0x002450E8};
constexpr uint32_t mcseqGetNumCards[] = {0x00244DE0, 0x00242CB8, 0x00245120};
constexpr uint32_t mcseqMake[] = {0x00244E18, 0x00242CF0, 0x00245158};
constexpr uint32_t mcardIconClusters[] = {0x00207A30, 0x002077D0, 0x00207A30};
constexpr uint32_t mcardCheckCards[] = {0x00208C18, 0x002089C0, 0x00208C18};
constexpr uint32_t mcardSelectCard[] = {0x00208C38, 0x002089E0, 0x00208C38};
constexpr uint32_t mcardFormat[] = {0x00208C48, 0x002089F0, 0x00208C48};
constexpr uint32_t mcardGetEntSpace[] = {0x00208C58, 0x00208A00, 0x00208C58};
constexpr uint32_t mcardGetResult[] = {0x00208EB0, 0x00208C58, 0x00208EB0};
constexpr uint32_t memcardFileSize[] = {0x00208EB8, 0x00208C60, 0x00208EB8};
constexpr uint32_t ilinkOKToTick[] = {0x002CDDD8, 0x002CA278, 0x002CE140};
constexpr uint32_t ilinkGetNumLocalPlayers[] = {0x002CDDE0, 0x002CA280, 0x002CE148};
constexpr uint32_t ilinkGetStartLocalPlayerNum[] = {0x002CDDF0, 0x002CA290, 0x002CE158};
constexpr uint32_t ilinkIsILinkGame[] = {0x002CDDF8, 0x002CA298, 0x002CE160};
constexpr uint32_t memdbRestart[] = {0x00201E98, 0x00201EE8, 0x00201E98};
constexpr uint32_t memdbTick[] = {0x00201F50, 0x00201FA0, 0x00201F50};
constexpr uint32_t memdbAlloc[] = {0x00201F78, 0x00201FC8, 0x00201F78};
constexpr uint32_t memdbPrintFree[] = {0x00201F98, 0x00201FE8, 0x00201F98};
constexpr uint32_t timerRestart[] = {0x002CDAF8, 0x002C9F98, 0x002CDE60};
constexpr uint32_t timerReset[] = {0x002CDB00, 0x002C9FA0, 0x002CDE68};
constexpr uint32_t timerRelease[] = {0x002CDD58, 0x002CA1F8, 0x002CE0C0};
constexpr uint32_t zoomboxInit[] = {0x0022EF10, 0x0022DFF0, 0x0022F230};
constexpr uint32_t zoomboxSet[] = {0x0022EF58, 0x0022E038, 0x0022F278};
constexpr uint32_t zoomboxTick[] = {0x0022EFD0, 0x0022E0B0, 0x0022F2F0};
constexpr uint32_t frontredReset[] = {0x0022FEF8, 0x0022EF70, 0x00230218};
constexpr uint32_t ipIsFisheyeOn[] = {0x002965F0, 0x00293458, 0x00296910};
constexpr uint32_t ipTick[] = {0x00296610, 0x00293478, 0x00296930};
constexpr uint32_t roomlightEnd[] = {0x002A7A38, 0x002A49A8, 0x002A7D90};
constexpr uint32_t roomlightGetRoomColourIntensity[] = {0x002A7CC8, 0x002A4C38, 0x002A8020};
constexpr uint32_t roomlightSet[] = {0x002A7FE8, 0x002A4F58, 0x002A8340};
constexpr uint32_t dlSetFixedRGBA[] = {0x002B7EA0, 0x002B4550, 0x002B8208};
constexpr uint32_t dlPushDmaTag[] = {0x002B9018, 0x002B56A8, 0x002B9380};
constexpr uint32_t dlPopDmaTag[] = {0x002B9028, 0x002B56B8, 0x002B9390};
constexpr uint32_t timeMake[] = {0x002B6630, 0x002B2CA8, 0x002B6998};
constexpr uint32_t timeTickRetrace[] = {0x002B6650, 0x002B2CC8, 0x002B69B8};
constexpr uint32_t curgamestatus[] = {0x003AFF04, 0x003A4604, 0x003CA104};
constexpr uint32_t signonarray[] = {0x003AE5C8, 0x003A2790, 0x003C8818};
constexpr uint32_t signoninfo[] = {0x0032E1C8, 0x00322F40, 0x0032E548};
constexpr uint32_t pcarray[] = {0x0031DF88, 0x00312CC8, 0x0031E308};
constexpr uint32_t unlock_playable_chrs[] = {0x003331D8, 0x00327FB0, 0x00333558};
constexpr uint32_t unlockedEx[] = {0x002251A8, 0x002243D8, 0x00225198};
constexpr uint32_t unlock_challengemode[] = {0x00333858, 0x00328630, 0x00333BD8};
constexpr uint32_t demoheader[] = {0x003AE748, 0x003A2958, 0x003C8998};
constexpr uint32_t gamestate[] = {0x003AE59C, 0x003A276C, 0x003C87EC};
constexpr uint32_t mcseq_windowopened[] = {0x003AFFB8, 0x003A46B0, 0x003CA1C0};
constexpr uint32_t useclusters[] = {0x003B0010, 0x003A4708, 0x003CA218};
constexpr uint32_t mcseq_result[] = {0x003AFFF8, 0x003A46F0, 0x003CA200};
constexpr uint32_t mcseq_controller[] = {0x003AFFDC, 0x003A46D4, 0x003CA1E4};
constexpr uint32_t mcseq_extra[] = {0x003AFFD8, 0x003A46D0, 0x003CA1E0};
constexpr uint32_t mcseq_pollcount[] = {0x003AFFCC, 0x003A46C4, 0x003CA1D4};
constexpr uint32_t mcseq_state[] = {0x003AE898, 0x003A2D08, 0x003C8B00};
constexpr uint32_t pollcounter[] = {0x003AFFD0, 0x003A46C8, 0x003CA1D8};
constexpr uint32_t mcseq_cards[] = {0x01FC3710, 0x01FBBDA0, 0x01FC0190};
constexpr uint32_t mcseq_flags[] = {0x003AE8B8, 0x003A2D14, 0x003C8B20};
constexpr uint32_t iconfilesize[] = {0x003AFE60, 0x003A4558, 0x003CA060};
constexpr uint32_t checkcards_cards_array[] = {0x003AFE38, 0x003A4530, 0x003CA038};
constexpr uint32_t checkcards_free_array[] = {0x003AFE3C, 0x003A4534, 0x003CA03C};
constexpr uint32_t checkcards_state_array[] = {0x003AFE40, 0x003A4538, 0x003CA040};
constexpr uint32_t mcardstate[] = {0x003AE3DC, 0x003A2444, 0x003C862C};
constexpr uint32_t mcardresult[] = {0x003AE3D8, 0x003A2440, 0x003C8628};
constexpr uint32_t port[] = {0x003AE3E0, 0x003A2448, 0x003C8630};
constexpr uint32_t cardSlot[] = {0x003AE3E4, 0x003A244C, 0x003C8634};
constexpr uint32_t getentspace_path[] = {0x003AFE44, 0x003A453C, 0x003CA044};
constexpr uint32_t getentspace_retval[] = {0x003AFE48, 0x003A4540, 0x003CA048};
constexpr uint32_t buflen[] = {0x003AE278, 0x003A22EC, 0x003C84CC};
constexpr uint32_t memdbbuffer[] = {0x003AE27C, 0x003A22F0, 0x003C84D0};
constexpr uint32_t dbuf[] = {0x01FAC5F0, 0x01FA4CF0, 0x01FA9070};
constexpr uint32_t curbuf[] = {0x003AFE0C, 0x003A450C, 0x003CA00C};
constexpr uint32_t lastbuf[] = {0x003AFE10, 0x003A4510, 0x003CA010};
constexpr uint32_t curbufat[] = {0x003AFE14, 0x003A4514, 0x003CA014};
constexpr uint32_t dballoc[] = {0x003AE280, 0x003A22F4, 0x003C84D4};
constexpr uint32_t printfree[] = {0x003AE274, 0x003A22E8, 0x003C84C8};
constexpr uint32_t numtimers[] = {0x003AFD90, 0x003A4498, 0x003C9FF8};
constexpr uint32_t timers[] = {0x00382638, 0x003774D8, 0x00382A38};
constexpr uint32_t zoomboxes[] = {0x00352E80, 0x00347C78, 0x00353218};
constexpr uint32_t levels[] = {0x00352FB0, 0x00347DA8, 0x00353348};
constexpr uint32_t numlevels[] = {0x003AFF1C, 0x003A4614, 0x003CA120};
constexpr uint32_t ipdefocus[] = {0x00369690, 0x0035E710, 0x00369A20};
constexpr uint32_t ipinvert[] = {0x003696A0, 0x0035E720, 0x00369A30};
constexpr uint32_t ipblur[] = {0x003696B0, 0x0035E730, 0x00369A40};
constexpr uint32_t ipfisheye[] = {0x003696C0, 0x0035E740, 0x00369A50};
constexpr uint32_t ipviewzb[] = {0x003696D0, 0x0035E750, 0x00369A60};
constexpr uint32_t roomlights[] = {0x003AFB1C, 0x003A4238, 0x003C9D84};
constexpr uint32_t roomlightinitial[] = {0x003AFB24, 0x003A4240, 0x003C9D8C};
constexpr uint32_t fixed_rgba[] = {0x003B01A4, 0x003A489C, 0x003CA3AC};
constexpr uint32_t gfxtag[] = {0x003ADB90, 0x003A22A8, 0x003C6710};
constexpr uint32_t pushgfxtag[] = {0x003AFCA0, 0x003A43B0, 0x003C9F08};
constexpr uint32_t framenum[] = {0x003AFC44, 0x003A434C, 0x003C9EAC};
constexpr uint32_t front[] = {0x003AE7F4, 0x003A2B14, 0x003C8A5C};
constexpr uint32_t restart[] = {0x003ADB4C, 0x003A2260, 0x003C66CC};
constexpr uint32_t guncombos[] = {0x003690F8, 0x0035E078, 0x00369488};
constexpr uint32_t currentplayer[] = {0x003AFA24, 0x003A40A4, 0x003C9C8C};
struct WeaponsProfiles : NativeVectors {
    using NativeVectors::NativeVectors;
    static constexpr uint32_t p = 0x500000, q = 0x510000, r = 0x520000, profiles = 0x600000;
    void hands() {
        word(p + 352, q);
        word(q + 268 + 64, r);
        word(r + 32, p);
        word(p + 292, 0xabcd0002);
        run(chrMuzzleFlash, None, {q + 268});
        assert(word_at(p + 292) == 0xabcd0003);
        run(gunChrMuzzleOff, None, {p, 0});
        assert(word_at(p + 292) == 0xabcd0003);
        run(gunChrMuzzleOff, None, {p, 1});
        assert(word_at(p + 292) == 0xabcd0000);
        assert(!run(gunCanDetonateMines, Integer, {p}));
        word(p + 4544 + 19 * 4, 1);
        assert(run(gunCanDetonateMines, Integer, {p}) == 1);
        assert(run(gunShouldKeepWithNoAmmo, Integer, {p, 19}) == 1);
        assert(!run(gunShouldKeepWithNoAmmo, Integer, {p, 18}));
        word(p + 260, 0);
        auto combo = guncombos[index];
        word(combo, 0);
        word(combo + 4, 0);
        word(combo + 8, 0);
        assert(run(gunLeftHandAble, Integer, {p}) == 1);
        assert(run(gunBothHandsActive, Integer, {p}) == 1);
        word(combo + (index == 1 ? 4 : 0), UINT32_MAX);
        assert(!run(gunLeftHandActive, Integer, {p}));
        assert(run(gunRightHandActive, Integer, {p}) == 1);
        word(p + 484, 1);
        word(v.params + 80, 0);
        assert(run(gunRightHandAble, Integer, {p}) == 1);
        word(v.params + 80, 0x800);
        assert(!run(gunRightHandAble, Integer, {p}));
        assert(!run(gunBothHandsActive, Integer, {p}));
        assert(run(gunDoesAutoAim, Integer, {0}) == 1);
        for (unsigned id : {6, 17, 18}) {
            word(p + 260, id);
            assert(run(gunDoesAutoAim, Integer, {p}) == (id == 18));
        }
    }
#ifndef WITH_GENERATED_TABLE
    /** A new guest profile holds 0xFD: inverted look and Auto Lookahead. A sign on leaves the look
     *  to the host, so it is inverted once, and takes Auto Lookahead from the setting. */
    void controlDefaults() {
        const auto flags = profiles + 2 * 2936 + 34;
        for (const bool lookahead : {false, true}) {
            g_auto_lookahead = lookahead;
            word(flags - 2, 0x00FD0000);
            run(signonSet, None, {0, 2});
            assert(half(flags) == (lookahead ? 0x00FC : 0x00F4));
        }
        g_auto_lookahead = false;
        word(flags - 2, 0x00FD0000);
        run(signonSet, None, {0, UINT32_MAX});
        assert(half(flags) == 0x00FD);
        run(signonSet, None, {0, 2});
    }
#endif
    void profilesAndDemo() {
        word(curgamestatus[index], p);
        assert(run(statsGet, Integer, {}) == p);
        word(signonarray[index], profiles);
        // Flags that a sign on keeps as they are, so the original code gives the same bytes.
        word(profiles + 2 * 2936 + 32, 0x00F40000);
        run(signonSet, None, {0, 2});
        assert(run(signonGet, Integer, {0}) == 2);
#ifndef WITH_GENERATED_TABLE
        controlDefaults();
#endif
        auto settings = profiles + 2 * 2936 + 128;
        assert(run(settingsGet, Integer, {}) == settings);
        word(settings, 42);
        run(settingsNew, None, {settings});
        assert(!word_at(settings));
        for (unsigned i = 0; i < 144; i++) {
            word(profiles + i * 2936, 65);
            word(signoninfo[index] + 8 * i, i % 2 ? 8 : 3);
        }
        assert(run(signonFileGetFree, Integer, {profiles}) == -1);
        assert(run(signonGetFree, Integer, {}) == -1);
        assert(run(signonFileCount, Integer, {profiles}) == 16);
        assert(run(signonCount, Integer, {}) == 144);
        word(profiles + 5 * 2936, 0);
        assert(run(signonMemCount, Integer, {}) == 2);
        assert(run(signonFileGetFree, Integer, {profiles}) == 5);
        assert(run(signonGetFree, Integer, {}) == 5);
        assert(run(signonFileSize, Integer, {}) == 0xb798);
#ifndef WITH_GENERATED_TABLE
        g_ps2RecompiledFunctionTable[(unlockedEx[index] - 0x200000) / 4] =
            [](uint8_t *mem, R5900Context *c, PS2Runtime *) {
                assert(!getRegU32(c, 5));
                c->r[2] = _mm_cvtsi32_si128(mem[getRegU32(c, 4)] == 1);
                c->pc = getRegU32(c, 31);
            };
#endif
        word(unlock_playable_chrs[index] + 16, 2);
        ram[pcarray[index] + 1] = 1;
        assert(run(chrPlayable, Integer, {1}) == 1);
        word(unlock_playable_chrs[index] + 16, 0);
        assert(!run(chrPlayable, Integer, {1}));
        word(unlock_challengemode[index], 1);
        assert(run(challengeModeAvail, Integer, {}) == 1);
        word(demoheader[index], r);
        assert(run(demoGetHeader, Integer, {}) == r);
        run(demoEnd, None, {});
        assert(word_at(gamestate[index]) == 5);
    }
    void cards() {
        word(front[index], p);
        word(p + 20, 4);
        word(mcseq_windowopened[index], 0xff01);
        run(mcseqWindowClose, None, {});
        run(mcseqWindowClose, None, {});
        assert(word_at(p + 20) == 3 && word_at(mcseq_windowopened[index]) == 0xff00);
        word(useclusters[index], 12);
        word(mcseq_result[index], UINT32_MAX);
        assert(run(mcseqGetRequiredSpace, Integer, {}) == 12);
        assert(run(mcseqGetResult, Integer, {}) == -1);
        word(mcseq_flags[index], 15);
        run(mcseqMake, None, {});
        assert(word_at(mcseq_flags[index]) == 9);
        run(mcseqController, None, {2});
        run(mcseqAddOption, None, {73});
        assert(word_at(mcseq_controller[index]) == 2 && word_at(mcseq_extra[index]) == 73);
        assert(run(mcseqGetCurCard, Integer, {}) == -1);
        run(mcseqPollLoop, None, {});
        assert(run(mcseqPollCount, Integer, {}) == 1);
        word(mcseq_cards[index] + 28, 4);
        word(mcseq_cards[index] + 4, UINT32_MAX);
        assert(run(mcseqGetNumCards, Integer, {}) == 1);
        run(mcseqSetCurCard, None, {7});
        assert(run(mcseqGetCurCard, Integer, {}) == 7);
        run(mcseqPollLoop, None, {});
        assert(word_at(pollcounter[index]) == (index == 2 ? 50u : 60u));
        assert(word_at(mcseq_state[index]) == 23 && !word_at(mcseq_pollcount[index]));
        run(mcseqUnvalidateCards, None, {});
        for (unsigned i = 0; i < 8; ++i)
            assert(word_at(mcseq_cards[index] + 4 * i) == 1);
        word(iconfilesize[index] + 4, 1025);
        assert(run(mcardIconClusters, Integer, {1}) == (index == 1 ? 7 : 3));
        word(mcardresult[index], UINT32_MAX);
        assert(run(mcardGetResult, Integer, {}) == -1);
        run(mcardCheckCards, None, {p, q, r});
        assert(word_at(mcardstate[index]) == 1 && word_at(checkcards_cards_array[index]) == p);
        assert(word_at(checkcards_free_array[index]) == q &&
               word_at(checkcards_state_array[index]) == r);
        run(mcardSelectCard, None, {1, 3});
        assert(word_at(port[index]) == 1 && word_at(cardSlot[index]) == 3);
        run(mcardFormat, None, {});
        assert(word_at(mcardstate[index]) == 6);
        run(mcardGetEntSpace, None, {q, p});
        assert(word_at(mcardstate[index]) == 8 && !word_at(mcardresult[index]));
        assert(word_at(getentspace_path[index]) == q && word_at(getentspace_retval[index]) == p);
        assert(run(memcardFileSize, Integer, {0x7fffffff}) == -2147483641LL);
    }

    void buffers() {
        word(v.players, 3);
        assert(run(ilinkOKToTick, Integer, {}) == 1);
        assert(run(ilinkGetNumLocalPlayers, Integer, {}) == 3);
        assert(!run(ilinkGetStartLocalPlayerNum, Integer, {}));
        assert(!run(ilinkIsILinkGame, Integer, {}));
        word(memdbbuffer[index], profiles);
        word(dballoc[index], 5);
        for (unsigned mode : {0, 1, 2}) {
            run(memdbRestart, None, {mode});
            auto base = mode ? profiles : dbuf[index];
            unsigned size = mode == 2 ? 0x200000 : mode ? 0x40000 : 10240;
            assert(word_at(buflen[index]) == size && word_at(curbuf[index]) == base);
            assert(run(memdbAlloc, Integer, {32}) == base);
            assert(word_at(curbufat[index]) == base + 32);
            run(memdbPrintFree, None, {});
            assert(word_at(printfree[index]) == 1);
            run(memdbTick, None, {});
            assert(!word_at(printfree[index]) && word_at(lastbuf[index]) == base);
            assert(word_at(curbufat[index]) == base + size);
        }
        assert(word_at(dballoc[index]) == 101);
        word(numtimers[index], 3);
        for (unsigned i = 0; i < 24; i++)
            ram[timers[index] + 48 + i] = i + 1;
        run(timerRelease, None, {0});
        assert(word_at(numtimers[index]) == 2);
        assert(!std::memcmp(&ram[timers[index]], &ram[timers[index] + 48], 24));
        run(timerRelease, None, {1});
        assert(word_at(numtimers[index]) == 1);
        run(timerRestart, None, {});
        assert(!word_at(numtimers[index]));
        word(numtimers[index], 2);
        run(timerReset, None, {});
        assert(!word_at(numtimers[index]));
    }
    void retrace() {
        // Observe both writes without sampling an advancing hardware counter.
        static unsigned writes;
        static uint32_t modePC, countPC;
        modePC = timeMake[index] + 16;
        countPC = timeMake[index] + 28;
        writes = 0;
        auto original = imports.mmio_write;
        imports.mmio_write = [](uint32_t address, int width, uint64_t value, R5900Context *ctx) {
            bool mode = writes++ % 2 == 0;
            assert(ctx->pc == (mode ? modePC : countPC));
            assert(width == 4 && address == (mode ? 0x10000810u : 0x10000800u));
            assert(value == (mode ? 131u : 0u));
        };
#ifdef WITH_GENERATED_TABLE
        constexpr unsigned perReset = 4;
#else
        constexpr unsigned perReset = 2;
#endif
        run(timeMake, None, {});
        assert(writes == perReset);
        modePC = timeTickRetrace[index] + 36;
        countPC = timeTickRetrace[index] + 44;
        word(framenum[index], 126);
        run(timeTickRetrace, None, {});
        assert(writes == perReset && word_at(framenum[index]) == 127);
        run(timeTickRetrace, None, {});
        assert(writes == 2 * perReset && word_at(framenum[index]) == 128);
        imports.mmio_write = original;
    }
    void visuals() {
        word(p, 10);
        word(p + 4, 4);
        word(p + 8, 111);
        word(p + 12, 54);
        unsigned z = zoomboxes[index] + 40;
        run(zoomboxInit, None, {1, p, 9});
        assert(word_at(z + 36) == 10 && word_at(z + 16) == 9);
        run(zoomboxTick, None, {1});
        assert(word_at(z + 20) == 55 && word_at(z + 28) == 10 && word_at(z + 36) == 9);
        run(zoomboxSet, None, {1, p, 5});
        assert(word_at(z + 28) == 102 && word_at(z + 32) == 51 && !word_at(z + 36));
        run(zoomboxTick, None, {1});
        assert(word_at(z + 28) == 101 && word_at(z + 32) == 50);
        word(levels[index], q);
        word(levels[index] + 8, q);
        word(levels[index] + 16, 0);
        run(frontredReset, None, {});
        assert(word_at(numlevels[index]) == 2);
        word(currentplayer[index], p);
        word(p, 2);
        for (auto a : {ipdefocus, ipinvert, ipblur, ipfisheye, ipviewzb})
            for (unsigned j = 0; j < 4; j++)
                word(a[index] + j * 4, 7);
        assert(run(ipIsFisheyeOn, Integer, {}) == 7);
        run(ipTick, None, {});
        for (auto a : {ipdefocus, ipinvert, ipblur, ipfisheye, ipviewzb})
            for (unsigned j = 0; j < 4; j++)
                assert(!word_at(a[index] + j * 4));
        word(roomlights[index], p);
        word(roomlightinitial[index], 0);
        assert(!run(roomlightGetRoomColourIntensity, Integer, {2, r, r + 4}));
        word(roomlightinitial[index], q);
        word(q + 44, 0x12345678);
        word(p + 80, 0xabcdef67);
        run(roomlightSet, None, {2, 4, 5, 6}, {-2.5f, 0.25f});
        assert(word_at(p + 56) == 4 && word_at(p + 60) == bits(-2.5f) &&
               word_at(p + 64) == bits(0.25f));
        assert(word_at(p + 72) == 5 && word_at(p + 76) == 6);
        assert(run(roomlightGetRoomColourIntensity, Integer, {2, r, r + 4}) == 1);
        assert(word_at(r) == 0x12345600 && word_at(r + 4) == 0x67);
        word(restart[index], 1);
        run(roomlightEnd, None, {});
        assert(word_at(roomlights[index]) == p);
        word(restart[index], 0);
        run(roomlightEnd, None, {});
        assert(!word_at(roomlights[index]));
        run(dlSetFixedRGBA, None, {0xdeadbeef});
        assert(word_at(fixed_rgba[index]) == 0xdeadbeef);
        word(gfxtag[index], p);
        word(q, 0x12fe3322);
        word(q + 4, r);
        run(dlPushDmaTag, None, {q});
        assert(word_at(gfxtag[index]) == q && word_at(pushgfxtag[index]) == p);
        run(dlPopDmaTag, None, {});
        assert(word_at(q) == 0x60fe0000 && !word_at(q + 4));
        assert(word_at(gfxtag[index]) == p && !word_at(pushgfxtag[index]));
    }
    void vectors() {
        hands();
        profilesAndDemo();
        cards();
        buffers();
        retrace();
        visuals();
        std::printf("%s weapons_profiles vectors=%u\n", v.name, calls);
    }
};
} // namespace
static int test_main(int argc, char **argv) {
    return runVectors<WeaponsProfiles>(argc, argv);
}

int main(int argc, char **argv) {
    test_begin();
    const int status = test_main(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
