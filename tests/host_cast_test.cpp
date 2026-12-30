// SPDX-License-Identifier: GPL-3.0-or-later
// The characters of the host in the tables of the guest, and the way through them on Character
// Select. The guest functions are made up and the memory is empty but for what a case puts there.
#include "dfs_check.h"
#include "fakes/fake_diagnostics.h"
#include "fakes/mapped_bytes.h"
#include "g_native.h"
#include "g_public.h"
#include "native_table.h"
extern "C" {
#include "g_session.h"
}
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
/** What the cases use of each edition. */
struct Edition {
    const char *name;
    uint32_t chrs, chr_bytes, voice, props, unlocks, order, sounds, languages, list, count, front,
        signonarray, playersignon, left, right, bots, draw, states, step;
};
constexpr Edition kEditions[] = {
    {"us-2.0",   0x003650e0, 44,         4,          0x003590c0, 0x003331d8, 0x003536b0,
     0x0031e180, 0x002f2c18, 0x01fc2b48, 0x003aff50, 0x003ae7f4, 0x003ae5c8, 0x01fbc158,
     0x00238268, 0x00238388, 0x00234478, 0x002369a0, 0x003aff28, 0x003afc58},
    {"us-1.1",   0x00359f20, 48,         8,          0x0034def0, 0x00327fb0, 0x003484a8,
     0x00312ec0, 0,          0x01fbb218, 0x003a4648, 0x003a2b14, 0x003a2790, 0x01fb4858,
     0x00236be8, 0x00236d18, 0x00232f80, 0x002353a0, 0x003a4620, 0x003a4360},
    {"eu",       0x00365470, 44,         4,          0x00359450, 0x00333558, 0x00353a48,
     0x0031e500, 0x002f2f98, 0x01fbf5c8, 0x003ca158, 0x003c8a5c, 0x003c8818, 0x01fb8bd8,
     0x002385a8, 0x002386c8, 0x002347b8, 0x00236ce0, 0x003ca130, 0x003c9ec0}};
constexpr uint32_t kFrontRecord = 0x1000, kProfiles = 0x2000, kTexts = 0x4000, kTextCount = 1246;
constexpr uint32_t kCharacter = offsetof(Signon, preferences) + 84;

dfs::test::MappedBytes g_memory(PS2_RAM_SIZE);
const Edition *g_at = nullptr;

template <class T> T &at(uint32_t address) {
    return *reinterpret_cast<T *>(g_memory.data() + address);
}

uint32_t &choice() {
    return at<uint32_t>(kProfiles + kCharacter);
}

/** Walks the order of the disc as the guest does. A character that the order lacks counts as past
 *  its end. */
void guest_body(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    if (ctx->pc != g_at->left && ctx->pc != g_at->right) {
        return;
    }
    const uint8_t *order = g_memory.data() + g_at->order;
    const auto place = static_cast<int>(std::find(order, order + 64, choice()) - order);
    if (ctx->pc == g_at->right) {
        choice() = order[place + 1 >= 64 ? 0 : place + 1];
    } else {
        choice() = order[place == 0 ? 63 : place - 1];
    }
}

uint32_t answer(uint32_t address, uint32_t argument) {
    static PS2Runtime runtime{shim_imports()};
    R5900Context ctx{};
    ctx.pc = address;
    ctx.r[4] = _mm_cvtsi32_si128(static_cast<int>(argument));
    const auto handler = game_promote_lookup(address);
    CHECK(handler != nullptr);
    if (handler) {
        handler(g_memory.data(), &ctx, &runtime);
    }
    return static_cast<uint32_t>(_mm_cvtsi128_si32(ctx.r[2]));
}

void call(uint32_t address, int argument = 0) {
    (void)answer(address, static_cast<uint32_t>(argument));
}

/** The order of the disc: every row that is not blank, as far as the order goes. */
std::vector<uint8_t> disc_order() {
    std::vector<uint8_t> out;
    for (uint8_t row = 0; out.size() < 64; ++row) {
        if (std::ranges::find(kGameBlankRows, uint32_t{row}) == kGameBlankRows.end()) {
            out.push_back(row);
        }
    }
    return out;
}

/** An empty program of an edition with one player. */
void begin(const Edition &edition) {
    g_at = &edition;
    g_memory.clear();
    CHECK(game_register_native_promotions(edition.name));
    game_set_body_runner(guest_body);
    at<uint32_t>(edition.front) = kFrontRecord;
    at<uint32_t>(edition.signonarray) = kProfiles;
    std::ranges::copy(disc_order(), g_memory.data() + edition.order);
    at<float>(edition.chrs + edition.chr_bytes - 4) = 1.05f;
    for (uint32_t i = 0; edition.languages != 0 && i < 5; ++i) {
        at<uint32_t>(edition.languages + 4 * i) = kTexts + i * kTextCount * 4;
        at<uint32_t>(kTexts + i * kTextCount * 4) = 100 + i;
    }
}

