// SPDX-License-Identifier: GPL-3.0-or-later
// The saves, the profiles and the unlocks of the game on made up records, in the three editions.
// The cards are images on the fake disk, so a save goes through the real card format and comes
// back.
#include "dfs_check.h"
#include "fakes/fake_disk.h"
#include "g_guest.h"
#include "g_public.h"
#include "g_signon_native.h"
#include "native_vectors.h"
#include "sys/sys_save.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <string>
#include <vector>
namespace {
namespace save = dfs::sys::save;

/** The made up guest memory of a test. */
constexpr uint32_t kList = 0x600000, kFile = 0x6a0000, kName = 0x500000, kTitle = 0x500100,
                   kLegend = 0x500200, kBuffer = 0x6c0000, kLoaded = 0x6d0000, kFront = 0x501000,
                   kPage = 0x501100, kBoxes = 0x501200, kSet = 0x501400, kIcons = 0x502000,
                   kLanguage = 0x503000, kWords = 0x504000, kPool = 0x700000, kLists = 0x502800;
constexpr uint32_t kProfileBytes = 2936, kStats = 132, kScores = 1400, kSolo = 8, kCoop = 20,
                   kLevelBytes = 36, kRuleBytes = 16;
/** The places in the records of the units. */
constexpr uint32_t kIconData = 0x20, kIconSizes = 0x28, kPressed = 292, kSequenceResult = 0x40,
                   kLine1 = 0xc, kWindowOpen = 0;
constexpr uint32_t kCircle = 0x20, kCross = 0x40, kTriangle = 0x10;
constexpr uint32_t kTextKeys = 480, kWordBytesEach = 8;

/** What the guest code of other units was asked. */
struct Asked {
    unsigned cheats = 0, pages = 0;
    std::vector<uint32_t> sounds;
    /** The height and the number of each row of the window, and its text. */
    std::vector<std::array<uint32_t, 3>> rows;
} g_asked;

/** Ends a made up guest function with a result. */
void answer(R5900Context *c, uint32_t value) {
    c->r[2] = _mm_cvtsi32_si128(static_cast<int32_t>(value));
    c->pc = getRegU32(c, 31);
}
uint32_t word_in(const uint8_t *ram, uint32_t address) {
    uint32_t value = 0;
    std::memcpy(&value, ram + address, sizeof value);
    return value;
}

struct Saves : NativeVectors {
    explicit Saves(unsigned i) : NativeVectors(i) {
        g_asked = {};
        attach(at().cheatsUpdate, [](uint8_t *, R5900Context *c, PS2Runtime *) {
            ++g_asked.cheats;
            answer(c, 0);
        });
        attach(at().soundStart, [](uint8_t *, R5900Context *c, PS2Runtime *) {
            g_asked.sounds.push_back(getRegU32(c, 4));
            answer(c, 0);
        });
        attach(at().mmfileMaxSize,
               [](uint8_t *, R5900Context *c, PS2Runtime *) { answer(c, 2048); });
        attach(at().stdMenuitemmake, [](uint8_t *mem, R5900Context *c, PS2Runtime *) {
            const uint32_t item = getRegU32(c, 6);
            g_asked.rows.push_back({word_in(mem, getRegU32(c, 5)) >> 16,
                                    word_in(mem, item + 8) & 0xffff, word_in(mem, item)});
            answer(c, 0);
        });
        word(at().local_count, 1);
        word(at().max_slots, 1);
        word(at().max_slots + 4, 1);
        texts();
    }

    /** The addresses of the edition under test. */
    const GuestSymbols &at() const {
        assert(game_promote_select(v.name));
        return *game_symbols();
    }
    bool early() const {
        return index == 1;
    }
    void attach(uint32_t address, game_native_fn function) {
        g_ps2RecompiledFunctionTable[(address - g_ps2RecompiledFunctionTableBase) / 4] = function;
    }
    /** Runs a function of the units by its name. */
    int32_t call(const char *name, std::initializer_list<uint32_t> args = {}) {
        assert(game_promote_select(v.name));
        std::array<uint32_t, std::size(versions)> address{};
        address.fill(game_symbol_address(name));
        assert(address[0]);
        return static_cast<int32_t>(run(address.data(), Integer, args));
    }
    void put_string(uint32_t address, const std::string &text) {
        std::memcpy(&ram[address], text.c_str(), text.size() + 1);
    }
    std::string string_at(uint32_t address) const {
        return reinterpret_cast<const char *>(&ram[address]);
    }

