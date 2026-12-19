// SPDX-License-Identifier: GPL-3.0-or-later
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

uint8_t *g_ram;
static std::vector<uint32_t> g_calls;
struct Missing : std::runtime_error {
    using std::runtime_error::runtime_error;
};
[[noreturn]] void shim_missing(const std::string &s) {
    throw Missing(s);
}
void k_call_guest(uint32_t a, uint32_t, uint32_t, uint32_t, uint32_t) {
    g_calls.push_back(a);
}
#include "iop/sound.h"

static unsigned checks, failures;
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(x)) {                                                                                \
            ++failures;                                                                            \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x);                      \
        }                                                                                          \
    } while (0)
static uint32_t rd(uint32_t a) {
    uint32_t v;
    std::memcpy(&v, g_ram + a, 4);
    return v;
}
static void wr(uint32_t a, uint32_t v) {
    std::memcpy(g_ram + a, &v, 4);
}
// sceSdRemote sends a 64-byte buffer at 0x1000 with word 0 as self-pointer and args at +4..+24,
// sharing send and recv.
static bool sd_call(uint32_t fn, uint32_t a0 = 0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0,
                    uint32_t a4 = 0) {
    wr(0x1000, 0x1000);
    wr(0x1004, a0);
    wr(0x1008, a1);
    wr(0x100c, a2);
    wr(0x1010, a3);
    wr(0x1014, a4);
    return sound_serve(0x80000701, fn, 0x1000, 64, 0x1000, 16, 0, 0);
}
static bool stream_call(uint32_t fn, uint32_t send = 0x1000, uint32_t ssize = 16,
                        uint32_t recv = 0x1000, uint32_t rsize = 64) {
    return sound_serve(0x534a4521, fn, send, ssize, recv, rsize, 0, 0);
}

