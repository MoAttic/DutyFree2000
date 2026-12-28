// SPDX-License-Identifier: GPL-3.0-or-later
// Unit tests of the pad server (shim/iop/pad.cpp). The guest memory is a stub. The layout checked
// here is the one the program's own pad library reads: two halves of 0x80 bytes, newest half by the
// higher frame counter at +0x58.
#include "dfs_check.h"
#include "iop/pad.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

uint8_t *g_ram;
void (*k_tick_hook)() = nullptr;
static uint64_t g_v;
uint64_t k_vblank_count() {
    return g_v;
}
static std::string g_missing;
[[noreturn]] void shim_missing(const std::string &what) {
    g_missing = what;
    throw 1;
}
static uint32_t R(uint32_t a) {
    uint32_t v;
    std::memcpy(&v, g_ram + a, 4);
    return v;
}
static void W(uint32_t a, uint32_t v) {
    std::memcpy(g_ram + a, &v, 4);
}
// what scePadRead does: the half with the higher counter, its length at +0x60, its data at +0
static int pad_read(uint32_t buf, uint8_t *out) {
    uint32_t f0 = R(buf + 0x58), f1 = R(buf + 0xd8);
    uint32_t half = buf + (f0 < f1 ? 0x80 : 0);
    uint32_t len = R(half + 0x60);
    std::memcpy(out, g_ram + half, len);
    return (int)len;
}
static uint32_t newest(uint32_t buf) {
    return buf + (R(buf + 0x58) < R(buf + 0xd8) ? 0x80 : 0);
}

// Gives the guest the host pads of this field, as a step of the simulation does.
static void feed() {
    for (unsigned player = 0; player < kGuestPlayers; ++player)
        pad_feed(player, {pad_connected(player), pad_input(g_v, player)});
}
static bool serve(const IopCall &call) {
    feed();
    return pad_serve(call);
}
static void tick() {
    feed();
    pad_tick();
}

/** The turn of the view waits beside the pad for the tick of its player, which takes it once. */
static void looks_wait_for_the_player() {
    PadInput input;
    input.look = {100, -7};
    for (unsigned player = 0; player < kGuestPlayers; ++player) {
        pad_feed(player, {player < 2, input});
    }
    pad_feed(0, {true, input});
    CHECK((pad_take_look(0) == LookTurn{200, -14}) && pad_take_look(0) == LookTurn{});
    // Without a multitap the second controller is the first slot of the second port.
    CHECK(pad_player(4) == 1 && pad_player(1) == kGuestPlayers && pad_player(8) == kGuestPlayers);
    CHECK((pad_take_look(4) == LookTurn{100, -7}) && pad_take_look(1) == LookTurn{});
    pad_feed(0, {true, input});
    pad_drop_looks();
    CHECK(pad_take_look(0) == LookTurn{});
    // A turn that no player takes for long is dropped.
    pad_feed(0, {true, input});
    for (int field = 0; field < 9; ++field) {
        pad_feed(0, {true, {}});
    }
    CHECK(pad_take_look(0) == LookTurn{});
}