std::vector<GameCastRow> two_rows() {
    GameCastRow one, two;
    one.row = 25;
    one.title = "The First";
    one.pain = {{"cast/0.vag", 1000, 80}, {"cast/1.vag", 1001, 81}};
    one.death = {{"cast/2.vag", 1002, 82}};
    one.select = GameCastSound{"cast/3.vag", 1003, 83};
    two.row = 78;
    two.title = "The Second";
    return {one, two};
}

std::string text_at(uint32_t address) {
    return reinterpret_cast<const char *>(g_memory.data() + address);
}

/** The name that the game shows for a row in a language. */
std::string name_of(uint32_t row, uint32_t language) {
    const uint32_t entry = g_at->chrs + row * g_at->chr_bytes;
    if (g_at->languages == 0) {
        CHECK(at<uint32_t>(entry) == at<uint32_t>(entry + 4));
        return text_at(at<uint32_t>(entry));
    }
    CHECK(at<uint16_t>(entry) == at<uint16_t>(entry + 2));
    const uint32_t table = at<uint32_t>(g_at->languages + 4 * language);
    CHECK(at<uint32_t>(table) == 100 + language); // the texts of the disc stay
    return text_at(at<uint32_t>(table + uint32_t{4} * at<uint16_t>(entry)));
}

/** The guest writes a drawing list over this memory in every frame. */
constexpr uint32_t kListStart = 0x100000, kListEnd = 0x1ea600;

void fills_rows(const Edition &edition) {
    begin(edition);
    game_set_cast(g_memory.data(), two_rows());
    CHECK(std::all_of(g_memory.data() + kListStart, g_memory.data() + kListEnd,
                      [](uint8_t byte) { return byte == 0; }));
    for (uint32_t language = 0; language < 5; ++language) {
        CHECK(name_of(25, language) == "The First" && name_of(78, language) == "The Second");
    }
    const uint32_t body = edition.chrs + 25 * edition.chr_bytes + edition.voice;
    CHECK(at<uint32_t>(body + 4) == 25 && at<uint32_t>(body + 8) == 105);
    CHECK(at<float>(edition.chrs + 26 * edition.chr_bytes - 4) == 1.05f);
    CHECK(at<uint32_t>(edition.unlocks + 25 * 16) == 1);
    const uint32_t voice = at<uint32_t>(body);
    CHECK(at<uint16_t>(voice) == 785 && at<uint16_t>(voice + 2) == 786);
    CHECK(at<uint16_t>(voice + 4) == 0);
    CHECK(at<uint16_t>(voice + 36) == 787 && at<uint16_t>(voice + 38) == 0);
    CHECK(at<uint16_t>(voice + 48) == 788);
    const uint32_t sound = edition.sounds + 788 * 36;
    CHECK(text_at(at<uint32_t>(sound + 4)) == "host0:cast/3.vag");
    CHECK(at<uint16_t>(sound + 18) == 1003 && at<uint16_t>(sound + 20) == 83);
    // A blank row without a character shows the first one of the disc.
    CHECK(at<uint32_t>(edition.chrs + 39 * edition.chr_bytes + edition.voice + 4) == 0);
    CHECK(at<uint32_t>(edition.unlocks + 39 * 16) == 0);
}

void walks(const Edition &edition) {
    begin(edition);
    game_set_cast(g_memory.data(), two_rows());
    const uint32_t last = disc_order().back(), ahead = disc_order()[62];
    choice() = ahead;
    const auto step = [&](uint32_t way) {
        call(way);
        return choice();
    };
    for (const uint32_t expected : {last, uint32_t{25}, uint32_t{78}, uint32_t{0}, uint32_t{1}}) {
        CHECK(step(edition.right) == expected);
    }
    for (const uint32_t expected : {uint32_t{0}, uint32_t{78}, uint32_t{25}, last, ahead}) {
        CHECK(step(edition.left) == expected);
    }
    // The story has two characters of its own, which only the guest knows.
    choice() = last;
    call(edition.right, 1);
    CHECK(choice() == 0);
    game_set_cast(g_memory.data(), {});
    choice() = last;
    call(edition.right);
    CHECK(choice() == 0);
}

void offers_bots(const Edition &edition) {
    begin(edition);
    game_set_cast(g_memory.data(), two_rows());
    at<uint32_t>(edition.count) = 2;
    call(edition.bots);
    call(edition.bots);
    CHECK(at<uint32_t>(edition.count) == 4);
    CHECK(at<uint32_t>(edition.list + 8) == 25 && at<uint32_t>(edition.list + 12) == 78);
    at<uint32_t>(edition.count) = 80;
    at<uint32_t>(edition.list + 8) = 0;
    call(edition.bots);
    CHECK(at<uint32_t>(edition.count) == 80);
}

