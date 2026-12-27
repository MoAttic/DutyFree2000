// SPDX-License-Identifier: GPL-3.0-or-later
// The guest memory and string routines on a small block of guest memory.
#include "dfs_check.h"
#include "ee/guest_libc.h"
#include <cassert>
#include <cstring>
#include <vector>

namespace {

constexpr uint32_t kText = 0x1000, kOther = 0x1080;

/** The bytes from kText on that the tests read and write. */
constexpr size_t kUsed = 0x100;

/** One guest memory holding "hello" at kText, and the registers of a call. The methods share the
 *  memory block, since zeroing all of guest memory for each would cost most of the CPU budget. */
struct Guest {
    std::vector<uint8_t> &ram;
    R5900Context ctx{};
    PS2Runtime rt{game_import_t{}};

    explicit Guest(std::vector<uint8_t> &memory) : ram(memory) {
        std::memset(ram.data() + kText, 0, kUsed);
        std::memcpy(ram.data() + kText, "hello", 6);
    }
    void call(void (*routine)(uint8_t *, R5900Context *, PS2Runtime *), uint32_t a, uint32_t b = 0,
              uint32_t c = 0) {
        const uint32_t args[] = {a, b, c};
        for (int i = 0; i < 3; ++i) {
            const int64_t wide = static_cast<int32_t>(args[i]);
            std::memcpy(&ctx.r[4 + i], &wide, sizeof wide);
        }
        routine(ram.data(), &ctx, &rt);
    }
    int32_t result() const {
        int32_t v = 0;
        std::memcpy(&v, &ctx.r[2], sizeof v);
        return v;
    }
    bool holds(uint32_t at, const char *bytes, size_t count) const {
        return std::memcmp(ram.data() + at, bytes, count) == 0;
    }
};

void copy_moves_the_bytes(Guest &g) {
    g.call(guest_libc::copy, kOther, kText, 6);
    assert(g.holds(kOther, "hello", 6) && g.result() == static_cast<int32_t>(kOther));
}

void fill_sets_the_bytes(Guest &g) {
    g.call(guest_libc::fill, kOther, 'a', 3);
    assert(g.holds(kOther, "aaa", 4));
}

void compare_orders_two_strings(Guest &g) {
    std::memcpy(g.ram.data() + kOther, "help", 5);
    g.call(guest_libc::compare, kText, kOther);
    assert(g.result() == 'l' - 'p');
}

void compare_bounded_stops_at_the_count(Guest &g) {
    std::memcpy(g.ram.data() + kOther, "help", 5);
    g.call(guest_libc::compare_bounded, kText, kOther, 3);
    assert(g.result() == 0);
}

void copy_text_copies_the_terminator(Guest &g) {
    g.ram[kOther + 5] = 'x';
    g.call(guest_libc::copy_text, kOther, kText);
    assert(g.holds(kOther, "hello", 6));
}

void copy_text_bounded_pads_with_zeros(Guest &g) {
    std::memset(g.ram.data() + kOther, 'x', 8);
    g.call(guest_libc::copy_text_bounded, kOther, kText, 8);
    assert(g.holds(kOther, "hello\0\0\0", 8));
}

void text_length_counts_to_the_terminator(Guest &g) {
    g.call(guest_libc::text_length, kText);
    assert(g.result() == 5);
}

void find_byte_gives_the_address(Guest &g) {
    g.call(guest_libc::find_byte, kText, 'l');
    assert(g.result() == static_cast<int32_t>(kText + 2));
}

void find_byte_gives_zero_for_a_missing_byte(Guest &g) {
    g.call(guest_libc::find_byte, kText, 'z');
    assert(g.result() == 0);
}

} // namespace

static int test_main() {
    std::vector<uint8_t> memory(PS2_RAM_SIZE);
    for (auto *test : {copy_moves_the_bytes, fill_sets_the_bytes, compare_orders_two_strings,
                       compare_bounded_stops_at_the_count, copy_text_copies_the_terminator,
                       copy_text_bounded_pads_with_zeros, text_length_counts_to_the_terminator,
                       find_byte_gives_the_address, find_byte_gives_zero_for_a_missing_byte}) {
        Guest guest(memory);
        test(guest);
    }
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