    /** Names each text of the language by its number, or the English texts of the first release. */
    void texts() {
        if (!early()) {
            word(at().languages, kLanguage);
            for (uint32_t key = 0; key < kTextKeys; ++key) {
                word(kLanguage + 4 * key, kWords + kWordBytesEach * key);
                put_string(kWords + kWordBytesEach * key, "t" + std::to_string(key));
            }
            return;
        }
        put_string(at().mcseq_slotname, "MEMORY CARD slot ???");
        put_string(at().cardText, "format %s ?");
        for (uint32_t i = 0; i < 14; ++i) {
            put_string(at().mcseqMessages[i], "plain");
        }
        put_string(at().mcseqMessages[2], "raw %s");
        put_string(at().mcseqMessages[11], "%s has no %d");
    }

    // ---- Profiles ---------------------------------------------------------

    uint32_t profile(uint32_t i) const {
        return kList + i * kProfileBytes;
    }
    uint32_t info(uint32_t i) const {
        return at().signoninfo + i * 8;
    }
    int32_t add(const char *name) {
        put_string(kName, name);
        return call("signonNew", {kName});
    }

    /** The list at boot, and what a new profile holds. */
    void new_profiles() {
        word(at().mem_eternal_at, kList);
        word(at().mem_eternal_at + 4, kList + 0x80000);
        word(at().mem_eternal_at + 8, 0x80000);
        ram[kList] = 1;
        call("signonMake");
        CHECK(word_at(at().signonarray) == kList && call("signonCount") == 0);
        CHECK(call("signonGet", {3}) == -1 && call("statsGet") == 0);
        CHECK(add("Ann") == 0 && add("Bob") == 1 && add("Cleo") == 2);
        CHECK(call("signonCount") == 3 && call("signonGetFree") == 3);
        CHECK(word_at(info(1)) == UINT32_MAX && word_at(info(1) + 4) == 0);
        CHECK(half(profile(1) + 32) == 0 && half(profile(1) + 34) == 0xfd);
        constexpr std::array<uint32_t, 23> wanted = {
            2, 8, 64, 16, 1, 4096, 16384, 4, 8192, 32768, 1, 0, 3, 2, 1, 0, 3, 2, 0, 0, 0, 2, 3};
        CHECK(std::memcmp(&ram[profile(1) + 36], wanted.data(), sizeof wanted) == 0);
        put_string(kName, "Cleo");
        CHECK(call("signonGetName", {kName}) == 2);
        put_string(kName, "Dan");
        CHECK(call("signonGetName", {kName}) == -1);
        CHECK(static_cast<uint32_t>(call("settingsGet")) == profile(UINT32_MAX) + 128);
        word(at().tickframenum, 125);
        const int32_t clock = call("rtcGetTime") & 0x3ffffff;
        CHECK(clock != 0 && call("signonMakeFileId") == (5 << 26 | clock));
    }

    /** A profile that goes takes its player along and moves the players of the later ones. */
    void delete_profile() {
        call("signonSet", {0, 1});
        call("signonSet", {1, 2});
        call("signonSet", {2, 0});
        word(info(2), 7);
        call("signonDelete", {1});
        CHECK(call("signonCount") == 2 && string_at(profile(1)) == "Cleo");
        CHECK(word_at(info(1)) == 7);
        CHECK(call("signonGet", {0}) == -1 && call("signonGet", {1}) == 1);
        CHECK(call("signonGet", {2}) == 0);
    }

