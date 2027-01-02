// SPDX-License-Identifier: GPL-3.0-or-later
// The text of a made up guest in all three editions: the font files of a level, the glyph tables,
// the size of a text and the packets that draw it.
#include "dfs_check.h"
#include "guest_symbols.h"
#include "native_vectors.h"
#include <array>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
constexpr uint32_t kText = 0x500000, kLeft = 0x501000, kTop = 0x501004, kGlyphs = 0x510000,
                   kGlyphTable = 0x1000, kNames = 0x520000, kLoaded = 0x530000, kTags = 0x540000,
                   kPackets = 0x550000, kBuffer = 0x560000, kTextures = 0x561000,
                   kSelect = 0x570000;
constexpr uint32_t kFontBytes = 24, kGlyphBytes = 10;
constexpr uint32_t kColour = 0x11223344;
constexpr std::string_view kFiles[] = {"font07", "newsfont", "font09", "squarefont",
                                       "itckabelfont"};

std::vector<std::string> g_asked;

/** One entry of the draw list. */
struct Tag {
    uint32_t packet, quadwords;
    bool operator==(const Tag &) const = default;
};

/** The name that the guest gives a preload function, without its folder and its ending. */
std::string asked_name(const uint8_t *ram, R5900Context *ctx) {
    const std::string path(reinterpret_cast<const char *>(ram + getRegU32(ctx, 4)));
    const size_t from = path.rfind('/') + 1;
    return path.substr(from, path.rfind('.') - from);
}

struct TextVectors : NativeVectors {
    const GuestSymbols &at;

    explicit TextVectors(unsigned i) : NativeVectors(i), at(kGuestSymbols[i]) {
        const auto provide = [](uint32_t address, PS2Runtime::RecompiledFunction function) {
            g_ps2RecompiledFunctionTable[(address - g_ps2RecompiledFunctionTableBase) / 4] =
                function;
        };
        provide(at.preloadAddTexName, [](uint8_t *memory, R5900Context *ctx, PS2Runtime *) {
            g_asked.push_back(asked_name(memory, ctx));
            ctx->pc = getRegU32(ctx, 31);
        });
        // The record of a file follows from its first letters, with its texture at byte 20.
        provide(at.preloadGetTexName, [](uint8_t *memory, R5900Context *ctx, PS2Runtime *) {
            const std::string name = asked_name(memory, ctx);
            uint32_t file = 0;
            while (kFiles[file] != name) {
                ++file;
            }
            const uint32_t record = kLoaded + file * 32, texture = 20 + file;
            std::memcpy(memory + record + 20, &texture, sizeof texture);
            ctx->r[2] = _mm_cvtsi32_si128(static_cast<int32_t>(record));
            ctx->pc = getRegU32(ctx, 31);
        });
    }

    int64_t call(uint32_t GuestSymbols::*function, Return kind = None,
                 std::initializer_list<uint32_t> args = {}) {
        const uint32_t target[] = {kGuestSymbols[0].*function, kGuestSymbols[1].*function,
                                   kGuestSymbols[2].*function};
        return run(target, kind, args);
    }
    void say(std::string_view text) {
        std::copy(text.begin(), text.end(), ram.begin() + kText);
        ram[kText + text.size()] = 0;
    }
    /** Sets a glyph of a font: its place, its size or far corner, and its drop. */
    void glyph(uint32_t font, char letter, std::array<uint16_t, 4> box, int8_t drop = 0) {
        const uint32_t to =
            kGlyphs + font * kGlyphTable + static_cast<uint32_t>(letter - ' ') * kGlyphBytes;
        std::memcpy(&ram[to], box.data(), sizeof box);
        ram[to + 8] = static_cast<uint8_t>(drop);
    }
    void image(uint32_t texture, uint16_t width, uint16_t height) {
        const uint32_t to = kTextures + texture * 40;
        word(to, uint32_t{width} | uint32_t{height} << 16);
        word(to + 32, kSelect + texture * 128);
    }

    /** Writes the names of the font files where each edition keeps them. */
    void name_files() {
        constexpr uint32_t early[] = {0, 32, 72, 104, 144};
        for (uint32_t i = 0; i < std::size(kFiles); ++i) {
            const std::string path = "host0:textures/misc/" + std::string(kFiles[i]) + ".qpm";
            const uint32_t to = at.earlyUS ? at.fontPaths + early[i] : kNames + i * 64;
            std::memcpy(&ram[to], path.c_str(), path.size() + 1);
            if (!at.earlyUS) {
                word(at.s_font07 + i * 4, to);
            }
        }
    }

