// SPDX-License-Identifier: GPL-3.0-or-later
// The oracle record of made up guest functions, written into memory.
#include "dfs_check.h"
#include "fakes/fake_diagnostics.h"
#include "g_oracle.h"
#include "native_table.h"
#include <cstring>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
constexpr uint32_t kGuest = 0x00200100, kNative = 0x00200200;
constexpr uint32_t kStack = 0x00100000, kGlobal = 0x00001000, kReturnTo = 0x00200008;
// Every record compares all of memory, so the test takes as few as show the limit.
constexpr uint32_t kCallsKept = 1;

std::vector<uint8_t> g_memory(PS2_RAM_SIZE);
char g_record[4096];

/** Adds its two arguments, stores the sum and leaves a dead frame under the stack pointer. */
void add(uint8_t *ram, R5900Context *ctx) {
    const uint32_t sum = getRegU32(ctx, 4) + getRegU32(ctx, 5);
    std::memcpy(ram + kGlobal, &sum, sizeof sum);
    ram[kStack - 8] = static_cast<uint8_t>(ram[kStack - 8] + 1);
    ctx->r[2] = _mm_cvtsi32_si128(static_cast<int>(sum));
    ctx->pc = getRegU32(ctx, 31);
}
void guest_body(uint8_t *ram, R5900Context *ctx, PS2Runtime *) {
    add(ram, ctx);
}
void native_function(uint8_t *ram, R5900Context *ctx, PS2Runtime *) {
    add(ram, ctx);
}

void call(uint32_t address, uint32_t a, uint32_t b) {
    static PS2Runtime runtime{shim_imports()};
    R5900Context ctx{};
    ctx.pc = address;
    ctx.r[4] = _mm_cvtsi32_si128(static_cast<int>(a));
    ctx.r[5] = _mm_cvtsi32_si128(static_cast<int>(b));
    ctx.r[29] = _mm_cvtsi32_si128(kStack);
    ctx.r[31] = _mm_cvtsi32_si128(kReturnTo);
    const auto handler = game_promote_lookup(address);
    CHECK(handler != nullptr);
    if (handler) {
        handler(g_memory.data(), &ctx, &runtime);
    }
    CHECK(ctx.pc == kReturnTo);
}

/** The columns of the record lines, without the header. */
std::vector<std::vector<std::string>> record_lines() {
    std::vector<std::vector<std::string>> lines;
    std::istringstream in(g_record);
    for (std::string line; std::getline(in, line);) {
        if (line.starts_with('#')) {
            continue;
        }
        std::vector<std::string> columns;
        std::istringstream fields(line);
        for (std::string field; std::getline(fields, field, '\t');) {
            columns.push_back(field);
        }
        lines.push_back(columns);
    }
    return lines;
}

void a_record_holds_what_a_call_takes_and_leaves() {
    game_promote_clear();
    CHECK(game_promote_select("us-2.0"));
    CHECK(game_promote_address(kNative, native_function));
    game_set_body_runner(guest_body);
    game_oracle_start("# list\n0x00200100\tguest\n0x00200200\tnative\n",
                      fmemopen(g_record, sizeof g_record, "w"), kCallsKept);
    call(kGuest, 2, 3);
    // The native function starts from the same memory, as in a second run.
    std::memset(g_memory.data() + kGlobal, 0, sizeof(uint32_t));
    call(kNative, 2, 3);
    // Past the limit the function still runs and leaves no line.
    call(kGuest, 40, 2);
    uint32_t sum = 0;
    std::memcpy(&sum, g_memory.data() + kGlobal, sizeof sum);
    CHECK(sum == 42);
    game_oracle_stop();
    const auto lines = record_lines();
    CHECK(lines.size() == 2);
    if (lines.size() != 2) {
        return;
    }
    CHECK(lines[0][1] == "guest" && lines[0][2] == "00200100" && lines[1][1] == "native");
    CHECK(lines[0][3].starts_with("00000002,00000003,"));
    CHECK(lines[0][5] == "00000005");
    // One byte of the sum changed, and the dead frame under the stack is left out. Two functions
    // that do the same give the same columns behind the name and the address.
    CHECK(lines[0][8] == "1");
    CHECK(std::vector(lines[0].begin() + 3, lines[0].end()) ==
          std::vector(lines[1].begin() + 3, lines[1].end()));
}

bool refused(const char *functions) {
    game_promote_clear();
    CHECK(game_promote_select("us-2.0"));
    bool threw = false;
    try {
        game_oracle_start(functions, fmemopen(g_record, sizeof g_record, "w"), kCallsKept);
    } catch (const std::runtime_error &) {
        threw = true;
    }
    game_oracle_stop();
    return threw;
}

void a_bad_list_is_refused() {
    CHECK(refused(""));
    CHECK(refused("# nothing\n"));
    CHECK(refused("00200100\tname\n"));
    CHECK(refused("0x0020010g\tname\n"));
    CHECK(refused("0x00200100 name\n"));
    CHECK(refused("0x00100000\toutside\n"));
    CHECK(refused("0x00200100\ttwice\n0x00200100\ttwice\n"));
}
} // namespace

int main() {
    test_begin();
    dfs::sys::fake_diagnostics().native_promote = false;
    a_record_holds_what_a_call_takes_and_leaves();
    a_bad_list_is_refused();
    game_promote_clear();
    return test_finish();
}
