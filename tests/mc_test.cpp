// SPDX-License-Identifier: GPL-3.0-or-later
// Memory card RPC packets with stub guest memory.
#include "dfs_check.h"
#include "fakes/fake_disk.h"
#include "iop/mc.h"
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

uint8_t *g_ram;
struct Missing : std::runtime_error {
    using std::runtime_error::runtime_error;
};
[[noreturn]] void shim_missing(const std::string &w) {
    throw Missing(w);
}
static std::vector<uint32_t> g_calls;
void k_call_guest(uint32_t addr, uint32_t, uint32_t, uint32_t, uint32_t) {
    g_calls.push_back(addr);
}
static uint32_t R(uint32_t a) {
    uint32_t v;
    std::memcpy(&v, g_ram + a, 4);
    return v;
}
static void W(uint32_t a, uint32_t v) {
    std::memcpy(g_ram + a, &v, 4);
}
static const uint32_t S = 0x1000, RV = 0x2000;
static int32_t call(uint32_t fn, uint32_t endfn = 0) {
    W(RV, 0xdeadbeef);
    mc_serve({0x80000400, fn, S, 0x500, RV, 0x100, endfn, 0x77});
    return (int32_t)R(RV);
}
static void name(const char *n) {
    std::memset(g_ram + S + 0x14, 0, 0x400);
    std::strcpy((char *)g_ram + S + 0x14, n);
}
static int32_t card_open(const char *n, uint32_t flags) {
    std::memset(g_ram + S, 0, 0x30);
    W(S, 0);
    W(S + 4, 0);
    W(S + 8, flags);
    name(n);
    return call(2);
}

/** The card folder of every case, on the fake disk. */
static const std::string card = "/cards";

/** Mounts a new card in slot one. */
static void new_card() {
    CHECK(mc_set_dir(card.c_str()));
    mc_reset_state();
}

