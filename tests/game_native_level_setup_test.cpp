// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "native_vectors.h"

#include <strings.h>
constexpr uint32_t lvinfo[] = {0x00333920, 0x003286F8, 0x00333CA0};
constexpr uint32_t languages[] = {0x002F2C18, 0, 0x002F2F98};
constexpr uint32_t cur_language[] = {0x003ADB44, 0, 0x003C66C4};
constexpr uint32_t lvlevelnum[] = {0x003AE760, 0x003A2A30, 0x003C89B0};
constexpr uint32_t compareNames[] = {0x002E5AA8, 0x002E1548, 0x002E5E28};
constexpr uint32_t parseName[] = {0x002E46E0, 0x002E01B8, 0x002E4A60};
constexpr uint32_t usedpgroups[] = {0x01FE99C0, 0x01FE1FE0, 0x01FE6440};
constexpr uint32_t tsizes[] = {0x00377C80, 0x0036CC00, 0x00378080};
constexpr uint32_t thistexbuf[] = {0x003AFC88, 0x003A4390, 0x003C9EF0};
constexpr uint32_t setup_prison[] = {0x00333D28, 0x00328B00, 0x003340A8};
constexpr uint32_t setup_tileset[] = {0x00334278, 0x00329070, 0x003345F8};
constexpr uint32_t quaternionSlerp2[] = {0x002B4340, 0x002B09B8, 0x002B46A8};
constexpr uint32_t StatsReset[] = {0x00220A48, 0x0021FCA8, 0x00220A38};
constexpr uint32_t StatsResetStruct[] = {0x00220AC8, 0x0021FD28, 0x00220AB8};
constexpr uint32_t StatsRestart[] = {0x00220BA0, 0x0021FE00, 0x00220B90};
constexpr uint32_t StatsGetGun[] = {0x00223F78, 0x002231A8, 0x00223F68};
constexpr uint32_t StatsGetChar[] = {0x00224020, 0x00223250, 0x00224010};
constexpr uint32_t StatsSetGun[] = {0x00224110, 0x00223340, 0x00224100};
constexpr uint32_t StatsAddGun[] = {0x002241A8, 0x002233D8, 0x00224198};
constexpr uint32_t StatsSetChar[] = {0x00224250, 0x00223480, 0x00224240};
constexpr uint32_t StatsAddChar[] = {0x00224338, 0x00223568, 0x00224328};
constexpr uint32_t lvGetNumFromName[] = {0x002257E8, 0x00224A18, 0x002257D8};
constexpr uint32_t lvGetNameFromNum[] = {0x002258B8, 0x00224A80, 0x002258A8};
constexpr uint32_t lvGetSkyPropNum[] = {0x00225A70, 0x00224BA8, 0x00225A60};
constexpr uint32_t lvGetGlowTexNum[] = {0x00225B10, 0x00224C00, 0x00225B00};
constexpr uint32_t lvGetBgCol[] = {0x00225BB0, 0x00224C58, 0x00225BA0};
constexpr uint32_t lvGetARCADESetup[] = {0x002279B8, 0x00226E58, 0x002279A8};
constexpr uint32_t lvGetSTORYSetup[] = {0x00227AF0, 0x00226F90, 0x00227AE0};
constexpr uint32_t lvGetLevelSetup[] = {0x00227B90, 0x00227030, 0x00227B80};
constexpr uint32_t particleGetScale[] = {0x00296838, 0x002936A0, 0x00296B58};
constexpr uint32_t particleGetNum[] = {0x002968A0, 0x00293708, 0x00296BC0};
constexpr uint32_t particleSetViewmask[] = {0x00296E40, 0x00293C88, 0x00297160};
constexpr uint32_t particleUpdateRate[] = {0x00296E50, 0x00293C98, 0x00297170};
constexpr uint32_t getlastinusedlist[] = {0x00296BF0, 0x00293A28, 0x00296F10};
constexpr uint32_t GSBufferWidth[] = {0x002B7010, 0x002B3688, 0x002B7378};
constexpr uint32_t emGetNextPos[] = {0x002B6C20, 0x002B3298, 0x002B6F88};
struct LevelSetup : NativeVectors {
    using NativeVectors::NativeVectors;
    void vectors() {
#ifndef WITH_GENERATED_TABLE
        g_ps2RecompiledFunctionTable[(compareNames[index] - 0x200000) / 4] =
            [](uint8_t *mem, R5900Context *c, PS2Runtime *) {
                auto bytes = reinterpret_cast<char *>(mem);
                c->r[2] =
                    _mm_cvtsi32_si128(strcasecmp(bytes + getRegU32(c, 4), bytes + getRegU32(c, 5)));
                c->pc = getRegU32(c, 31);
            };
        g_ps2RecompiledFunctionTable[(parseName[index] - 0x200000) / 4] = [](uint8_t *mem,
                                                                             R5900Context *c,
                                                                             PS2Runtime *) {
            c->r[2] = _mm_cvtsi32_si128(std::atoi(reinterpret_cast<char *>(mem + getRegU32(c, 4))));
            c->pc = getRegU32(c, 31);
        };
#endif
        constexpr unsigned a = 0x100, b = 0x200, c = 0x300;
        put(a, {1, 0, 0, 0});
        put(b, {0.6f, 0.8f, 0, 0});
        put(sp - 96, {4, 5, 6, 7});
        run(quaternionSlerp2, None, {a, b, c}, {0});
        expect(c, {1, 0, 0, 0});
        run(quaternionSlerp2, None, {a, b, c}, {1});
        expect(c, {4, 5, 6, 7});
        run(quaternionSlerp2, None, {a, b, c}, {0.375f});
        assert(word_at(c + 4) != 0);
        expect(sp - 96, {-0.6f, -0.8f, 0, 0});
#ifdef WITH_GENERATED_TABLE
        assert(!std::memcmp(&ram[sp - 96], &reference[sp - 96], 16));
#endif
        run(quaternionSlerp2, None, {a, b, c}, {1});
        expect(c, {-0.6f, -0.8f, 0, 0});
        run(quaternionSlerp2, None, {a, a, c}, {0.25f});
        put(b, {-0.6f, 0.8f, 0, 0});
        run(quaternionSlerp2, None, {a, b, c}, {0.5f});

        word(v.players, 2);
        word(v.active, 1);
        word(v.params + 72, 0);
        word(v.params + 80, 0);
        word(v.limit - 4, bits(-92));
        std::memset(&ram[v.stats], 0x55, 1368 * 14);
        run(StatsResetStruct, None, {v.stats});
        expect(v.stats + 264, {-92});
        assert(word_at(v.stats + 1272) == 0x55555555);
        run(StatsReset, None, {});
        expect(v.stats + 1368 * 14 - 4, {-100});
        assert(word_at(v.stats + 1276) == 0x55555555);
        run(StatsSetGun, None, {4, 2, 32}, {1.5f});
        run(StatsAddGun, None, {4, 2, 32}, {2});
        assert(run(StatsGetGun, Float, {4, 2, 32}) == bits(3.5f));
        run(StatsSetChar, None, {5, 0, 2}, {-1});
        run(StatsAddChar, None, {5, 0, 2}, {0.75f});
        assert(run(StatsGetChar, Float, {5, 0, 2}) == bits(-0.25f));
        run(StatsSetGun, None, {0, 0, 33}, {2});
        run(StatsAddGun, None, {1, 3, 1}, {4});
        assert(!run(StatsGetGun, Float, {0, 0, 33}));
        run(StatsSetChar, None, {1, 0, 3}, {2});
        run(StatsAddChar, None, {1, 3, 0}, {3});
        assert(!run(StatsGetChar, Float, {1, 3, 0}));
        word(v.params + 72, 7);
        run(StatsSetChar, None, {1, 3, 3}, {8});
        assert(run(StatsGetChar, Float, {1, 3, 3}) == bits(8));
        run(StatsRestart, None, {});
        assert(!run(StatsGetGun, Float, {4, 2, 32}));

        auto lv = lvinfo[index];
        std::memset(&ram[lv], 0, 72);
        std::memcpy(&ram[a], "Alpha", 6);
        std::memcpy(&ram[b], "Bravo", 6);
        std::memcpy(&ram[c], "bRAVo", 6);
        if (languages[index]) {
            word(cur_language[index], 1);
            word(languages[index] + 4, 0x800);
            word(0x804, a);
            word(0x808, b);
            word(lv, 1);
            word(lv + 24, 2);
        } else {
            word(lv, a);
            word(lv + 24, b);
        }
        word(lv + 4, 8);
        word(lv + 28, 5);
        word(lv + 36, 42);
        word(lv + 40, 81);
        word(lv + 44, 0xface1234);
        word(lvlevelnum[index], 5);
        assert(run(lvGetNumFromName, Integer, {c}) == 5);
        std::memcpy(&ram[c], "47", 3);
        assert(run(lvGetNumFromName, Integer, {c}) == 47);
        assert(run(lvGetNameFromNum, Integer, {5}) == b);
        assert(run(lvGetSkyPropNum, Integer, {}) == 42);
        assert(run(lvGetGlowTexNum, Integer, {}) == 81);
        assert(run(lvGetBgCol, Integer, {}) == int32_t(0xface1234));
        word(lvlevelnum[index], 88);
        assert(!run(lvGetNameFromNum, Integer, {88}));
        assert(run(lvGetSkyPropNum, Integer, {}) == -1);
        assert(run(lvGetGlowTexNum, Integer, {}) == -1);
        assert(run(lvGetBgCol, Integer, {}) == int32_t(0xff000080));
        for (uint32_t level = 0; level <= 28; ++level) {
            auto arcade = run(lvGetARCADESetup, Integer, {level});
            auto story = run(lvGetSTORYSetup, Integer, {level});
            word(v.params + 72, 7);
            assert(run(lvGetLevelSetup, Integer, {level}) ==
                   (level == 1 ? setup_prison[index] : story));
            word(v.params + 72, 0);
            assert(run(lvGetLevelSetup, Integer, {level}) == arcade);
        }
        assert(run(lvGetARCADESetup, Integer, {100}) == setup_tileset[index]);
        assert(!run(lvGetSTORYSetup, Integer, {100}));
        assert(!run(lvGetLevelSetup, Integer, {101}));

        for (unsigned n : {0, 1, 2, 3, 4, 5}) {
            word(v.players, n);
            float scale = n == 2 ? 0.5f : n == 3 || n == 4 ? 0.25f : 1;
            assert(run(particleGetScale, Float, {}) == bits(scale));
            assert(run(particleGetNum, Integer, {7}) == std::nearbyint(7 * scale));
            run(particleUpdateRate, None, {a}, {-7.75f});
            assert(int32_t(word_at(a + 44)) == -8 * scale);
        }
        assert(run(particleGetNum, Integer, {INT32_MAX}) == 2147483520);
        run(particleUpdateRate, None, {0}, {4});
        run(particleSetViewmask, None, {0, 42});
        run(particleSetViewmask, None, {a, 42});
        assert(word_at(a + 48) == 42);
        word(usedpgroups[index] + 8, 0);
        assert(!run(getlastinusedlist, Integer, {2}));
        word(usedpgroups[index] + 8, a);
        word(a + 68, b);
        word(b + 68, c);
        word(c + 68, 0);
        assert(run(getlastinusedlist, Integer, {2}) == c);

        constexpr unsigned buf = 0x4000, page = buf + 8, tex = 0x2000;
        word(thistexbuf[index], buf);
        word(buf + 6668, 9);
        word(buf + 6672, 3);
        word(tex + 4, 64);
        assert(run(GSBufferWidth, Integer, {tex}) == 1);
        word(tex + 36, 1);
        assert(run(GSBufferWidth, Integer, {tex}) == 2);
        word(tex + 4, 192);
        assert(run(GSBufferWidth, Integer, {tex}) == 3);
        auto allocate = [&](unsigned palette) {
            return run(emGetNextPos, Integer, {tex, palette, 0});
        };
        assert(allocate(1) && word_at(tex + 24) == 352);
        assert(allocate(1) && word_at(tex + 24) == 356);
        word(page + 24, 8);
        assert(allocate(1) && word_at(tex + 24) == 320);
        word(tex, 13u << 16);
        word(tex + 4, 16);
        auto sizes = tsizes[index];
        std::memset(&ram[sizes], 0, 28 * 44);
        word(sizes + 44, 16);
        word(sizes + 48, 16);
        word(sizes + 52, 0x80000000);
        ram[sizes + 57] = 1;
        assert(allocate(0) && word_at(tex + 16) == 288);
        assert(allocate(0) && word_at(tex + 16) == 289);
        assert(word_at(page) == 0xc0000000 && word_at(page + 8) == sizes + 44);
        word(page, UINT32_MAX);
        word(page + 12, 8);
        assert(!allocate(0) && !allocate(1));
        word(tex + 36, 0);
        assert(allocate(0) && !word_at(tex + 16));
        word(sizes, 256);
        word(sizes + 4, 32);
        word(sizes + 8, UINT32_MAX);
        word(tex + 4, 128);
        word(page + 4, 0);
        assert(allocate(0) && word_at(page + 20) == sizes);
        std::printf("%s level_setup vectors=%u\n", v.name, calls);
    }
};

static int test_main(int argc, char **argv) {
    return runVectors<LevelSetup>(argc, argv);
}

int main(int argc, char **argv) {
    test_begin();
    const int status = test_main(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
