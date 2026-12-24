// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "native_vectors.h"
namespace {
constexpr uint32_t propNeedsBoundsCalculating[] = {0x002684D8, 0x00265740, 0x00268808};
constexpr uint32_t propDoCollisionsCanNotPush[] = {0x002684F8, 0x00265760, 0x00268828};
constexpr uint32_t propDoCollisionsCanPush[] = {0x00268518, 0x00265780, 0x00268848};
constexpr uint32_t getPropViewportDrawFlags[] = {0x00268F00, 0x00266160, 0x00269230};
constexpr uint32_t doorActivate[] = {0x00269960, 0x00266BC0, 0x00269C90};
constexpr uint32_t doorLock[] = {0x0026C138, 0x00269218, 0x0026C468};
constexpr uint32_t doorUnlock[] = {0x0026C160, 0x00269240, 0x0026C490};
constexpr uint32_t doorOpen[] = {0x0026C180, 0x00269260, 0x0026C4B0};
constexpr uint32_t doorClose[] = {0x0026C1A8, 0x00269288, 0x0026C4D8};
constexpr uint32_t corpsePropTick[] = {0x0026ECB8, 0x0026BD98, 0x0026EFE8};
constexpr uint32_t specialEnd[] = {0x00277BE0, 0x00274BE0, 0x00277F08};
constexpr uint32_t scannerPropTick[] = {0x00279058, 0x00276058, 0x00279380};
constexpr uint32_t fanPropTick[] = {0x002790A0, 0x002760A0, 0x002793C8};
constexpr uint32_t fanshadowPropTick[] = {0x002790E0, 0x002760E0, 0x00279408};
constexpr uint32_t fanscifiPropTick[] = {0x00279120, 0x00276120, 0x00279448};
constexpr uint32_t fanChinesePropTick[] = {0x00279168, 0x00276168, 0x00279490};
constexpr uint32_t mallfan1PropTick[] = {0x002791B0, 0x002761B0, 0x002794D8};
constexpr uint32_t mallfan2PropTick[] = {0x002791F8, 0x002761F8, 0x00279520};
constexpr uint32_t polePropTick[] = {0x0027A4D8, 0x00277478, 0x0027A800};
constexpr uint32_t enemyAddToWeaponList[] = {0x002C7D78, 0x002C43C8, 0x002C80E0};
constexpr uint32_t enemyAddToBagList[] = {0x002C7DB0, 0x002C4400, 0x002C8118};
constexpr uint32_t enemyAddToHealthList[] = {0x002C7DE8, 0x002C4438, 0x002C8150};
constexpr uint32_t enemyAddToDropList[] = {0x002C7E20, 0x002C4470, 0x002C8188};
constexpr uint32_t enemyGetNumBases[] = {0x002C7ED0, 0x002C4520, 0x002C8238};
constexpr uint32_t enemyGetBase[] = {0x002C7ED8, 0x002C4528, 0x002C8240};
constexpr uint32_t enemyAddToEscortList[] = {0x002C7EF0, 0x002C4540, 0x002C8258};
constexpr uint32_t bgPortalDisable[] = {0x00257778, 0x00254C88, 0x00257AA8};
constexpr uint32_t bgPortalEnable[] = {0x00257798, 0x00254CA8, 0x00257AC8};
constexpr uint32_t aimmode_onchange[] = {0x0020F498, 0x0020F008, 0x0020F498};
constexpr uint32_t crouchmode_onchange[] = {0x0020F4C8, 0x0020F038, 0x0020F4C8};
constexpr uint32_t lookahead_onchange[] = {0x0020F4F8, 0x0020F068, 0x0020F4F8};
constexpr uint32_t invlook_onchange[] = {0x0020F528, 0x0020F098, 0x0020F528};
constexpr uint32_t autoaim_onchange[] = {0x0020F7F0, 0x0020F360, 0x0020F7F0};
constexpr uint32_t wpchange_onchange[] = {0x0020F820, 0x0020F390, 0x0020F820};
constexpr uint32_t vibration_onchange[] = {0x0020F838, 0x0020F3A8, 0x0020F838};
constexpr uint32_t padEnd[] = {0x002645A0, 0x00261808, 0x002648D0};
constexpr uint32_t soundSelectBuffer[] = {0x00204460, 0x00204200, 0x00204460};
constexpr uint32_t soundResetBuffer[] = {0x00204478, 0x00204218, 0x00204478};
constexpr uint32_t soundCreateBuffer[] = {0x002044A0, 0x00204240, 0x002044A0};
constexpr uint32_t soundSetChannel[] = {0x002048F8, 0x00204698, 0x002048F8};
constexpr uint32_t soundBatchAdd[] = {0x00204908, 0x002046A8, 0x00204908};
constexpr uint32_t soundBatchReset[] = {0x002049B8, 0x00204758, 0x002049B8};
constexpr uint32_t obRestart[] = {0x0025D188, 0x0025A538, 0x0025D4B8};
constexpr uint32_t obLoadSetClip[] = {0x0025EB28, 0x0025BED8, 0x0025EE58};
constexpr uint32_t obInstDelete[] = {0x00260A58, 0x0025DDF8, 0x00260D88};
constexpr uint32_t obInstSetOverrideStates[] = {0x00263FF0, 0x00261258, 0x00264320};
constexpr uint32_t mmGetTuneNum[] = {0x0024C870, 0x0024A248, 0x0024CBB0};
constexpr uint32_t debugitems[] = {0x00248578, 0x002460C0, 0x002488B8};
constexpr uint32_t mmAllocItem[] = {0x002489E0, 0x00246528, 0x00248D20};
constexpr uint32_t specialfxFreeSpawn[] = {0x002AE1C0, 0x002AAA28, 0x002AE518};
constexpr uint32_t zbtestRestart[] = {0x002A6608, 0x002A3518, 0x002A6960};
constexpr uint32_t zbtestEnd[] = {0x002A6790, 0x002A36A0, 0x002A6AE8};
constexpr uint32_t zbtestAdvanceAddPtr[] = {0x002A7008, 0x002A3F68, 0x002A7360};
constexpr uint32_t zbtestAdvanceTestPtr[] = {0x002A7030, 0x002A3F90, 0x002A7388};
constexpr uint32_t zbtestAdvanceDrawPtr[] = {0x002A7058, 0x002A3FB8, 0x002A73B0};
constexpr uint32_t proptable[] = {0x003590C0, 0x0034DEF0, 0x00359450};
constexpr uint32_t doors[] = {0x01FD0DA0, 0x01FC93C0, 0x01FCD820};
constexpr uint32_t levelspecials[] = {0x003AF970, 0x003A3FF8, 0x003C9BD8};
constexpr uint32_t updateframesf[] = {0x003AFC58, 0x003A4360, 0x003C9EC0};
constexpr uint32_t weaponspawn[] = {0x00382208, 0x003770A8, 0x00382608};
constexpr uint32_t bagspawn[] = {0x00382028, 0x00376EC8, 0x00382428};
constexpr uint32_t healthspawn[] = {0x00382320, 0x003771C0, 0x00382720};
constexpr uint32_t dropspawn[] = {0x003823E8, 0x00377288, 0x003827E8};
constexpr uint32_t numPickupWeapons[] = {0x003AFCD4, 0x003A43E4, 0x003C9F3C};
constexpr uint32_t numPickupBags[] = {0x003AFCD8, 0x003A43E8, 0x003C9F40};
constexpr uint32_t numPickupHealth[] = {0x003AFCDC, 0x003A43EC, 0x003C9F44};
constexpr uint32_t numPickupDrops[] = {0x003AFCE0, 0x003A43F0, 0x003C9F48};
constexpr uint32_t numBases[] = {0x003AFCE4, 0x003A43F4, 0x003C9F4C};
constexpr uint32_t bases[] = {0x00382488, 0x00377328, 0x00382888};
constexpr uint32_t escort[] = {0x00382010, 0x00376EB0, 0x00382410};
constexpr uint32_t numEscorts[] = {0x003AFCE8, 0x003A43F8, 0x003C9F50};
constexpr uint32_t levelportals[] = {0x003AEA34, 0x003A30A0, 0x003C8C9C};
constexpr uint32_t currentplayer[] = {0x003AFA24, 0x003A40A4, 0x003C9C8C};
constexpr uint32_t levelpads[] = {0x003AEADC, 0x003A3154, 0x003C8D44};
constexpr uint32_t levellinks[] = {0x003AEAE0, 0x003A3158, 0x003C8D48};
constexpr uint32_t soundbuffers[] = {0x01FB1790, 0x01FA9E90, 0x01FAE210};
constexpr uint32_t thissoundbuf[] = {0x003AE2E4, 0x003A2344, 0x003C8534};
constexpr uint32_t sound_core[] = {0x003AE2F4, 0x003A2354, 0x003C8544};
constexpr uint32_t sound_voice[] = {0x003AE2F8, 0x003A2358, 0x003C8548};
constexpr uint32_t soundbatch[] = {0x01FB19C0, 0x01FAA0C0, 0x01FAE440};
constexpr uint32_t soundbatchlen[] = {0x003AE2FC, 0x003A235C, 0x003C854C};
constexpr uint32_t num_instances[] = {0x003AEACC, 0x003A3144, 0x003C8D34};
constexpr uint32_t num_deleted_instances[] = {0x003AEAD0, 0x003A3148, 0x003C8D38};
constexpr uint32_t doclip[] = {0x003AEA94, 0x003A310C, 0x003C8CFC};
constexpr uint32_t disptunenums[] = {0x003566F8, 0x0034B510, 0x00356A90};
constexpr uint32_t gv_tune[] = {0x00356800, 0x0034B618, 0x00356B98};
constexpr uint32_t numfreeitems[] = {0x003B001C, 0x003A4714, 0x003CA224};
constexpr uint32_t freeitems[] = {0x003B0018, 0x003A4710, 0x003CA220};
constexpr uint32_t addptr[] = {0x003B0170, 0x003A4868, 0x003CA378};
constexpr uint32_t testptr[] = {0x003B0174, 0x003A486C, 0x003CA37C};
constexpr uint32_t drawptr[] = {0x003B0178, 0x003A4870, 0x003CA380};
constexpr uint32_t numzbvals[] = {0x01FEA0A0, 0x01FE2360, 0x01FE6B20};
constexpr uint32_t numglows[] = {0x003B017C, 0x003A4874, 0x003CA384};
constexpr uint32_t numflarefx[] = {0x003B0180, 0x003A4878, 0x003CA388};
constexpr uint32_t numtorches[] = {0x003B0184, 0x003A487C, 0x003CA38C};
constexpr uint32_t zbuffer[] = {0x003AFB04, 0x003A4220, 0x003C9D6C};
constexpr uint32_t zbval[] = {0x0036A590, 0x0035F610, 0x0036A920};
constexpr uint32_t restart[] = {0x003ADB4C, 0x003A2260, 0x003C66CC};
constexpr uint32_t lvnumplayers[] = {0x003AE764, 0x003A2A34, 0x003C89B4};
struct Environment : NativeVectors {
    using NativeVectors::NativeVectors;
    static constexpr unsigned p = 0x600000, q = p + 1024, r = q + 1024;
    void props() {
        word(proptable[index] + 2 * 28 + 24, 0x99);
        assert(run(propNeedsBoundsCalculating, Integer, {2}) == 1);
        assert(run(propDoCollisionsCanNotPush, Integer, {2}) == 16);
        assert(run(propDoCollisionsCanPush, Integer, {2}) == 8);
        for (unsigned n = 0; n <= 5; n++) {
            word(lvnumplayers[index], n);
            assert(run(getPropViewportDrawFlags, Integer, {}) ==
                   (n > 4 ? 0 : ((1 << n) - 1) << 24));
        }
        word(p + 28, 0x10);
        run(doorActivate, None, {p});
        assert(word_at(p + 28) == 17);
        word(doors[index] + 4, p);
        word(p + 352, q);
        run(doorLock, None, {1});
        assert(word_at(q + 20) == 1);
        run(doorOpen, None, {1});
        assert(word_at(q + 24) == 1);
        run(doorUnlock, None, {1});
        assert(!word_at(q + 20));
        run(doorClose, None, {1});
        assert(!word_at(q + 24));
        for (unsigned f : {0x80u, 0x181u}) {
            word(p + 16, f);
            run(corpsePropTick, None, {p});
            assert(word_at(p + 16) == (f ^ 1));
        }
        word(updateframesf[index], bits(2));
        auto tick = [&](const uint32_t *fn, unsigned offset, float start, float end) {
            word(p + offset, bits(start));
            run(fn, None, {p});
            assert(word_at(p + offset) == bits(end));
        };
        tick(scannerPropTick, 72, 359, 0);
        assert(word_at(p + 140) == 2);
        tick(fanPropTick, 76, 355, 5);
        tick(fanshadowPropTick, 76, 23, 33);
        tick(fanscifiPropTick, 72, 5, 0);
        tick(fanscifiPropTick, 72, 2, 357);
        tick(fanChinesePropTick, 76, 14, 360);
        tick(mallfan1PropTick, 88, 7, 359);
        tick(mallfan2PropTick, 88, 90, 70);
        tick(polePropTick, 76, 359, 2);
    }
    void actors() {
        auto add = [&](const uint32_t *fn, unsigned table, unsigned count, unsigned limit) {
            for (unsigned n : {limit - 1, limit}) {
                word(count, n);
                word(table + 8 * n, 0);
                word(table + 8 * n + 4, 0);
                run(fn, None, {p, 42});
                assert(word_at(count) == limit && word_at(table + 8 * n) == 42 &&
                       word_at(table + 8 * n + 4) == p);
            }
        };
        add(enemyAddToWeaponList, weaponspawn[index], numPickupWeapons[index], 35);
        add(enemyAddToBagList, bagspawn[index], numPickupBags[index], 6);
        add(enemyAddToHealthList, healthspawn[index], numPickupHealth[index], 25);
        add(enemyAddToDropList, dropspawn[index], numPickupDrops[index], 20);
        word(numBases[index], 3);
        word(bases[index] + 12, 0x80000001);
        assert(run(enemyGetNumBases, Integer, {}) == 3);
        assert(run(enemyGetBase, Integer, {1}) == -2147483647);
        word(numEscorts[index], 4);
        run(enemyAddToEscortList, None, {p});
        assert(word_at(escort[index] + 16) == p && word_at(numEscorts[index]) == 5);
        word(levelportals[index], q);
        word(q + 8, p);
        word(p + 20, 0x80000017);
        run(bgPortalDisable, None, {2});
        assert(word_at(p + 20) == 0x80010017);
        run(bgPortalEnable, None, {2});
        assert(word_at(p + 20) == 0x80000017);
    }
    void menu() {
        word(currentplayer[index], p);
        word(p + 24, q);
        auto flag = [&](const uint32_t *fn, unsigned mask, bool inverted = false) {
            for (unsigned value : {0u, 7u}) {
                bool on = (value != 0) != inverted;
                word(r, value);
                word(q, 0x8000abcd | (on ? 0 : mask << 16));
                run(fn, None, {r});
                assert(half(q + 2) == (0x8000 | (on ? mask : 0)) && half(q) == 0xabcd);
            }
        };
        flag(aimmode_onchange, 2, true);
        flag(crouchmode_onchange, 4, true);
        flag(lookahead_onchange, 8);
        flag(invlook_onchange, 1);
        flag(autoaim_onchange, 128);
        flag(vibration_onchange, 16);
        run(wpchange_onchange, None, {r});
        assert(word_at(q + 88) == 7);
    }
    void sound() {
        unsigned b = soundbuffers[index] + 32;
        run(soundSelectBuffer, None, {2});
        assert(word_at(thissoundbuf[index]) == b);
        auto before = runtime.guestCalls;
        run(soundCreateBuffer, None, {2, 123, 456});
#ifdef WITH_GENERATED_TABLE
        assert(runtime.guestCalls - before == 2);
#else
        assert(runtime.guestCalls - before == 1);
#endif
        assert(word_at(b) == 123 && word_at(b + 4) == 333 && word_at(b + 8) == 123 &&
               word_at(b + 12) == 333);
        word(b + 8, 200);
        word(b + 12, 0);
        run(soundResetBuffer, None, {2});
        assert(word_at(b + 8) == 123 && word_at(b + 12) == 333);
        run(soundSetChannel, None, {1, 17});
        assert(word_at(sound_core[index]) == 1 && word_at(sound_voice[index]) == 17);
        word(soundbatchlen[index], 199);
        unsigned last = soundbatch[index] + 199 * 8;
        run(soundBatchAdd, None, {0x1234, 0xabcd, 0xdeadbeef});
        assert(word_at(last) == 0xabcd1234 && word_at(last + 4) == 0xdeadbeef &&
               word_at(soundbatchlen[index]) == 200);
        run(soundBatchAdd, None, {1, 2, 3});
        assert(word_at(soundbatchlen[index]) == 200);
        run(soundBatchReset, None, {});
        assert(!word_at(soundbatchlen[index]));
    }
    void objects() {
        word(num_instances[index], 4);
        word(num_deleted_instances[index], 2);
        run(obRestart, None, {});
        assert(!word_at(num_instances[index]) && !word_at(num_deleted_instances[index]));
        run(obLoadSetClip, None, {9});
        assert(word_at(doclip[index]) == 9);
        for (auto offset : {0, 24, 28})
            word(p + offset, 7);
        run(obInstDelete, None, {p});
        assert(!word_at(p) && !word_at(p + 24) && !word_at(p + 28) &&
               word_at(num_deleted_instances[index]) == 1);
        run(obInstSetOverrideStates, None, {p, 3, 5, 7, 255});
        assert(word_at(p + 296) == 3 && word_at(p + 300) == 5 && word_at(p + 304) == 7 &&
               word_at(p + 308) == 255);
        word(gv_tune[index], 3);
        ram[disptunenums[index] + 3] = 201;
        assert(run(mmGetTuneNum, Integer, {}) == 201);
        word(numfreeitems[index], 1);
        word(freeitems[index], p);
        word(p + 4, 0);
        assert(run(debugitems, Integer, {}) == 1);
        assert(run(mmAllocItem, Integer, {}) == p);
        assert(!word_at(freeitems[index]) && !word_at(numfreeitems[index]) &&
               word_at(p) == UINT32_MAX);
        assert(run(mmAllocItem, Integer, {}) == 0);
        run(specialfxFreeSpawn, None, {0});
        word(p, 42);
        run(specialfxFreeSpawn, None, {p});
        assert(word_at(p) == UINT32_MAX);
    }
    void depth() {
        for (auto address : {levelspecials, levelpads, levellinks, zbuffer, zbval})
            word(address[index], p);
        word(zbval[index] + 4, q);
        word(zbval[index] + 8, r);
        for (unsigned keep : {1u, 0u}) {
            word(restart[index], keep);
            run(specialEnd, None, {});
            run(padEnd, None, {});
            run(zbtestEnd, None, {});
            for (auto address : {levelspecials, levelpads, levellinks, zbuffer, zbval})
                assert(word_at(address[index]) == keep * p);
            assert(word_at(zbval[index] + 4) == keep * q && word_at(zbval[index] + 8) == keep * r);
        }
        auto fill = [&] {
            for (auto address : {numglows, numflarefx, numtorches})
                word(address[index], 11);
        };
        auto cleared = [&] {
            for (auto address : {numglows, numflarefx, numtorches})
                assert(!word_at(address[index]));
        };
        fill();
        for (unsigned i = 0; i < 3; i++)
            word(numzbvals[index] + 4 * i, 8);
        run(zbtestRestart, None, {});
        cleared();
        assert(word_at(addptr[index]) == 2 && word_at(testptr[index]) == 2 &&
               !word_at(drawptr[index]));
        for (unsigned i = 0; i < 3; i++)
            assert(!word_at(numzbvals[index] + 4 * i));
        run(zbtestAdvanceAddPtr, None, {});
        run(zbtestAdvanceTestPtr, None, {});
        assert(!word_at(addptr[index]) && !word_at(testptr[index]));
        for (unsigned i = 0; i < 3; i++) {
            fill();
            word(numzbvals[index] + 4 * i, 17);
            run(zbtestAdvanceDrawPtr, None, {});
            cleared();
            assert(word_at(drawptr[index]) == (i + 1) % 3 && !word_at(numzbvals[index] + 4 * i));
        }
    }
    void vectors() {
        props();
        actors();
        menu();
        sound();
        objects();
        depth();
    }
};
} // namespace
static int test_main(int argc, char **argv) {
    return runVectors<Environment>(argc, argv);
}

int main(int argc, char **argv) {
    test_begin();
    const int status = test_main(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