    /** A loaded file ties the profiles it knows to its card, adds the others and drops those of the
     *  file that was in the slot before. */
    void load_profiles() {
        constexpr uint32_t kCard = 4, kId = 77;
        word(info(0), 6);
        word(info(0) + 4, kId);
        word(info(1), kCard);
        word(info(1) + 4, kId + 1);
        word(kFile + 4, kId);
        put_string(kFile + 16, "Ann");
        put_string(kFile + 16 + kProfileBytes, "Eve");
        CHECK(call("signonFileCount", {kFile + 16}) == 2);
        put_string(kName, "Eve");
        CHECK(call("signonFileGetName", {kFile + 16, kName}) == 1);
        call("signonAddFile", {kFile, kCard});
        CHECK(call("signonCount") == 2 && string_at(profile(1)) == "Eve");
        CHECK(word_at(info(0)) == kCard && word_at(info(1)) == kCard);
        CHECK(word_at(info(1) + 4) == kId);
        call("signonAddFile", {kFile, kCard});
        CHECK(call("signonCount") == 2);
        call("signonFileDelete", {kFile + 16, 0});
        CHECK(call("signonFileCount", {kFile + 16}) == 1 && string_at(kFile + 16) == "Eve");
        word(kFile + 4, kId + 9);
        call("signonCheckSlot", {kFile, kCard});
        CHECK(call("signonCount") == 0);
    }

    /** The statistics of one player, of two together and of a demo. */
    void combine() {
        CHECK(add("Ann") == 0 && add("Bob") == 1);
        const uint32_t one = profile(0) + kStats, two = profile(1) + kStats;
        const uint32_t shared = at().multiplayer_gamestatus, level = 320 + 2 * kLevelBytes;
        g_asked.cheats = 0;
        call("signonSet", {0, UINT32_MAX});
        call("statsCombine", {1});
        CHECK(static_cast<uint32_t>(call("statsGet")) == shared && g_asked.cheats == 0);
        call("signonSet", {0, 0});
        call("signonSet", {1, 1});
        call("statsCombine", {1});
        CHECK(static_cast<uint32_t>(call("statsGet")) == one && g_asked.cheats == 1);
        CHECK(static_cast<uint32_t>(call("statsGetPlayer", {1})) == two);
        word(one, 3);
        word(two, 4);
        word(one + level + kSolo, 0);
        word(two + level + kSolo, 900);
        word(one + level + kCoop + 8, 500);
        word(two + level + kCoop + 8, 400);
        word(one + level + 32, 2);
        word(two + level + 32, 5);
        // Challenge 0 takes the lower score and challenge 1 the higher one.
        for (uint32_t i = 0; i < 2; ++i) {
            word(one + kScores + 8 * i, 1);
            word(one + kScores + 8 * i + 4, 50);
            word(two + kScores + 8 * i, 2);
            word(two + kScores + 8 * i + 4, 40);
            const uint32_t condition = kLists + i * 32;
            word(at().challengedefs + i * 64 + 16, condition);
            word(at().challengedefs + i * 64 + 20, 1);
            word(condition, 8);
            word(condition + 12, i ? 3 : 1);
        }
        call("statsCombine", {2});
        CHECK(static_cast<uint32_t>(call("statsGet")) == shared && word_at(shared) == 7);
        CHECK(word_at(shared + level + kSolo) == 900 && word_at(shared + level + 32) == 7);
        CHECK(word_at(shared + level + kCoop + 8) == 400);
        CHECK(word_at(shared + kScores) == 3 && word_at(shared + kScores + 4) == 40);
        CHECK(word_at(shared + kScores + 12) == 50 && g_asked.cheats == 2);
        word(v.params + 80, 0x2000);
        call("statsCombine", {2});
        CHECK(word_at(shared) == 0 && g_asked.cheats == 2);
        CHECK(static_cast<uint32_t>(call("statsGetPlayer", {1})) == shared);
        word(v.params + 80, 0);
    }

    // ---- Unlocks ----------------------------------------------------------