static int test_main() {
    static uint8_t ram[0x100000];
    g_ram = ram;
    CHECK(pad_init("10:5:start,12:20:cross+up,100:1:l1") == 3);
    CHECK(k_tick_hook == pad_tick);
    looks_wait_for_the_player();
    CHECK(pad_held(9) == 0 && pad_held(10) == 0x8 && pad_held(14) == (0x8 | 0x4000 | 0x10) &&
          pad_held(15) == (0x4000 | 0x10) && pad_held(32) == 0 && pad_held(100) == 0x400);
    CHECK(pad_init("bad,1:2:nobutton,3:4") == 0);
    for (const char *window : std::initializer_list<const char *>{nullptr, "", "0"}) {
        CHECK(pad_init(nullptr, window) > 0 && pad_held(800) == 8);
        CHECK(pad_init("", window) == 0 && pad_held(800) == 0);
    }
    CHECK(pad_init(nullptr, "1") == 0);
    CHECK(pad_held(800) == 0 && pad_held(960) == 0 && pad_held(2500) == 0);
    CHECK(pad_init(nullptr, "yes") == 0);
    CHECK(pad_init("800:1:cross", "1") == 1 && pad_held(800) == 0x4000);
    CHECK(pad_init("5:3:cross+lx=32+ry=240") == 1);

    // not our server
    CHECK(!serve({0x80000592, 1, 0, 0, 0, 0}));
    // init, module version, slot count
    W(0x1000, 0x10);
    CHECK(serve({0x80000100, 1, 0x1000, 0x80, 0x1000, 0x80}));
    CHECK(R(0x100c) == 1);
    W(0x1000, 0x0f);
    serve({0x80000100, 1, 0x1000, 0x80, 0x1000, 0x80});
    CHECK(R(0x100c) == 1);
    W(0x1000, 0x12);
    serve({0x80000100, 1, 0x1000, 0x80, 0x1000, 0x80});
    CHECK(R(0x100c) >= 0x204);
    W(0x1000, 0xd);
    W(0x1004, 0);
    serve({0x80000100, 1, 0x1000, 0x80, 0x1000, 0x80});
    CHECK(R(0x100c) == 1);
    W(0x1000, 0xc);
    serve({0x80000100, 1, 0x1000, 0x80, 0x1000, 0x80});
    CHECK(R(0x100c) == 2);
    // open port 0 slot 0 with a buffer at 0x4000
    g_v = 0;
    W(0x1000, 1);
    W(0x1004, 0);
    W(0x1008, 0);
    W(0x1010, 0x4000);
    CHECK(serve({0x80000100, 1, 0x1000, 0x80, 0x1000, 0x80}));
    CHECK(R(0x100c) == 1 && R(0x1014) != 0);
    uint8_t d[32];
    int n = pad_read(0x4000, d);
    uint32_t half = newest(0x4000);
    CHECK(n == 32 && d[0] == 0 && d[1] == 0x79 && d[2] == 0xff && d[3] == 0xff && d[4] == 0x80 &&
          d[7] == 0x80);
    CHECK(g_ram[half + 0x70] == 6 && g_ram[half + 0x71] == 0 && g_ram[half + 0x72] == 1 &&
          g_ram[half + 0x64] == 2 && g_ram[half + 0x65] == 0x79 && g_ram[half + 0x68] == 2 &&
          g_ram[half + 0x69] == 1 && g_ram[half + 0x6a] == 0);
    CHECK(g_ram[half + 0x50] == 4 && g_ram[half + 0x51] == 0 && g_ram[half + 0x52] == 7 &&
          g_ram[half + 0x53] == 0);
    // a second slot and port 1 stay disconnected: state 0
    W(0x1000, 1);
    W(0x1004, 1);
    W(0x1008, 0);
    W(0x1010, 0x5000);
    serve({0x80000100, 1, 0x1000, 0x80, 0x1000, 0x80});
    CHECK(g_ram[newest(0x5000) + 0x70] == 0);
    W(0x1000, 1);
    W(0x1004, 1);
    W(0x1008, 2);
    W(0x1010, 0x8000);
    serve({0x80000100, 1, 0x1000, 0x80, 0x1000, 0x80});
    CHECK(g_ram[newest(0x8000) + 0x70] == 0);
    W(0x1000, 0xe);
    W(0x1004, 1);
    W(0x1008, 2);
    serve({0x80000100, 1, 0x1000, 0x80, 0x1000, 0x80});
    // Scripted digital and analog values are visible in the next pad sample.
    uint32_t before = std::max(R(0x4058), R(0x40d8));
    g_v = 4;
    tick();
    n = pad_read(0x4000, d);
    CHECK(d[2] == 0xff && d[3] == 0xff);
    g_v = 5;
    tick();
    n = pad_read(0x4000, d);
    CHECK(d[2] == 0xff && d[3] == 0xbf && d[6] == 32 && d[5] == 240 && d[18] == 0xff);
    g_v = 8;
    tick();
    n = pad_read(0x4000, d);
    CHECK(d[2] == 0xff && d[3] == 0xff);
    CHECK(std::max(R(0x4058), R(0x40d8)) == before + 3);
    // Host state combines with scripted state and independently drives sticks (live axis overrides
    // script).
    pad_init("20:5:start+l1+lx=40");
    g_v = 20;
    tick();
    pad_read(0x4000, d);
    CHECK(d[2] == 0xf7 && d[3] == 0xfb && d[6] == 40);
    // the two halves are written one after the other
    uint32_t h1 = newest(0x4000);
    tick();
    CHECK(newest(0x4000) != h1);
    pad_host_button(14, true);
    pad_host_axis(2, 12);
    g_v = 21;
    tick();
    pad_read(0x4000, d);
    CHECK(d[2] == 0xf7 && d[3] == 0xbb && d[6] == 12);
    pad_host_clear();
    g_v = 22;
    tick();
    pad_read(0x4000, d);
    CHECK(d[2] == 0xf7 && d[3] == 0xfb && d[6] == 40);
    // Mode, actuator, info and read/state commands return their documented values.
    W(0x1000, 6);
    serve({0x80000100, 1, 0x1000, 0x80, 0x1000, 0x80});
    CHECK(R(0x1014) == 0);
    W(0x1000, 7);
    serve({0x80000100, 1, 0x1000, 0x80, 0x1000, 0x80});
    CHECK(R(0x1014) == 1);
    W(0x1000, 8);
    serve({0x80000100, 1, 0x1000, 0x80, 0x1000, 0x80});
    CHECK(R(0x1014) == 0);
    W(0x1000, 9);
    serve({0x80000100, 1, 0x1000, 0x80, 0x1000, 0x80});
    CHECK(R(0x100c) == 0xffff);
    W(0x1000, 0xa);
    W(0x1004, 0);
    W(0x1008, 0);
    serve({0x80000100, 1, 0x1000, 0x80, 0x1000, 0x80});
    CHECK(R(0x1010) == 1);
    W(0x1000, 0xb);
    W(0x1004, 0);
    W(0x1008, 0);
    serve({0x80000100, 1, 0x1000, 0x80, 0x1000, 0x80});
    CHECK(R(0x101c) == 1);
    W(0x1000, 0x11);
    W(0x1004, 0);
    W(0x1008, 0);
    serve({0x80000100, 1, 0x1000, 0x80, 0x1000, 0x80});
    CHECK(R(0x100c) == 1);
    W(0x1100, 0);
    CHECK(serve({0x80000901, 1, 0x1100, 0x80, 0x1100, 0x80}));
    CHECK(R(0x1104) == 1);
    CHECK(serve({0x80000902, 1, 0x1100, 0x80, 0x1100, 0x80}));
    CHECK(R(0x1104) == 1);
    CHECK(serve({0x80000903, 1, 0x1100, 0x80, 0x1100, 0x80}));
    CHECK(R(0x1104) == 0);
    CHECK(serve({0x800009fe, 1, 0x1100, 0x80, 0x1100, 0x80}));
    CHECK(R(0x1104) == 0);
    CHECK(serve({0x800009ff, 1, 0x1100, 0x80, 0x1100, 0x80}));
    CHECK(R(0x1104) == 1);
    W(0x1000, 1);
    W(0x1004, 0);
    W(0x1008, 0);
    W(0x1010, 0x9000);
    CHECK(serve({0x80000101, 1, 0x1000, 0x80, 0x1000, 0x80}));
    CHECK(g_ram[newest(0x9000) + 0x70] == 0);
    W(0x1000, 0x11);
    W(0x1004, 0);
    W(0x1008, 0);
    CHECK(serve({0x80000101, 1, 0x1000, 0x80, 0x1000, 0x80}));
    CHECK(R(0x100c) == 0);
    W(0x1000, 0xe);
    W(0x1004, 0);
    W(0x1008, 0);
    CHECK(serve({0x80000101, 1, 0x1000, 0x80, 0x1000, 0x80}));
    W(0x1000, 0xfeed);
    bool missing = false;
    try {
        serve({0x80000100, 1, 0x1000, 0x80, 0x1000, 0x80});
    } catch (...) {
        missing = true;
    }
    CHECK(missing && g_missing == "pad command 65261 is unsupported");
    // close stops the writes
    W(0x1000, 0xe);
    W(0x1004, 0);
    W(0x1008, 0);
    serve({0x80000100, 1, 0x1000, 0x80, 0x1000, 0x80});
    uint32_t keep = std::max(R(0x4058), R(0x40d8));
    tick();
    CHECK(std::max(R(0x4058), R(0x40d8)) == keep);
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
