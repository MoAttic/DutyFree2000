// SPDX-License-Identifier: GPL-3.0-or-later
// The files that the host brings to the guest by name. The guest functions are made up.
#include "dfs_check.h"
#include "fakes/fake_diagnostics.h"
#include "g_public.h"
#include "native_table.h"
#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace {
/** The two functions in each edition. */
struct Edition {
    const char *name;
    uint32_t size, load;
};
constexpr Edition kEditions[] = {{"us-2.0", 0x0021a338, 0x0021a488},
                                 {"us-1.1", 0x00219828, 0x00219978},
                                 {"eu", 0x0021a330, 0x0021a480}};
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
} // namespace

int main() {
    test_begin();
    dfs::sys::fake_diagnostics().native_promote = true;
    for (const Edition &edition : kEditions) {
        serves_by_name(edition);
    }
    return test_finish();
}