    void rule(uint32_t i, std::array<uint32_t, 4> values) {
        for (uint32_t k = 0; k < 4; ++k) {
            word(at().unlock_playable_chrs + i * kRuleBytes + 4 * k, values[k]);
        }
    }

    /** Each kind of rule on one record, and the things of the game that wait for it. */
    void unlocks() {
        constexpr uint32_t kRecord = kBuffer, kLevel = 5;
        std::memset(&ram[kRecord], 0, 2804);
        word(at().curgamestatus, kRecord);
        const uint32_t solo = kRecord + 320 + kLevel * kLevelBytes + kSolo,
                       coop = solo + kCoop - kSolo;
        const auto met = [&](std::array<uint32_t, 4> values, uint32_t mode = 0) {
            rule(1, values);
            return call("unlockedEx", {at().unlock_playable_chrs + kRuleBytes, mode});
        };
        CHECK(!met({0, 0, 0, 0}) && met({1, 0, 0, 0}) == 1);
        CHECK(!met({2, kLevel << 16, 2, 0}));
        word(solo + 4, 1000);
        CHECK(met({2, kLevel << 16, 2, 0}) == 1 && met({2, kLevel << 16 | 1, 2, 0}) == 1);
        CHECK(!met({2, kLevel << 16 | 2, 2, 0}) && !met({2, kLevel << 16, 2, 0}, 1));
        CHECK(met({2, kLevel << 16 | 1, 0, 1000}) == 1 && !met({2, kLevel << 16 | 1, 0, 999}));
        CHECK(met({2, kLevel << 16 | 1, 1, 1000}) == 1 && !met({2, kLevel << 16 | 1, 1, 1001}));
        CHECK(!met({2, kLevel << 16, 0, 1000}));
        word(coop, 9);
        CHECK(met({2, kLevel << 16, 2, 0}, 1) == 1);
        word(kRecord + kScores + 8 * 4 + 4, 30);
        CHECK(met({6, 4, 2, 0}) == 1 && !met({6, 5, 2, 0}) && !met({6, 4, 1, 31}));
        challenges(kRecord);
        stories(solo);
        word(at().val1, 1);
        CHECK(met({2, 0, 2, 0}) == 1 && !met({0, 0, 0, 0}));
        word(at().val1, 0);
    }

    /** Challenge 4 has a score, so the one behind it is open and the later sets are not. */
    void challenges(uint32_t record) {
        CHECK(call("challengeAvail", {0}) == 1 && call("challengeAvail", {6}) == 1);
        CHECK(call("challengeAvail", {5}) == 1 && !call("challengeAvail", {4}));
        CHECK(!call("challengeAvail", {9}));
        word(record + kScores + 8 * 2 + 4, 1);
        CHECK(call("challengeAvail", {9}) == 1 && !call("challengeAvail", {12}));
    }

    /** The stories of a group all lead to the one cleared level, and then one leads elsewhere. */
    void stories(uint32_t solo) {
        const uint32_t step = early() ? 12 : 8;
        const auto story = [&](uint32_t i, uint32_t level) {
            word(at().storydata + i * step + (early() ? 4 : 0), early() ? level : level << 16);
        };
        for (uint32_t i = 0; i < 3; ++i) {
            story(i, 5);
            story(3 + i, i == 2 ? 6 : 5);
        }
        rule(85, {3, 0, 0, 0});
        rule(86, {4, 0, 0, 0});
        CHECK(call("levelAvailSTORY", {2, 0}) == 1 && !call("levelAvailSTORY", {8, 0}));
        CHECK(call("levelAvail", {9}) == 1 && !call("levelAvail", {27}) &&
              call("levelAvail", {14}) == 1);
        ram[at().pcarray] = 1;
        CHECK(call("levelAvail", {27}) == 1);
        ram[at().pcarray] = 0;
        CHECK(call("levelAvail", {26}) == 1 && !call("levelAvail", {16}));
        rule(88, {1, 0, 0, 0});
        CHECK(call("levelAvail", {16}) == 1 && !call("levelAvail", {99}));
        rule(97 + 1, {2, 5 << 16, 2, 0});
        CHECK(call("botsetAvail", {0}) == 1 && !call("botsetAvail", {1}));
        CHECK(call("botsetAvail", {2}) == 1 && !call("botsetAvail", {8}));
        characters();
        rule(104, {2, 5 << 16, 2, 0});
        CHECK(call("challengeModeAvail") == 1);
        word(solo + 4, 0);
        CHECK(!call("challengeModeAvail"));
        word(solo + 4, 1000);
        word(kSet, 2);
        for (uint32_t i = 0; i < 2; ++i) {
            word(kSet + 4 + i * kRuleBytes, 1);
        }
        CHECK(call("unlockedset", {kSet}) == 1);
        word(kSet + 4 + kRuleBytes, 0);
        CHECK(!call("unlockedset", {kSet}));
    }