    /** Five fonts of which the first is in use, and an empty draw list. */
    void scene() {
        for (uint32_t i = 0; i < 5; ++i) {
            const uint32_t font = at.fonts + i * kFontBytes;
            const uint32_t fields[] = {kGlyphs + i * kGlyphTable, 0, 0, 16, 3, 20};
            std::memcpy(&ram[font], fields, sizeof fields);
        }
        word(at.curfont, at.fonts);
        ram[at.fontflags] = 0;
        glyph(0, 'A', {10, 20, 8, 11}, 2);
        glyph(0, ' ', {0, 0, 5, 1});
        glyph(0, '.', {30, 0, 3, 2}, 9);
        glyph(0, '1', {40, 0, 4, 11});
        glyph(0, '/', {50, 0, 6, 11});
        word(at.textureBuffer, kBuffer);
        word(kBuffer + 4, kTextures);
        for (uint32_t texture = 0; texture < 8; ++texture) {
            image(texture, 32, 24);
        }
        word(at.texnum_text_gfx + 4, 5);
        clear_list();
    }
    void clear_list() {
        word(at.gfxtag, kTags);
        word(at.curbufat, kPackets);
        word(at.zbmode, 0xffffffff);
        word(at.dlDitherMode, 1);
    }
    /** The draw list since it was cleared. Every entry is a tag that refers to its packet. */
    std::vector<Tag> list() {
        std::vector<Tag> out;
        for (uint32_t tag = kTags; tag < word_at(at.gfxtag); tag += 16) {
            CHECK(ram[tag + 3] == 0x30);
            out.push_back({word_at(tag + 4), half(tag)});
        }
        return out;
    }
    Tag select(uint32_t texture) const {
        return {kSelect + texture * 128, 8};
    }
    Tag dither(uint32_t matrix) const {
        return {at.dmvifpackets + matrix * 48, 3};
    }
    /** Adds the three entries of a rectangle whose packet is the given one since the clear. */
    void add_quad(std::vector<Tag> &out, uint32_t number) const {
        out.insert(out.end(),
                   {{at.texrect_begin, 2}, {kPackets + number * 80, 5}, {at.texrect_end, 1}});
    }
    /** Tells whether a packet draws from one corner to the other with these texels. */
    bool draws(uint32_t number, std::array<int, 4> screen, std::array<int, 4> texels,
               uint32_t colour = kColour) {
        const int down = at.screenHeight == 256 ? 30720 : 30976, right = 27648;
        const std::array<int, 20> want = {static_cast<int>(colour >> 24),
                                          static_cast<int>(colour >> 16 & 255),
                                          static_cast<int>(colour >> 8 & 255),
                                          static_cast<int>(colour & 255),
                                          texels[0] * 16 + 8,
                                          texels[1] * 16 + 8,
                                          0,
                                          0,
                                          screen[0] * 16 + right,
                                          screen[1] * 16 + down,
                                          -1,
                                          0,
                                          texels[2] * 16 + 8,
                                          texels[3] * 16 + 8,
                                          0,
                                          0,
                                          screen[2] * 16 + right,
                                          screen[3] * 16 + down,
                                          -1,
                                          0};
        return std::memcmp(want.data(), &ram[kPackets + number * 80], sizeof want) == 0;
    }
    /** How many rectangles were drawn since the list was cleared. */
    uint32_t quads() {
        return (word_at(at.curbufat) - kPackets) / 80;
    }
    void print(std::string_view text, uint32_t x, uint32_t y) {
        say(text);
        word(kLeft, x);
        word(kTop, y);
        clear_list();
        call(&GuestSymbols::textPrint, None, {kLeft, kTop, kText, kColour});
    }
    bool measures(std::string_view text, int64_t width, int64_t height) {
        say(text);
        call(&GuestSymbols::textSize, None, {kLeft, kTop, kText});
        return word_at(kLeft) == width && word_at(kTop) == height &&
               call(&GuestSymbols::textWidth, Integer, {kText}) == width &&
               call(&GuestSymbols::textHeight, Integer, {kText}) == height;
    }

