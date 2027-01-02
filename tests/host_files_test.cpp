// SPDX-License-Identifier: GPL-3.0-or-later
// The files that the host brings to the guest by name. The guest functions are made up.
#include "dfs_check.h"
#include "fakes/fake_diagnostics.h"
#include "g_public.h"
#include "native_table.h"
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
/** The three functions in each edition. */
struct Edition {
    const char *name;
    uint32_t size, load, search;
};
constexpr Edition kEditions[] = {{"us-2.0", 0x0021a338, 0x0021a488, 0x002b3670},
                                 {"us-1.1", 0x00219828, 0x00219978, 0x002afd00},
                                 {"eu", 0x0021a330, 0x0021a480, 0x002b39d8}};
constexpr uint32_t kName = 0x1000, kTarget = 0x2000, kRoom = 64, kFromDisc = 77;
constexpr int kAnswer = 2, kFirst = 4;

std::vector<uint8_t> g_memory(PS2_RAM_SIZE);
int g_disc_reads = 0;

/** Stands in for the guest, which finds every file on its disc. */
void guest_body(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ++g_disc_reads;
    ctx->r[kAnswer] = _mm_cvtsi32_si128(static_cast<int>(kFromDisc));
}

uint32_t call(uint32_t address, uint32_t first, uint32_t second = 0, uint32_t third = 0) {
    static PS2Runtime runtime{shim_imports()};
    R5900Context ctx{};
    int at = kFirst;
    for (const uint32_t value : {first, second, third}) {
        ctx.r[at++] = _mm_cvtsi32_si128(static_cast<int32_t>(value));
    }
    const auto handler = game_promote_lookup(address);
    CHECK(handler != nullptr);
    if (handler) {
        handler(g_memory.data(), &ctx, &runtime);
    }
    return static_cast<uint32_t>(_mm_cvtsi128_si32(ctx.r[kAnswer]));
}

void name_file(const std::string &name) {
    std::memcpy(g_memory.data() + kName, name.c_str(), name.size() + 1);
}

void serves_by_name(const Edition &at) {
    static const std::vector<uint8_t> made = {1, 2, 3, 4, 5};
    CHECK(game_register_native_promotions(at.name));
    game_set_body_runner(guest_body);
    game_set_file_source([](std::string_view name) -> std::optional<std::span<const uint8_t>> {
        return name == "ob/a.raw" ? std::optional<std::span<const uint8_t>>(made) : std::nullopt;
    });
    g_disc_reads = 0;
    std::fill_n(g_memory.begin() + kTarget, kRoom, uint8_t{0});
    name_file("host0:ob/a.raw");
    CHECK(call(at.size, kName) == made.size());
    CHECK(call(at.load, kName, kTarget, 16) == made.size());
    CHECK(std::memcmp(g_memory.data() + kTarget, made.data(), made.size()) == 0);
    CHECK(g_memory[kTarget + made.size()] == 0);
    // The guest never gets more than it has room for.
    std::fill_n(g_memory.begin() + kTarget, kRoom, uint8_t{9});
    CHECK(call(at.load, kName, kTarget, 2) == made.size());
    CHECK(g_memory[kTarget + 1] == 2 && g_memory[kTarget + 2] == 9);
    CHECK(g_disc_reads == 0);
    // Every other name is the business of the guest.
    for (const char *name : {"host0:ob/b.raw", "ob/a.raw", "host0:ob/a.raw2", ""}) {
        name_file(name);
        CHECK(call(at.size, kName) == kFromDisc);
        CHECK(call(at.load, kName, kTarget, 16) == kFromDisc);
    }
    CHECK(call(at.size, 0) == kFromDisc);
    CHECK(g_disc_reads == 9);
    game_set_file_source({});
    name_file("host0:ob/a.raw");
    CHECK(call(at.size, kName) == kFromDisc);
}

/** The guest gets the place of a pack from the host, and never walks the directory of a disc. */
void finds_by_path(const Edition &at) {
    CHECK(game_register_native_promotions(at.name));
    game_set_body_runner(guest_body);
    game_set_disc_search([](const std::string &path) -> GameDiscPlace {
        if (path != "\\PAK\\MISC.PAK;1") {
            throw std::runtime_error("no " + path);
        }
        return {270074, 25051500};
    });
    g_disc_reads = 0;
    name_file("\\PAK\\MISC.PAK;1");
    CHECK(call(at.search, kTarget, kName) == 1);
    uint32_t place[2];
    std::memcpy(place, g_memory.data() + kTarget, sizeof place);
    CHECK(place[0] == 270074 && place[1] == 25051500);
    // A file that is not there ends the run, since the guest would ask for ever.
    name_file("\\PAK\\NONE.PAK;1");
    std::string why;
    try {
        call(at.search, kTarget, kName);
    } catch (const std::runtime_error &e) {
        why = e.what();
    }
    CHECK(why == "no \\PAK\\NONE.PAK;1" && g_disc_reads == 0);
    game_set_disc_search({});
    CHECK(call(at.search, kTarget, kName) == kFromDisc);
}
/** With Native promotion off the guest runs its own code, except where an installed edition has
 *  nothing for that code to read. */
void finds_by_path_with_promotion_off(const Edition &at) {
    dfs::sys::fake_diagnostics().native_promote = false;
    CHECK(game_register_native_promotions(at.name));
    CHECK(!game_promote_lookup(at.size) && !game_promote_lookup(at.load));
    game_set_body_runner(guest_body);
    game_set_disc_search([](const std::string &) -> GameDiscPlace { return {16, 2048}; });
    g_disc_reads = 0;
    name_file("\\PAK\\MISC.PAK;1");
    CHECK(call(at.search, kTarget, kName) == 1);
    uint32_t place[2];
    std::memcpy(place, g_memory.data() + kTarget, sizeof place);
    CHECK(place[0] == 16 && place[1] == 2048 && g_disc_reads == 0);
    game_set_disc_search({});
    dfs::sys::fake_diagnostics().native_promote = true;
}
} // namespace

int main() {
    test_begin();
    dfs::sys::fake_diagnostics().native_promote = true;
    for (const Edition &edition : kEditions) {
        serves_by_name(edition);
        finds_by_path(edition);
        finds_by_path_with_promotion_off(edition);
    }
    return test_finish();
}