/** The probe, the information call and the calls on files and folders. */
static void file_calls() {
    uint8_t *ram = g_ram;
    int fd = -1;
    CHECK(!mc_serve({0x80000100, 1, S, 4, RV, 4, 0, 0}));
    // init: result 0 and versions above the 0x205 and 0x206 the program wants
    call(0xfe);
    CHECK(R(RV) == 0 && R(RV + 4) > 0x205 && R(RV + 8) > 0x206);
    // get info: a PS2 card, free clusters, formatted. The end function runs.
    W(S + 4, 0);
    W(S + 8, 0);
    W(S + 0x1c, 0x3000);
    g_calls.clear();
    CHECK(call(1, 0x2dcf38) == 0);
    CHECK(R(0x3000) == 2 && R(0x3004) > 0 && R(0x3090) == 1 && g_calls.size() == 1 &&
          g_calls[0] == 0x2dcf38);
    uint32_t starting_free = R(0x3004);
    W(S + 4, 1);
    CHECK(call(1) == -10); // port 1 has no card
    W(S + 4, 0);
    W(S + 8, 1);
    CHECK(call(1) == -10); // empty slot
    // make a directory, open and write a file, close, list, read back
    CHECK(card_open("/BESLUS-TEST", 0x40) == 0);
    CHECK(card_open("/BESLUS-TEST", 0x40) == 0); // already there
    fd = card_open("/BESLUS-TEST/data", 0x203);
    CHECK(fd >= 0);
    std::memcpy(ram + 0x5000, "0123456789abcdefghij", 20);
    // a write of 20 bytes at an address with a 16 byte head: head 3 bytes inline, then 17 at the
    // aligned address
    std::memset(ram + S, 0, 0x30);
    W(S, (uint32_t)fd);
    W(S + 0x14, 3);
    std::memcpy(ram + S + 0x20, "012", 3);
    W(S + 0xc, 17);
    W(S + 0x18, 0x5003);
    CHECK(call(6) == 20);
    W(S, (uint32_t)fd);
    CHECK(call(3) == 0);
    CHECK(call(3) < 0); // closed already
    std::memset(ram + S, 0, 0x30);
    W(S + 0x1c, 0x3000);
    CHECK(call(1) == 0 && R(0x3004) < starting_free);
    // get dir with a wildcard
    std::memset(ram + S, 0, 0x30);
    W(S, 0);
    W(S + 4, 0);
    W(S + 8, 0);
    W(S + 0xc, 8);
    W(S + 0x10, 0x6000);
    name("/BESLUS-TEST/*");
    CHECK(call(0xd) == 1);
    CHECK(std::strcmp((char *)ram + 0x6020, "data") == 0 && R(0x6010) == 20 &&
          (ram[0x6014] | (ram[0x6015] << 8)) == 0x8497);
    name("/*");
    CHECK(call(0xd) == 1);
    CHECK(std::strcmp((char *)ram + 0x6020, "BESLUS-TEST") == 0 && ram[0x6014] == 0x27);
    name("/NOPE*");
    CHECK(call(0xd) == 0);
    // read back in two reads with a seek
    fd = card_open("/BESLUS-TEST/data", 1);
    CHECK(fd >= 0);
    std::memset(ram + S, 0, 0x30);
    W(S, (uint32_t)fd);
    W(S + 0x10, 5);
    W(S + 0x14, 0);
    CHECK(call(4) == 5);
    W(S, (uint32_t)fd);
    W(S + 0xc, 8);
    W(S + 0x18, 0x7000);
    W(S + 0x1c, 0x7100);
    W(0x7100, 9);
    g_calls.clear();
    CHECK(call(5, 0x2dcba8) == 8);
    CHECK(std::memcmp(ram + 0x7000, "56789abc", 8) == 0 && R(0x7100) == 0 && g_calls.size() == 1);
    W(S, (uint32_t)fd);
    W(S + 0x10, 0);
    W(S + 0x14, 2);
    CHECK(call(4) == 20);
    W(S, (uint32_t)fd);
    CHECK(call(3) == 0);
    // change directory, then a relative open
    std::memset(ram + S, 0, 0x30);
    W(S + 0x10, 0x7200);
    name("/BESLUS-TEST");
    CHECK(call(0xc, 0x2dd1c0) == 0);
    CHECK(std::strcmp((char *)ram + 0x7200, "/BESLUS-TEST") == 0);
    fd = card_open("data", 1);
    CHECK(fd >= 0);
    W(S, (uint32_t)fd);
    call(3);
    name("/NODIR");
    W(S + 0x10, 0x7200);
    CHECK(call(0xc) < 0);
    // Rename and metadata update persist in the directory entry.
    std::memset(ram + S, 0, 0x500);
    name("/BESLUS-TEST/data");
    W(S + 0x10, 0x7400);
    std::strcpy((char *)ram + 0x7400, "/BESLUS-TEST/renamed");
    CHECK(call(0x13) == 0);
    name("/BESLUS-TEST/renamed");
    W(S + 0x8, 7);
    W(S + 0x10, 0x7500);
    std::memset(ram + 0x7500, 0, 64);
    const uint8_t dates[] = {0, 12, 30, 10, 5, 6, 0xe8, 7, 0, 13, 31, 11, 5, 6, 0xe9, 7};
    std::memcpy(ram + 0x7500, dates, sizeof dates);
    uint16_t attr = 0x8495;
    std::memcpy(ram + 0x7514, &attr, sizeof attr);
    CHECK(call(0xe) == 0);
    CHECK(card_open("/BESLUS-TEST/renamed", 2) < 0);
    name("/BESLUS-TEST/renamed");
    W(S + 0x10, 0x7500);
    attr = 0x8497;
    std::memcpy(ram + 0x7514, &attr, sizeof attr);
    W(S + 8, 1);
    CHECK(call(0xe) == 0);
    std::memset(ram + S, 0, 0x30);
    W(S + 0xc, 1);
    W(S + 0x10, 0x7600);
    name("/BESLUS-TEST/*");
    CHECK(call(0xd) == 1 && std::memcmp(ram + 0x7600, dates, sizeof dates) == 0);
    CHECK(card_open("/BESLUS-TEST/renamed", 1) >= 0);
    fd = (int)R(RV);
    W(S, (uint32_t)fd);
    CHECK(call(3) == 0);
}

