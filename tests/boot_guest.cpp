// SPDX-License-Identifier: GPL-3.0-or-later
// Synthetic function table for exercising the real executable startup without a disc.
#include "client/in_events.h"
#include "client/in_public.h"
#include "client/snd_public.h"
#include "gs/gs_state.h"
#include "ps2_runtime.h"
#include "renderer/r_public.h"
#include "shim.h"
#include "sys/sys_report.h"
#include <algorithm>
#include <cstdio>

// Keys on one looping voice with a level of 512 and lets the kernel deliver fields for a while.
static void play_a_tone() {
    uint8_t blocks[32]{4, 4};
    std::fill_n(blocks + 2, 14, 0x22);
    std::copy_n(blocks, 16, blocks + 16);
    blocks[17] = 3;
    sound_spu_write(0, blocks, sizeof blocks);
    constexpr SoundCommand queue[] = {{1, 0x0980, 0x3fff}, {1, 0x0a80, 0x3fff}, {1, 0x0000, 0x3fff},
                                      {1, 0x0100, 0x3fff}, {1, 0x0200, 0x1000}, {1, 0x0300, 0x8000},
                                      {1, 0x0400, 0xc020}, {2, 0x1500, 1}};
    for (const auto &entry : queue)
        sound_command(entry.type, entry.reg, entry.value);
    constexpr uint64_t run_ns = 200000000;
    for (const uint64_t end = k_now_ns() + run_ns; k_now_ns() < end;)
        k_checkpoint();
}

// Writes one GS register through the GIF, as a packet of the guest does.
static void reg(int id, uint64_t value) {
    const uint64_t packet[] = {1ull << 60 | 0x8001, 0xE, value, static_cast<uint64_t>(id)};
    gif_write(reinterpret_cast<const uint8_t *>(packet), 2, 3);
}

// A vertex position in pixels.
static uint64_t at(uint64_t x, uint64_t y) {
    return x << 4 | y << 20;
}

// Draws a picture of 640 by 448 with a clear, a shaded triangle, a blended and a fogged sprite, and
// shows it for a while.
static void draw_a_picture() {
    reg(R_FRAME_1, 10ull << 16);
    reg(R_ZBUF_1, 0x100 | 1ull << 32);
    reg(R_SCISSOR_1, 639ull << 16 | 447ull << 48);
    reg(R_COLCLAMP, 1);
    reg(R_ALPHA_1, 0 | 1ull << 2 | 0ull << 4 | 1ull << 6); // the source over by its alpha
    reg(R_FOGCOL, 0x40C020);
    reg(R_PRIM, 6);
    reg(R_RGBAQ, 0x80604020);
    reg(R_XYZ2, at(0, 0));
    reg(R_XYZ2, at(640, 448));
    reg(R_PRIM, 3 | 1 << 3);
    const uint64_t corners[][2] = {
        {0x800000FF, at(40, 400)}, {0x8000FF00, at(320, 40)}, {0x80FF0000, at(600, 400)}};
    for (const auto &[color, position] : corners) {
        reg(R_RGBAQ, color);
        reg(R_XYZ2, position);
    }
    reg(R_PRIM, 6 | 1 << 6);
    reg(R_RGBAQ, 0x40FFFFFF);
    reg(R_XYZ2, at(100, 100));
    reg(R_XYZ2, at(300, 300));
    reg(R_PRIM, 6 | 1 << 5);
    reg(R_RGBAQ, 0x80FFFFFF);
    reg(R_XYZF2, at(400, 100) | 0x80ull << 56);
    reg(R_XYZF2, at(500, 200) | 0x80ull << 56);
    gs_priv_write(0x0000, 0x66);                  // PMODE
    gs_priv_write(0x0020, 3);                     // SMODE2, interlaced frames
    gs_priv_write(0x0090, 10ull << 9);            // DISPFB2
    gs_priv_write(0x00a0, 0x001bf9ff018322a4ull); // DISPLAY2, 640 by 448
    constexpr uint64_t shown_fields = 40;         // the runner saves every fifteenth
    while (k_vblank_count() < shown_fields)
        k_checkpoint();
}

// Moves a key and gives the pad two fields later. The guest runs inside a tick, so the main loop
// pumps the key before the next one, and that one writes the pad.
static uint16_t pad_after(int scancode, bool down) {
    host_input().key(scancode, down);
    for (const uint64_t end = k_vblank_count() + 2; k_vblank_count() < end;)
        k_checkpoint();
    return pad_held(~0ull);
}

static void entry(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    if (ram[4] == '#') {
        draw_a_picture();
        // With a window the space bar goes through the main loop, the Input plugin, the engine and
        // the game module to the pad. The runner looks for the line.
        constexpr int space = 44;
        constexpr uint16_t cross = 1u << 14;
        if (dfs::renderer::display_open() && pad_after(space, true) == cross &&
            pad_after(space, false) == 0)
            dfs_write_text(stderr, "guest: the pad heard the key\n");
        return;
    }
    if (ram[4] == '+') {
        play_a_tone();
        return;
    }
    if (ctx->pc != 4 || ram[4] != 42 || ram != rt->rdram)
        rt->exitCode = 3;
}

PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[] = {entry};
const uint32_t g_ps2RecompiledFunctionTableBase = 4;
const uint32_t g_ps2RecompiledFunctionTableEnd = 8;
