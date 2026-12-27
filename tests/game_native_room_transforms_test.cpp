// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "native_vectors.h"
namespace {
constexpr uint32_t bgTileSetPortalNums[] = {0x00254D08, 0x00252218, 0x00255038};
constexpr uint32_t bglightRestart[] = {0x0025A710, 0x00257E98, 0x0025AA40};
constexpr uint32_t bglightReset[] = {0x0025A718, 0x00257EA0, 0x0025AA48};
constexpr uint32_t bglightAdd[] = {0x0025A720, 0x00257EA8, 0x0025AA50};
constexpr uint32_t texinfoRelocate[] = {0x0025EB30, 0x0025BEE0, 0x0025EE60};
constexpr uint32_t calDoubleFillets[] = {0x00214A88, 0x002140A0, 0x00214A80};
constexpr uint32_t calDoubleFilletTrans[] = {0x00214B58, 0x00214170, 0x00214B50};
constexpr uint32_t textSelect[] = {0x00202270, 0x002022D0, 0x00202270};
constexpr uint32_t GetXOffset[] = {0x002022A8, 0x00202308, 0x002022A8};
constexpr uint32_t textWidth[] = {0x00202A38, 0x00202848, 0x00202A38};
constexpr uint32_t textHeight[] = {0x00202A60, 0x00202870, 0x00202A60};
constexpr uint32_t gameGetTeamName[] = {0x0021C948, 0x0021BE38, 0x0021C940};
constexpr uint32_t gameFormatBagTagTime[] = {0x0021CA10, 0x0021BEB0, 0x0021CA08};
constexpr uint32_t gameFormatTime[] = {0x0021CAB0, 0x0021BF38, 0x0021CAA0};
constexpr uint32_t bglights[] = {0x01FC5F18, 0x01FBE530, 0x01FC2998};
constexpr uint32_t numbglights[] = {0x003AEA88, 0x003A3100, 0x003C8CF0};
constexpr uint32_t fonts[] = {0x003198A8, 0x0030E0D0, 0x00319C28};
constexpr uint32_t curfont[] = {0x003AE28C, 0x003A2300, 0x003C84E0};
constexpr uint32_t ascii8to7[] = {0x00319920, 0, 0x00319CA0};
constexpr uint32_t textSize[] = {0x00202A88, 0x00202898, 0x00202A88};
constexpr uint32_t languages[] = {0x002F2C18, 0, 0x002F2F98};
constexpr uint32_t cur_language[] = {0x003ADB44, 0, 0x003C66C4};
constexpr uint32_t levelrooms[] = {0x003AEA30, 0x003A309C, 0x003C8C98};
constexpr uint32_t bgNumRooms[] = {0x003AEA54, 0x003A30C0, 0x003C8CBC};
struct RoomTransforms : NativeVectors {
    using NativeVectors::NativeVectors;
    static constexpr uint32_t a = 0x500000, b = 0x501000, c = 0x502000, d = 0x503000, e = 0x504000,
                              f = 0x505000, g = 0x506000, h = 0x507000;
    void scene() {
        word(levelrooms[index], h + 256);
        word(bgNumRooms[index], 1);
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
        word(c, 8);
        word(c + 12, 0);
        word(c + 16, 16);
        word(c + 28, 0x10000000);
        word(c + 32, -1);
        run(texinfoRelocate, None, {c, d});
        assert(word_at(c) == 8 && word_at(c + 16) == d + 16);
    }
    void animation() {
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
    void vectors() {
        scene();
        objects();
        animation();
        text();
        formats();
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