    /** A level asks for its font files in the order of its edition and then uses their textures. */
    void a_level_loads_its_fonts() {
        scene();
        name_files();
        using Names = std::vector<std::string>;
        const Names late = {"font07", "newsfont", "squarefont", "font09", "itckabelfont"};
        const Names early = {"font07", "newsfont", "font09", "squarefont", "itckabelfont"};
        word(at.level, 1);
        g_asked.clear();
        call(&GuestSymbols::textPreload);
        CHECK(g_asked == (at.earlyUS ? early : late));
        word(at.level, 104);
        g_asked.clear();
        call(&GuestSymbols::textPreload);
        CHECK(g_asked.size() == (at.earlyUS ? 2 : 3));
        call(&GuestSymbols::textRestart);
        const auto texture = [&](uint32_t font) {
            return word_at(at.fonts + font * kFontBytes + 16);
        };
        CHECK(texture(0) == 3 && texture(1) == 20 && texture(2) == 21 && texture(4) == 3);
        CHECK(texture(3) == (at.earlyUS ? 3u : 23u));
        word(at.level, 1);
        ram[at.fontflags] = 7;
        call(&GuestSymbols::textRestart);
        CHECK(texture(0) == 22 && texture(3) == 23 && texture(4) == 24 && ram[at.fontflags] == 0);
        CHECK(word_at(at.curfont) == at.fonts + (at.earlyUS ? kFontBytes : 0));
        CHECK(at.earlyUS || word_at(at.fontcaps_texnum) == 23);
        // A program whose names are elsewhere stops.
        const uint32_t name = at.earlyUS ? at.fontPaths : kNames;
        ram[name] = 'x';
        bool stopped = false;
        try {
            call(&GuestSymbols::textPreload);
        } catch (const std::runtime_error &) {
            stopped = true;
        }
        CHECK(stopped);
        ram[name] = 'h';
    }

    /** The far corner of each glyph turns into a size once. */
    void the_glyphs_get_their_sizes_once() {
        scene();
        name_files();
        const uint32_t counts[] = {at.h09fontentries, at.h07fontentries, at.newsfontentries,
                                   at.squarefontentries, at.itckabelfontentries};
        for (uint32_t i = 0; i < 5; ++i) {
            word(counts[i], 2);
            glyph(i, '!', {10, 20, static_cast<uint16_t>(17 + i), 30});
            glyph(i, '"', {1, 1, 4, 4});
        }
        ram[at.textdone] = 0;
        for (int start = 0; start < 2; ++start) {
            call(&GuestSymbols::textReset);
            for (uint32_t i = 0; i < 5; ++i) {
                const uint32_t shown = kGlyphs + i * kGlyphTable + kGlyphBytes;
                CHECK(half(shown + 4) == 8 + i && half(shown + 6) == 11);
                CHECK(half(shown + 14) == 4); // the one behind the count stays
            }
        }
        call(&GuestSymbols::textEnd);
    }

    /** Lines, pictures, half size and the fixed pitch all count into the size of a text. */
    void a_text_has_a_size() {
        scene();
        CHECK(measures("", 0, 0));
        CHECK(measures("A", 7, 13) && measures("A\nAA", 15, 16 + 13));
        CHECK(measures("A`A", 15, 8 + 13) && measures("A^2", 8 + 32 - 1, 13));
        call(&GuestSymbols::textSize, None, {kLeft, kTop, 0});
        CHECK(word_at(kLeft) == 0 && word_at(kTop) == 0);
        ram[at.fontflags] = 2;
        CHECK(measures("A./1", 20 + 5 + 6 + 20 - 1, 13));
        ram[at.fontflags] = 1;
        CHECK(measures("AA", 7, 6) && measures("^2", 15, 6));
        ram[at.fontflags] = 0;
    }

    /** A letter is a rectangle of the font between the modes that text sets and puts back. */
    void a_text_is_drawn() {
        scene();
        print("A\nA", 100, 50);
        std::vector<Tag> want = {dither(2), {at.zbvifpackets, 4}, select(3), {at.texturekick, 6}};
        add_quad(want, 0);
        add_quad(want, 1);
        want.push_back(dither(1));
        CHECK(list() == want);
        CHECK(draws(0, {100, 52, 108, 63}, {10, 20, 18, 30}));
        CHECK(draws(1, {100, 68, 108, 79}, {10, 20, 18, 30}));
        CHECK(word_at(kLeft) == 108 && word_at(kTop) == 66);
        CHECK(word_at(at.zbmode) == 0 && word_at(at.dlDitherMode) == 1);

        print("^2 A", 10, 20);
        want = {dither(2), {at.zbvifpackets, 4}, select(3), {at.texturekick, 6},
                select(5), {at.texturekick, 6}};
        add_quad(want, 0);
        want.insert(want.end(), {select(3), {at.texturekick, 6}});
        add_quad(want, 1);
        want.push_back(dither(1));
        CHECK(list() == want);
        CHECK(draws(0, {10, 22, 42, 34}, {0, 0, 32, 24}, 0x7f7f7f7f));
        CHECK(draws(1, {47, 22, 55, 33}, {10, 20, 18, 30}));
        CHECK(word_at(kLeft) == 55);

        ram[at.fontflags] = 2;
        print("./1", 0, 0);
        CHECK(quads() == 3 && draws(1, {4, 0, 10, 11}, {50, 0, 56, 10}));
        CHECK(draws(2, {15, 0, 19, 11}, {40, 0, 44, 10}) && word_at(kLeft) == 31);
        ram[at.fontflags] = 0;
        print("A", 640, 0);
        CHECK(quads() == 0);
        print("A", 0, at.screenHeight);
        CHECK(quads() == 0);
        clear_list();
        call(&GuestSymbols::textPrint, None, {kLeft, kTop, 0, kColour});
        CHECK(list().empty());
    }