    /** A character shows when it can be played or an open bot set has it. */
    void characters() {
        rule(40, {2, 6 << 16, 2, 0});
        CHECK(!call("chrPlayable", {40}) && !call("chrAvail", {40}));
        word(at().chrpresets + 396 + 2 * 44 + 9 * 4, 40);
        CHECK(!call("chrPlayable", {40}) && call("chrAvail", {40}) == 1);
        CHECK(!call("chrAvail", {24}));
        rule(81, {1, 0, 0, 0});
        CHECK(call("chrAvail", {24}) == 1);
        ram[at().pcarray + 1] = 1;
        CHECK(call("chrPlayable", {40}) == 1);
        ram[at().pcarray + 1] = 0;
    }

    // ---- Cards ------------------------------------------------------------

    std::string folder() const {
        return index == 2 ? "/BESLES-50078-TS1-OPT" : "/BASLUS-20090-TS1-OPT";
    }
    uint32_t state() {
        return word_at(at().mcseq_state);
    }
    uint32_t sequence(uint32_t offset) {
        return word_at(at().mcseq_sequence + offset);
    }
    void press(uint32_t buttons) {
        word(at().controllers + kPressed, buttons);
    }
    /** Runs the cards and the sequence until it answers or stands in a state. */
    int32_t until(uint32_t wanted) {
        for (int i = 0; i < 400; ++i) {
            call("mcardTick");
            const int32_t got = call("mcseqTick");
            if (got != -1 || state() == wanted) {
                return got;
            }
        }
        CHECK(!"the sequence stands");
        return -1;
    }
    /** The bytes of a file on the first card. */
    std::vector<uint8_t> on_card(const std::string &path) {
        const int file = save::open(0, 0, path, 1);
        std::vector<uint8_t> bytes(0x10000);
        if (file < 0) {
            return {};
        }
        bytes.resize(static_cast<size_t>(save::card_of(file).read(file, bytes)));
        CHECK(save::card_of(file).close(file) == 0);
        return bytes;
    }

