// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "native_vectors.h"
namespace {
constexpr uint32_t StatsCalcMedals[] = {0x00221910, 0x00220B70, 0x00221900};
constexpr uint32_t bgVolumeTransform[] = {0x00254260, 0x00251770, 0x00254590};
constexpr uint32_t bgFloorTransform[] = {0x002542F0, 0x00251800, 0x00254620};
constexpr uint32_t bgWallTransform[] = {0x00254360, 0x00251870, 0x00254690};
constexpr uint32_t bgGlassTransform[] = {0x002543D0, 0x002518E0, 0x00254700};
constexpr uint32_t bgRoombbTransform[] = {0x00254440, 0x00251950, 0x00254770};
constexpr uint32_t bgPortalTransform[] = {0x00254610, 0x00251B20, 0x00254940};
constexpr uint32_t bgRoomInitBB[] = {0x00255D70, 0x00253280, 0x002560A0};
constexpr uint32_t bgPortalInitBB[] = {0x002560A0, 0x002535B0, 0x002563D0};
constexpr uint32_t bgTileSetPortalNums[] = {0x00254D08, 0x00252218, 0x00255038};
constexpr uint32_t bglightRestart[] = {0x0025A710, 0x00257E98, 0x0025AA40};
constexpr uint32_t bglightReset[] = {0x0025A718, 0x00257EA0, 0x0025AA48};
constexpr uint32_t bglightAdd[] = {0x0025A720, 0x00257EA8, 0x0025AA50};
constexpr uint32_t obCalcChunkBounds[] = {0x0025E4D8, 0x0025B888, 0x0025E808};
constexpr uint32_t texinfoRelocate[] = {0x0025EB30, 0x0025BEE0, 0x0025EE60};
constexpr uint32_t getKeyFrames[] = {0x00214C50, 0x00214268, 0x00214C48};
constexpr uint32_t calDoubleFillets[] = {0x00214A88, 0x002140A0, 0x00214A80};
constexpr uint32_t calDoubleFilletTrans[] = {0x00214B58, 0x00214170, 0x00214B50};
constexpr uint32_t textSelect[] = {0x00202270, 0x002022D0, 0x00202270};
constexpr uint32_t GetXOffset[] = {0x002022A8, 0x00202308, 0x002022A8};
constexpr uint32_t textWidth[] = {0x00202A38, 0x00202848, 0x00202A38};
constexpr uint32_t textHeight[] = {0x00202A60, 0x00202870, 0x00202A60};
constexpr uint32_t gameGetTeamName[] = {0x0021C948, 0x0021BE38, 0x0021C940};
constexpr uint32_t gameFormatBagTagTime[] = {0x0021CA10, 0x0021BEB0, 0x0021CA08};
constexpr uint32_t gameFormatTime[] = {0x0021CAB0, 0x0021BF38, 0x0021CAA0};
constexpr uint32_t tilerotang[] = {0x00357370, 0x0034C180, 0x00357700};
constexpr uint32_t roombb[] = {0x003AEA24, 0x003A3090, 0x003C8C8C};
constexpr uint32_t portaldata[] = {0x003AEA20, 0x003A308C, 0x003C8C88};
constexpr uint32_t levelportals[] = {0x003AEA34, 0x003A30A0, 0x003C8C9C};
constexpr uint32_t bgNumPortals[] = {0x003AEA58, 0x003A30C4, 0x003C8CC0};
constexpr uint32_t bglights[] = {0x01FC5F18, 0x01FBE530, 0x01FC2998};
constexpr uint32_t numbglights[] = {0x003AEA88, 0x003A3100, 0x003C8CF0};
constexpr uint32_t pAnimations[] = {0x0032AB60, 0x0031F8B0, 0x0032AEE0};
constexpr uint32_t fonts[] = {0x003198A8, 0x0030E0D0, 0x00319C28};
constexpr uint32_t curfont[] = {0x003AE28C, 0x003A2300, 0x003C84E0};
constexpr uint32_t ascii8to7[] = {0x00319920, 0, 0x00319CA0};
constexpr uint32_t textSize[] = {0x00202A88, 0x00202898, 0x00202A88};
constexpr uint32_t gameframe[] = {0x003AE598, 0x003A2768, 0x003C87E8};
constexpr uint32_t medals[] = {0x003331A8, 0x00327F80, 0x00333528};
constexpr uint32_t awards[] = {0x00333178, 0x00327F50, 0x003334F8};
constexpr uint32_t languages[] = {0x002F2C18, 0, 0x002F2F98};
constexpr uint32_t cur_language[] = {0x003ADB44, 0, 0x003C66C4};
constexpr uint32_t levelrooms[] = {0x003AEA30, 0x003A309C, 0x003C8C98};
constexpr uint32_t bgNumRooms[] = {0x003AEA54, 0x003A30C0, 0x003C8CBC};
constexpr uint32_t seed[] = {0x3afc70, 0x3a4378, 0x3c9ed8};
constexpr uint32_t frameSeconds[] = {0x3ac874, 0x3a0ff4, 0x3c53fc};
struct RoomTransforms : NativeVectors {
    using NativeVectors::NativeVectors;
    static constexpr uint32_t a = 0x500000, b = 0x501000, c = 0x502000, d = 0x503000, e = 0x504000,
                              f = 0x505000, g = 0x506000, h = 0x507000;
    void scene() {
        put(a, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 10, 20, 30, 1});
        put(b + 4, {10, 20, 30});
        word(b + 16, 1);
        put(tilerotang[index] + 4, {90});
        put(c + 8, {1, 2, 3, 4, 5, 6, 0, 300});
        run(bgVolumeTransform, None, {c, b, a});
        expect(c + 8, {11, 22, 33, 4, 5, 6, 0, 30});
        word(d, 2);
        put(d + 8, {1, 2, 3, -1, 4, 5});
        run(bgFloorTransform, None, {d, a});
        expect(d + 8, {11, 22, 33, 9, 24, 35});
        put(e + 4, {1, 2, 3, 7, -1, 4, 5, 9});
        run(bgWallTransform, None, {e, b, a});
        expect(e + 4, {11, 22, 33, 27, 9, 24, 35, 29});
        word(f + 12, 2);
        put(f + 56, {1, 2, 3});
        run(bgGlassTransform, None, {f, a});
        expect(f + 56, {11, 22, 33});
        for (unsigned r = 0; r <= 4; r++) {
            word(b + 16, r);
            put(c, {-1, -2, -3, 4, 5, 6});
            run(bgRoombbTransform, None, {c, b, a});
            if (r == 1)
                expect(c, {4, 18, 29, 13, 25, 34});
        }
        put(g + 8, {0, 1, 0});
        word(g + 20, 2);
        put(g + 24, {1, 2, 3, 4, 5, 6});
        run(bgPortalTransform, None, {g, a});
        expect(g + 24, {11, 22, 33, 14, 25, 36});
        word(levelportals[index], h);
        word(h + 4, g);
        word(bgNumPortals[index], 1);
        word(portaldata[index], h + 128);
        run(bgPortalInitBB, None, {});
        expect(h + 176, {11, 22, 33, 14, 25, 36});
        word(g + 20, 0);
        run(bgPortalInitBB, None, {});
        expect(h + 176, {FLT_MAX, FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX, -FLT_MAX});
        word(levelrooms[index], h + 256);
        word(bgNumRooms[index], 1);
        word(roombb[index], h + 512);
        word(h + 300 + 8, h + 32);
        word(h + 300 + 12, h + 40);
        word(h + 32, d);
        word(h + 40, e);
        run(bgRoomInitBB, None, {});
        expect(h + 560, {9, 22, 33, 11, 24, 35, 9, 22, 33, 11, 29, 35});
        word(b, h + 256);
        word(b + 16, 1);
        word(b + 36, 7);
        word(h + 304, c);
        word(c, 2);
        word(c + 4, 1);
        word(c + 8, 3);
        run(bgTileSetPortalNums, None, {b});
        assert(word_at(c + 4) == 8 && word_at(c + 8) == 10);
    }
    void objects() {
        word(numbglights[index], 5);
        run(bglightRestart, None, {});
        assert(word_at(numbglights[index]) == 5);
        run(bglightReset, None, {});
        assert(!word_at(numbglights[index]));
        word(a, b + 160);
        word(b + 160, 2);
        ram[b + 6] = 2;
        word(b + 16, c);
        ram[b + 86] = 1;
        word(b + 96, d);
        run(bglightAdd, None, {a});
        assert(word_at(bglights[index] + 4) == c + 152 && word_at(bglights[index] + 8) == d);
        word(numbglights[index], 299);
        run(bglightAdd, None, {a});
        assert(word_at(numbglights[index]) == 300);
        word(a, c);
        word(a + 4, d);
        word(b + 4, 1);
        word(b + 12, 1);
        word(c + 16, 1);
        word(c + 32, 0x8002);
        put(d + 12, {4, -2, 6, 8, 4, 1, -1, 2, 9});
        run(obCalcChunkBounds, None, {a, b, e});
        expect(e, {-1, -2, 1, 8, 4, 9});
        word(c + 16, 0x8000);
        run(obCalcChunkBounds, None, {a, b, e});
        expect(e, {1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f});
        word(c, 8);
        word(c + 12, 0);
        word(c + 16, 16);
        word(c + 28, 0x10000000);
        word(c + 32, -1);
        run(texinfoRelocate, None, {c, d});
        assert(word_at(c) == 8 && word_at(c + 16) == d + 16);
    }
    void animation() {
        word(pAnimations[index] + 8, a);
        word(a + 4, 4);
        put(a + 16, {3});
        word(a + 20, c);
        word(b, 2);
        for (unsigned i = 0; i < 4; i++)
            word(c + 4 * i, 60 * i);
        for (float frame : {0.f, 1.f, 1.25f, 3.f, -1.f}) {
            put(b + 4, {frame});
            run(getKeyFrames, None, {9, b, d, d + 4}, {7});
            if (frame == 1.25f)
                assert(word_at(d) == 1 && word_at(d + 4) == 2);
            else
                assert(word_at(d) == word_at(d + 4));
        }
        word(a, b + 160);
        word(a + 4, c);
        word(a + 88, d);
        word(d, e);
        word(b + 160, 2);
        word(b, 0x01000002);
        ram[b + 4] = 255;
        word(b + 80, 0xff000100);
        ram[b + 84] = 255;
        put(c + 64, {4, 3, 2, 1});
        put(c + 112, {10, 20, 30, 1});
        put(c, {9});
        run(calDoubleFilletTrans, None, {a, 0});
        expect(c + 48, {10, 20, 30});
        expect(c, {9});
        run(calDoubleFillets, None, {a, 0}, {0.25f});
        expect(c, {4, 3, 2, 1});
    }
    void text() {
        word(curfont[index], fonts[index] + 48);
        assert(run(textSelect, Integer, {1}) == 2);
        auto font = fonts[index] + 24;
        assert(word_at(curfont[index]) == font);
        word(font, b);
        word(font + 4, c);
        word(font + 8, d);
        word(font + 12, 15);
        word(a, 0x4241);
        word(c + 33 * 12 + 8, -2);
        word(c + 33 * 12 + 4, 1);
        word(c + 34 * 12, 2);
        word(d + 13 * 4, 5);
        assert(run(GetXOffset, Integer, {a}) == 3);
        ram[a + 1] = 10;
        assert(run(GetXOffset, Integer, {a}) == -2);
        if (ascii8to7[index]) {
            ram[a] = 129;
            ram[ascii8to7[index] + 1] = 65;
            assert(run(GetXOffset, Integer, {a}) == -2);
        }
        word(a, 65);
        word(b + 33 * 10 + 4, 8 + (11 << 16));
        ram[b + 33 * 10 + 8] = 0;
#ifndef WITH_GENERATED_TABLE
        g_ps2RecompiledFunctionTable[(textSize[index] - 0x200000) / 4] =
            [](uint8_t *mem, R5900Context *ctx, PS2Runtime *) {
                assert(getRegU32(ctx, 6) == a);
                uint32_t width = 5, height = 11;
                std::memcpy(mem + getRegU32(ctx, 4), &width, 4);
                std::memcpy(mem + getRegU32(ctx, 5), &height, 4);
                ctx->pc = getRegU32(ctx, 31);
            };
#endif
        assert(run(textWidth, Integer, {a}) == 5);
        assert(run(textHeight, Integer, {a}) == 11);
    }
    void formats() {
        if (languages[index]) {
            word(cur_language[index], 0);
            word(languages[index], 0x600000);
            for (unsigned i = 0; i < 1024; i++) {
                word(0x600000 + 4 * i, 0x610000 + 8 * i);
                ram[0x610000 + 8 * i] = 'A' + i % 26;
            }
        }
        word(v.params + 72, 4);
        assert(run(gameGetTeamName, Integer, {1}) != 0);
        assert(run(gameGetTeamName, Integer, {2}) != 0);
        auto empty = run(gameFormatTime, Integer, {0});
        assert(empty != 0 && run(gameFormatBagTagTime, Integer, {0}) == empty);
#ifdef WITH_GENERATED_TABLE
        word(v.params + 72, 0);
        run(gameGetTeamName, Integer, {1});
        for (unsigned ticks : {1u, 49u, 50u, 59u, 60u, 61u, 5444u, 30000000u, -61u}) {
            run(gameFormatTime, Integer, {ticks});
            run(gameFormatBagTagTime, Integer, {ticks});
        }
#endif
    }
    void stats() {
        word(v.players, 2);
        word(v.active, 2);
        word(v.params + 80, 0);
        word(v.params + 72, 6);
        run(StatsCalcMedals, None, {});
        word(v.params + 72, 2);
        word(seed[index], 12345);
        word(seed[index] + 4, 0);
        word(seed[index] + 8, 0);
#ifndef WITH_GENERATED_TABLE
        put(frameSeconds[index], {index == 2 ? 1.f / 50 : 1.f / 60});
        put(v.limit, {1e20f});
#endif
        for (unsigned i = 0; i < 4; i++) {
            auto row = v.stats + 1368 * i;
            std::memset(&ram[row], 0, 1368);
            put(row, {float(24 - i), 12, 7, 0, 0, 10, 5, 12, 45});
            put(row + 4 * 33, {5, 7});
            put(row + 4 * 38, {6, 9});
            put(row + 4 * 46, {float(2 + i), 4, 3, 0, 5, 0, 20, 0, 17});
            put(row + 4 * 66, {1, 32, 12});
            put(row + 276 + 20 * i + 12, {float(i + 1)});
            put(row + 936 + 24 * i + 16, {2});
        }
        word(gameframe[index], 0);
        run(StatsCalcMedals, None, {});
        expect(v.stats + 4 * 49, {.75f});
        assert(word_at(medals[index]) == UINT32_MAX && word_at(awards[index]));
        word(gameframe[index], 9000);
        run(StatsCalcMedals, None, {});
        assert(word_at(seed[index] + 8) > 0);
#ifdef WITH_GENERATED_TABLE
        constexpr uint32_t chrinfo[] = {0x3afa28, 0x3a40a8, 0x3c9c90};
        constexpr uint32_t ranks[] = {0x32c518, 0x321290, 0x32c898};
        constexpr uint32_t rankCount[] = {0x3ae5a0, 0x3a2770, 0x3c87f0};
        word(chrinfo[index], a);
        word(a + 4624 + 24, 3);
        word(rankCount[index], 2);
        word(ranks[index], e);
        word(ranks[index] + 4, f);
        word(e + 4, 2);
        word(f + 4, 3);
        put(v.stats + 1368 + 4 * 40, {12});
        for (unsigned mode : {0, 2, 5}) {
            word(v.params + 72, mode);
            word(v.players, 4);
            word(v.active, 0);
            run(StatsCalcMedals, None, {});
        }
#endif
        word(v.players, 1);
        word(v.active, 0);
        run(StatsCalcMedals, None, {});
        assert(word_at(medals[index] + 4) == UINT32_MAX);
    }
    void vectors() {
        scene();
        objects();
        animation();
        text();
        formats();
        stats();
        std::printf("%s room_transforms vectors=%u\n", v.name, calls);
    }
};
} // namespace
static int test_main(int argc, char **argv) {
    return runVectors<RoomTransforms>(argc, argv);
}

int main(int argc, char **argv) {
    test_begin();
    const int status = test_main(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