    /** An outline draws its text four times under it, and the button pictures only on top. */
    void an_outline_lies_under_the_text() {
        scene();
        say("A^2");
        call(&GuestSymbols::textOutline, None, {100, 50, kText, kColour, 0x01020304});
        CHECK(quads() == 6);
        const std::array<std::array<int, 2>, 4> around = {
            {{98, 50}, {100, 49}, {102, 50}, {100, 51}}};
        for (uint32_t i = 0; i < around.size(); ++i) {
            const auto [x, y] = around[i];
            CHECK(draws(i, {x, y + 2, x + 8, y + 13}, {10, 20, 18, 30}, 0x01020304));
        }
        CHECK(draws(4, {100, 52, 108, 63}, {10, 20, 18, 30}));
        CHECK(draws(5, {108, 52, 140, 64}, {0, 0, 32, 24}, 0x7f7f7f7f));
        CHECK(ram[at.fontflags] == 0 && word_at(at.dlDitherMode) == 1);
        CHECK(list().front() == dither(2) && list().back() == dither(1));
    }

    /** A byte above 127 is a letter with its accent over it, except in English and in the first
     *  American release. */
    void an_accent_stands_on_its_letter() {
        if (at.earlyUS) {
            return;
        }
        scene();
        ram[at.ascii8to7 + 0x41] = 'A';
        ram[at.asciicaps + 0x41] = 1;
        ram[at.ascii8to7 + 0x42] = 'A';
        ram[at.asciicaps + 0x42] = 6;
        ram[at.ascii8to7 + 0x43] = ' ';
        ram[at.asciicaps + 0x43] = 2;
        const uint8_t accents[] = {0, 6, 3, 0, 10, 6, 3, 'A'};
        std::copy(std::begin(accents), std::end(accents), ram.begin() + at.capsinfo);
        const uint8_t low[] = {40, 3, 8, '!'};
        std::copy(std::begin(low), std::end(low), ram.begin() + at.capsinfo + 5 * 4);
        word(at.fontcaps_texnum, 7);
        word(at.language, 1);
        print("\xc1", 100, 50);
        std::vector<Tag> want = {dither(2), {at.zbvifpackets, 4}, select(3), {at.texturekick, 6}};
        add_quad(want, 0);
        want.insert(want.end(), {select(7), {at.texturekick, 6}});
        add_quad(want, 1);
        want.insert(want.end(), {select(3), {at.texturekick, 6}, dither(1)});
        CHECK(list() == want);
        CHECK(draws(1, {101, 49, 107, 52}, {0, 77, 6, 80}) && word_at(kLeft) == 108);
        print("\xc2", 100, 50);
        CHECK(draws(1, {102, 52, 105, 60}, {40, 77, 43, 85}));
        // An accent alone is as wide as the letter that it names.
        print("\xc3", 100, 50);
        CHECK(quads() == 1 && word_at(kLeft) == 108 && measures("\xc3", 7, 13));
        word(at.language, 0);
        print("\xc1", 100, 50);
        CHECK(quads() == 1 && measures("\xc1", 7, 13));
    }

    void vectors() {
        a_level_loads_its_fonts();
        the_glyphs_get_their_sizes_once();
        a_text_has_a_size();
        a_text_is_drawn();
        an_outline_lies_under_the_text();
        an_accent_stands_on_its_letter();
    }
};
} // namespace

int main(int argc, char **argv) {
    test_begin();
    const int status = runVectors<TextVectors>(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