    /** A save on a blank card asks to format it, makes the folder with its icons and writes the
     *  file. Then the file loads back. */
    void save_and_load() {
        constexpr uint32_t kBytes = 0xb798, kUser = 9, kIconBytes = 1500;
        dfs::test::fake_disk().clear();
        dfs::test::fake_disk().put("/cards/mc0.ps2", std::string(8388608, '\xff'));
        CHECK(save::open_folder("/cards"));
        for (uint32_t i = 0; i < kBytes; ++i) {
            ram[kBuffer + i] = static_cast<uint8_t>(i * 31 + (i >> 8));
        }
        for (uint32_t i = 0; i < kIconBytes; ++i) {
            ram[kIcons + i] = static_cast<uint8_t>(i);
        }
        word(at().mcard_request + kIconData, kIcons);
        word(at().mcard_request + kIconSizes, kIconBytes);
        put_string(at().cardRoot, "/");
        const std::string path = folder() + folder();
        put_string(kName, path);
        call("mcseqMake");
        call("mcseqSave", {kUser, 0, 0, kName, kBuffer, kBytes, 0});
        CHECK(call("mcseqGetState") == -1);
        until(10);
        call("mcseqTick");
        CHECK(string_at(sequence(kLine1)) ==
              (early() ? "format MEMORY CARD slot 1 ?" : "t366\nt365 1 t367\nt368"));
        press(kCircle);
        call("mcseqTick");
        press(0);
        CHECK(until(1) == -1 && until(1) == static_cast<int32_t>(kUser));
        CHECK(call("mcseqGetResult") == 1 && call("mcseqGetCurCard") == 0);
        // Two clusters of icon, the file and the folder.
        CHECK(call("mcseqGetRequiredSpace") == 46);
        const auto file = on_card(path);
        CHECK(file.size() == kBytes && std::equal(file.begin(), file.end(), &ram[kBuffer]));
        const auto icon = on_card(folder() + "/tssave.ico"), sys = on_card(folder() + "/icon.sys");
        CHECK(icon.size() == kIconBytes && std::equal(icon.begin(), icon.end(), &ram[kIcons]));
        CHECK(sys.size() == 964 && std::memcmp(sys.data(), "PS2D", 4) == 0);
        // The title in the wide letters of Shift JIS: T, i and the bracket.
        CHECK(sys.size() == 964 && sys[192] == 0x82 && sys[193] == 0x73 && sys[195] == 0x89);
        CHECK(sys.size() == 964 && sys[192 + 26] == 0x81 && sys[192 + 27] == 0x69);
        call("mcseqLoad", {3, 0, 0, kName, kLoaded, kBytes, 0});
        CHECK(until(1) == -1 && until(1) == 3);
        CHECK(std::memcmp(&ram[kLoaded], &ram[kBuffer], kBytes) == 0);
        call("mcseqLoad", {3, 0, 0, kName, kLoaded, kBytes, 0x8000});
        until(1);
        CHECK(until(2) == 3 && call("mcseqGetResult") == 2);
        CHECK(std::memcmp(&ram[kLoaded], &ram[kBuffer + 0x8000], kBytes - 0x8000) == 0);
        watch();
    }

    /** The menus see the card in use leave. */
    void watch() {
        call("mcseqPollLoop");
        CHECK(!call("mcseqPollCount") && call("mcseqGetState") == -1);
        for (int i = 0; i < 20; ++i) {
            call("mcardTick");
        }
        CHECK(call("mcseqGetState") == 5 && call("mcseqPollCount") == 1);
        CHECK(save::insert(false, false));
        int32_t seen = -1;
        for (int i = 0; i < 80 && seen < 0; ++i) {
            call("mcardTick");
            seen = call("mcseqGetState");
        }
        CHECK(seen == 8);
    }

    /** The window without a card: it opens, asks for one and goes when triangle is pressed. */
    void window() {
        word(at().front, kFront);
        word(at().window + 12, 640);
        word(at().window + 4, 639);
        word(at().window + 32, at().screenHeight);
        word(at().window + 24, at().screenHeight - 1);
        word(kPage + 8, kBoxes);
        put_string(kTitle, "Title");
        call("mcseqUnvalidateCards");
        call("mcseqLoad", {1, kTitle, 0, kName, kLoaded, 16, 0});
        CHECK(ram[at().mcseq_sequence + kWindowOpen] == 1);
        CHECK(word_at(kFront + 24) == at().mcseq_page);
        call("mcseqPageTick", {kPage});
        CHECK(g_asked.rows.size() == 3 && word_at(kPage + 12) == 3 && half(kPage + 4) == 666);
        until(7);
        g_asked.rows.clear();
        call("mcseqPageTick", {kPage});
        CHECK(g_asked.rows.size() == 3 && g_asked.rows[0][2] == kTitle);
        CHECK(g_asked.rows[1][2] == (early() ? at().insertCard : kWords + 477 * kWordBytesEach));
        put_string(kLegend, "Skip");
        call("mcseqAddOption", {kLegend});
        g_asked.rows.clear();
        press(kTriangle);
        call("mcseqPageTick", {kPage});
        press(0);
        CHECK(g_asked.rows.size() == 4 && g_asked.rows[2][1] == 1 && g_asked.rows[2][2] == kLegend);
        CHECK(state() == 2 && sequence(kSequenceResult) == 8);
        messages();
        word(kFront + 20, 2);
        call("mcseqWindowClose");
        CHECK(word_at(kFront + 20) == 1);
    }