/** The page draws a character: from the confirm on the host poses it after its animation, and its
 *  root takes no step. */
void shows_stage(const Edition &edition) {
    constexpr uint32_t kProp = 0x10000, kBody = 0x11000, kObject = 0x12000, kStep = kObject + 128;
    begin(edition);
    game_set_cast(g_memory.data(), two_rows());
    at<uint32_t>(kProp + 32) = kObject;
    at<uint32_t>(kProp + 352) = kBody;
    at<uint16_t>(kBody + 4) = 78;
    at<float>(edition.step) = 6;
    at<float>(kStep) = 0.5f;
    std::vector<float> posed, drawn;
    game_set_stage_show({[&](const GameStage &stage) {
                             CHECK(stage.row == 78 && stage.object == kObject);
                             posed.push_back(stage.seconds);
                         },
                         [&](const GameStage &stage) {
                             CHECK(stage.prop == kProp && !stage.seen && at<float>(kStep) == 0);
                             drawn.push_back(stage.seconds);
                             return uint64_t{0};
                         }});
    const uint32_t update = game_symbol_address("animUpdate");
    const auto tick = [&](uint8_t state) {
        call(update, static_cast<int>(kObject));
        at<uint8_t>(edition.states) = state;
        call(edition.draw, static_cast<int>(kProp));
    };
    tick(2);
    CHECK(drawn.empty());
    for (const uint8_t state : {3, 5, 5}) {
        tick(state);
    }
    // The bones and the prop of a tick stand at one time, and the first tick lies under the flash.
    const float step = std::string_view(edition.name) == "eu" ? 0.12f : 0.1f;
    CHECK(drawn.size() == 3 && posed.size() == 2 && drawn[0] == 0);
    CHECK(posed[0] == drawn[1] && posed[1] == drawn[2]);
    CHECK(std::fabs(drawn[2] - 2 * step) < 1e-3f && at<float>(kStep) == 0.5f);
    // A page that is gone poses at most the tick after it, and never another object.
    call(update, static_cast<int>(kObject + 0x1000));
    CHECK(posed.size() == 2);
    call(update, static_cast<int>(kObject));
    call(update, static_cast<int>(kObject));
    CHECK(posed.size() == 3);
    // The player takes the choice back, and the next exit starts anew.
    tick(2);
    tick(5);
    CHECK(drawn.back() == 0 && drawn.size() == 4);
    at<uint16_t>(kBody + 4) = 3;
    tick(5);
    CHECK(drawn.size() == 4);
    game_set_stage_show({});
}

/** Character Select asks for a voice in memory, and gets the one it asks for each time. */
void gives_voices(const Edition &edition) {
    begin(edition);
    game_set_cast(g_memory.data(), two_rows());
    static const std::vector<uint8_t> first(100, 7), second(50, 9);
    game_set_file_source([](std::string_view name) -> std::optional<std::span<const uint8_t>> {
        if (name == "cast/0.vag") {
            return first;
        }
        return name == "cast/1.vag" ? std::optional<std::span<const uint8_t>>(second)
                                    : std::nullopt;
    });
    const uint32_t get = game_symbol_address("fileGetMem"), tick = game_symbol_address("soundTick");
    const auto sound = [&](uint32_t row) { return edition.sounds + row * 36; };
    CHECK(answer(get, at<uint32_t>(sound(785) + 4)) == 0x1f8000);
    CHECK(at<uint8_t>(0x1f8000) == 7 && at<uint8_t>(0x1f8000 + 99) == 7);
    CHECK(answer(get, at<uint32_t>(sound(786) + 4)) == 0x1f8000 && at<uint8_t>(0x1f8000) == 9);
    // A name of the program itself, such as that of a model, is no voice.
    std::memcpy(g_memory.data() + 0x3000, "host0:cast/0.vag", 17);
    CHECK(answer(get, 0x3000) == 0);
    // The guest forgets the voice memory and keeps every address of its own.
    at<uint32_t>(sound(785) + 28) = 0x1f8000;
    at<uint32_t>(sound(786) + 28) = 0x500000;
    call(tick);
    CHECK(at<uint32_t>(sound(785) + 28) == 0 && at<uint32_t>(sound(786) + 28) == 0x500000);
    game_set_file_source({});
}

void refuses() {
    begin(kEditions[0]);
    std::vector<GameCastRow> rows = two_rows();
    rows[0].row = 3;
    bool refused = false;
    try {
        game_set_cast(g_memory.data(), rows);
    } catch (const std::invalid_argument &) {
        refused = true;
    }
    CHECK(refused);
}
} // namespace

int main() {
    test_begin();
    dfs::sys::fake_diagnostics().native_promote = true;
    for (const Edition &edition : kEditions) {
        fills_rows(edition);
        walks(edition);
        offers_bots(edition);
        shows_stage(edition);
        gives_voices(edition);
    }
    refuses();
    return test_finish();
}