/** Refused paths, deletion and the format calls. */
static void removal_and_format() {
    uint8_t *ram = g_ram;
    CHECK(card_open("/BESLUS-TEST", 0x40) == 0);
    int fd = card_open("/BESLUS-TEST/renamed", 0x203);
    CHECK(fd >= 0);
    W(S, (uint32_t)fd);
    CHECK(call(3) == 0);
    // Missing file, escape from the root, delete, free entries, and format state.
    CHECK(card_open("/BESLUS-TEST/none", 1) < 0);
    CHECK(card_open("../../etc/passwd", 1) < 0);
    std::memset(ram + S, 0, 0x30);
    name("/BESLUS-TEST");
    CHECK(call(0xf) == -6);
    name("/BESLUS-TEST/renamed");
    CHECK(call(0xf) == 0);
    CHECK(call(0xf) == -4);
    name("/BESLUS-TEST");
    CHECK(call(0xf) == 0);
    W(S + 0xc, 0x7200);
    name("/");
    CHECK(call(0x12) > 0 && R(RV + 4) > 0);
    W(S + 4, 0);
    W(S + 8, 0);
    CHECK(call(0x11) == 0);
    W(S + 0x1c, 0x3000);
    CHECK(call(1) == 0 && R(0x3090) == 0);
    CHECK(call(0x10) == 0);
    W(S + 0x1c, 0x3000);
    CHECK(call(1) == 0 && R(0x3090) == 1);
}

/** The second slot takes its own card. */
static void two_slots() {
    uint8_t *ram = g_ram;
    W(S + 0x1c, 0x3000);
    CHECK(mc_set_slots(true, true));
    W(S + 4, 1);
    CHECK(call(1) == 0 && R(0x3090) == 1);
    std::memset(ram + S, 0, 0x30);
    W(S, 1);
    W(S + 8, 0x40);
    name("/SLOT-TWO");
    CHECK(call(2) == 0);
    CHECK(dfs::test::fake_disk().text(card + "/mc1.ps2").size() == 8650752);
    CHECK(card_open("/SLOT-TWO", 1) < 0);
    W(S, 0);
    W(S + 8, 0);
    W(S + 0xc, 1);
    W(S + 0x10, 0x7600);
    name("/*");
    CHECK(call(0xd) == 0);
}

/** Ejected cards and the descriptors that name none. */
static void ejected_cards() {
    std::memset(g_ram + S, 0, 0x30);
    W(S + 0x1c, 0x3000);
    CHECK(mc_set_slots(true, true));
    CHECK(mc_set_slots(true, false));
    W(S, 0);
    W(S + 4, 1);
    W(S + 8, 0);
    CHECK(call(1) == -10);
    CHECK(mc_set_slots(false, true));
    W(S + 4, 0);
    CHECK(call(1) == -10);
    CHECK(mc_set_slots(true, false));
    W(S, 0x7fffffff);
    CHECK(call(0xa) == -4);
    CHECK(call(0x14) == 0);
    // Negative fd and closed/ejected slot fd return missing (-4).
    W(S, 0xffffffffu);
    CHECK(call(3) == -4);
    W(S, 0xffffffffu);
    CHECK(call(0xa) == -4);
    W(S, 1);
    CHECK(call(3) == -4);
}

/** A mount that fails and a function the server lacks. */
static void failed_mount() {
    auto &disk = dfs::test::fake_disk();
    // Atomic rollback in mc_set_slots when slot 1 fails to mount after slot 0 mounts.
    CHECK(mc_set_slots(false, false));
    disk.put(card + "/mc1.ps2", "corrupt");
    CHECK(!mc_set_slots(true, true));
    W(S + 4, 0);
    W(S + 8, 0);
    W(S + 0x1c, 0x3000);
    CHECK(call(1) == -10); // slot 0 rolled back cleanly
    disk.files.erase(card + "/mc1.ps2");
    CHECK(mc_set_slots(true, false));
    bool thrown = false;
    try {
        call(0x30);
    } catch (Missing &) {
        thrown = true;
    }
    CHECK(thrown);
}

int main(int argc, char **argv) {
    test_begin();
    static uint8_t ram[0x400000];
    g_ram = ram;
    CaseGroup group(argc, argv);
    const auto run = [&](const char *name, void (*body)()) {
        group.run(name, [&] {
            new_card();
            body();
            // Every file of the run is a card image in the card folder.
            for (const auto &[path, bytes] : dfs::test::fake_disk().files)
                CHECK(path.starts_with(card + "/"));
        });
    };
    run("file calls", file_calls);
    run("removal and format", removal_and_format);
    run("two slots", two_slots);
    run("ejected cards", ejected_cards);
    run("failed mount", failed_mount);
    return test_finish();
}