int main() {
    std::vector<uint8_t> ram(1 << 20);
    g_ram = ram.data();
    sound_reset_state();
    CHECK(sd_call(0x8000, 0));
    CHECK(sd_call(0x8010, 0xb80, 0x55aa));
    CHECK(sound_register(0, 0xb80) == 0x55aa);
    CHECK(sd_call(0x8020, 0xb80));
    CHECK(rd(0x1000) == 0x55aa);
    CHECK(sd_call(0x8010, 0xb81, 0x1234));
    CHECK(sound_register(1, 0xb81) == 0x1234);

    // Batch DMA to IOP heap address 0x00240000: voice param write, SSA write, key-on (0x1500),
    // key-off (0x1600).
    uint8_t batch[24]{};
    auto put_batch = [&](unsigned idx, uint16_t cmd, uint16_t reg, uint32_t val) {
        std::memcpy(batch + idx * 8, &cmd, 2);
        std::memcpy(batch + idx * 8 + 2, &reg, 2);
        std::memcpy(batch + idx * 8 + 4, &val, 4);
    };
    put_batch(0, 1, 0x0204, 0x1000);  // voice 2 pitch on core 0
    put_batch(1, 3, 0x2044, 0x12000); // voice 2 SSA on core 0
    put_batch(2, 2, 0x1500, 0x4);     // key-on voice 2 on core 0
    sound_iop_write(0x00240000, batch, sizeof batch);
    CHECK(sd_call(0x80b0, 0x00240000, 0, 3));
    CHECK(sound_voice_keys(0) == 0x4);
    CHECK(sound_register(0, 0x0204) == 0x1000);
    CHECK(sound_register(0, 0x2044) == 0x12000);
    CHECK(sound_voice(0, 2).pitch == 0x1000);
    CHECK(sound_voice(0, 2).ssa == 0x12000);
    CHECK(sound_voice(0, 2).voll == 0);
    CHECK(sd_call(0x8040, 0x1500));
    CHECK(rd(0x1000) == 0x4);

    put_batch(0, 2, 0x1600, 0x4); // key-off voice 2 on core 0
    sound_iop_write(0x00240000, batch, 8);
    CHECK(sd_call(0x80b0, 0x00240000, 0, 1));
    CHECK(sound_voice_keys(0) == 0);

    // sceSdSetSwitch key-off for core 0 and core 1 (0x1600 / 0x1601)
    put_batch(0, 2, 0x1501, 0x8);
    sound_iop_write(0x00240000, batch, 8);
    CHECK(sd_call(0x80b0, 0x00240000, 0, 1));
    CHECK(sound_voice_keys(1) == 0x8);
    CHECK(sd_call(0x8030, 0x1601, 0xffffff));
    CHECK(sound_voice_keys(1) == 0);

    // Core attributes, addresses, voice transfer, effect attr, callback init
    CHECK(sd_call(0x8050, 0x1d01, 0x1dffff));
    CHECK(sound_register(1, 0x1d01) == 0x1dffff);
    CHECK(sd_call(0x8060, 0x1d01));
    CHECK(rd(0x1000) == 0x1dffff);
    CHECK(sd_call(0x8070, 10, 2048));
    CHECK(sd_call(0x8080, 10));
    CHECK(rd(0x1000) == 2048);
    CHECK(sd_call(0x80d0, 1, 0, 0x200000, 0x5000, 0x400));
    CHECK(sound_spu_address() == 0x5400);
    CHECK(rd(0x1000) == 0x400);
    CHECK(sd_call(0x80f0, 1, 1));
    CHECK(rd(0x1000) == 0);
    std::memset(g_ram + 0x2000, 0x33, 64);
    CHECK(sound_serve(0x80000701, 0x8130, 0x2000, 64, 0x1000, 64, 0, 0));
    CHECK(sound_serve(0x80000701, 0x8140, 0x2000, 64, 0x3000, 64, 0, 0));
    CHECK(g_ram[0x3000] == 0x33);
    CHECK(sd_call(0xe620, 0));

    // STREAM module 0x534a4521 (send == recv == 0x1000 for non-open calls)
    const char track[] = "cdrom0:\\MUSIC\\1015.MSC;1";
    std::memcpy(g_ram + 0x4000, track, sizeof track);
    wr(0x1000, 0);
    CHECK(stream_call(0x7ff0));
    wr(0x1000, 0x60000);
    CHECK(stream_call(0x8000));
    CHECK(stream_call(0x8020, 0x4000, 64, 0x1000, 64));
    CHECK(std::strcmp(sound_stream_track(), track) == 0);
    wr(0x1000, 0);
    CHECK(stream_call(0x80));
    wr(0x1000, 1);
    CHECK(stream_call(0x81));
    wr(0x1000, 0);
    CHECK(stream_call(0x8050));
    CHECK(sound_stream_playing());
    wr(0x1000, 0);
    CHECK(stream_call(0x80e0));
    CHECK(rd(0x1000) == 20480);
    wr(0x1000, 0);
    CHECK(stream_call(0x8070));
    CHECK(sound_stream_state() == 1);
    wr(0x1000, 0);
    CHECK(stream_call(0x80e0));
    CHECK(rd(0x1000) == 0);
    wr(0x1000, 0);
    CHECK(stream_call(0x8060));
    CHECK(sound_stream_playing());
    wr(0x1000, 0x12345678);
    CHECK(stream_call(0xb0));
    CHECK(sound_stream_volume() == 0x12345678);
    wr(0x1000, 0x0f000f00);
    CHECK(stream_call(0xc0));
    CHECK(sound_stream_volume() == 0x0f000f00);
    wr(0x1000, 0);
    CHECK(stream_call(0x80f0));
    CHECK(sound_stream_state() == 0 && sound_stream_track()[0] == 0);
    wr(0x1000, 0);
    CHECK(stream_call(0x30));

    bool missing = false;
    try {
        sd_call(0x1234);
    } catch (const Missing &) {
        missing = true;
    }
    CHECK(missing);
    CHECK(!sound_serve(0x12345678, 1, 0, 0, 0, 0, 0, 0));
    std::printf("sound_test: %u checks passed, %u failed\n", checks, failures);
    return failures ? 1 : 0;
}