    /** The message box and the messages about a card. */
    void messages() {
        put_string(kName, "one");
        call("mcseqMessage", {2, kName, 0});
        CHECK(!call("mcseqGetState") && string_at(sequence(kLine1)) == "one");
        press(kCross | kCircle);
        call("mcseqPageTick", {kPage});
        CHECK(call("mcseqGetState") == 2);
        word(at().max_slots + 4, 4);
        call("mcseqSetCurCard", {6});
        const auto message = [&](uint32_t i) {
            return string_at(static_cast<uint32_t>(call("mcseqGetMsg", {i})));
        };
        const std::string card = early() ? "MEMORY CARD slot 2-C" : "t365 2-C";
        CHECK(string_at(static_cast<uint32_t>(call("mcseqSlotGetLongName"))) == card);
        CHECK(string_at(static_cast<uint32_t>(call("mcseqSlotGetShortName"))) ==
              (early() ? card : "2-C"));
        CHECK(message(3) == (early() ? "plain" : "t379"));
        CHECK(message(50) == (early() ? "plain" : "t402"));
        CHECK(message(2) == (early() ? "raw " + card : "t377\n" + card + "\nt378\n"));
        word(at().mcseq_sequence + 0x58, 46);
        CHECK(message(11) ==
              (early() ? card + " has no 46" : "t391\nt392\n" + card + ".\nt393 46 t394\nt395"));
        call("mcseqUnvalidateCards");
        CHECK(!call("mcseqSlotGetLongName"));
    }

    /** The checksum of a save file, and the memory for one. */
    void save_files() {
        constexpr uint32_t kBytes = 64;
        for (uint32_t i = 0; i < 256; ++i) {
            word(at().crc_table + 4 * i, i * 0x01000193u);
        }
        call("memcardFileMakeCRC", {kBuffer, 5, kBytes});
        CHECK(word_at(kBuffer) == 5 && call("memcardFileCheck", {kBuffer, 5, kBytes}) == 1);
        CHECK(!call("memcardFileCheck", {kBuffer, 6, kBytes}));
        ram[kBuffer + 9] ^= 1;
        CHECK(!call("memcardFileCheck", {kBuffer, 5, kBytes}));
        // The pool of a level stands behind the one of the boot.
        word(at().mem_eternal_at + 12, kPool);
        word(at().mem_eternal_at + 16, kPool + 0x1000);
        word(at().mem_eternal_at + 20, 0x1000);
        CHECK(static_cast<uint32_t>(call("memcardFileAlloc", {9, 1})) == kPool);
        CHECK(word_at(at().mem_eternal_at + 12) == kPool + 32);
        static const std::vector<uint8_t> icon(40, 7);
        game_set_file_source([](std::string_view name) -> std::optional<std::span<const uint8_t>> {
            CHECK(name == "mcard/tssave.ico" || name == "mcard/tsmaps.ico");
            return icon;
        });
        call("mcardReset");
        game_set_file_source(nullptr);
        CHECK(word_at(at().mcard_request + kIconSizes + 4) == 40);
        CHECK(ram[word_at(at().mcard_request + kIconData + 4) + 39] == 7);
        CHECK(call("mcardIconClusters", {1}) == (early() ? 4 : 2));
        call("mcardMake");
        call("mcardEnd");
    }

    void vectors() {
        new_profiles();
        delete_profile();
        load_profiles();
        combine();
        unlocks();
        save_files();
    }
    /** A card image is 8 MiB, so its cases take a process of their own. */
    void large_vectors() {
        save_and_load();
        window();
    }
};
} // namespace

int main(int argc, char **argv) {
    test_begin();
    runVectors<Saves>(argc, argv);
    return test_finish();
}
