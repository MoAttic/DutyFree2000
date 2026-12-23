// SPDX-License-Identifier: GPL-3.0-or-later
// Unit tests for multi-version region handling (ROMVER, SYSTEM.CNF detection) and PAL/NTSC audio
// vblank timing.
#include "client/snd_public.h"
#include "iop/cd.h"
#include "iop/sound.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

uint8_t *g_ram;
struct Missing : std::runtime_error {
    using std::runtime_error::runtime_error;
};
[[noreturn]] void shim_missing(const std::string &what) {
    throw Missing(what);
}
void k_call_guest(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {}

static int g_ok, g_fail;
#define CHECK(c)                                                                                   \
    do {                                                                                           \
        if (c)                                                                                     \
            ++g_ok;                                                                                \
        else {                                                                                     \
            ++g_fail;                                                                              \
            std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c);                       \
        }                                                                                          \
    } while (0)

static void dirrec(std::vector<uint8_t> &d, uint32_t lba, uint32_t size, uint8_t flags,
                   const std::string &name) {
    size_t at = d.size();
    uint8_t len = (uint8_t)(33 + name.size() + ((name.size() & 1) ? 0 : 1));
    d.resize(at + len, 0);
    d[at] = len;
    std::memcpy(&d[at + 2], &lba, 4);
    std::memcpy(&d[at + 10], &size, 4);
    d[at + 25] = flags;
    d[at + 32] = (uint8_t)name.size();
    std::memcpy(&d[at + 33], name.data(), name.size());
}

static std::string make_cnf_iso(const std::string &path, const std::string &cnf_text) {
    std::vector<uint8_t> img(20 * 2048, 0);
    uint8_t *pvd = &img[16 * 2048];
    pvd[0] = 1;
    std::memcpy(pvd + 1, "CD001", 5);
    std::vector<uint8_t> root;
    dirrec(root, 17, 2048, 2, std::string(1, '\0'));
    dirrec(root, 17, 2048, 2, std::string(1, '\1'));
    dirrec(root, 18, (uint32_t)cnf_text.size(), 0, "SYSTEM.CNF;1");
    std::memcpy(&img[17 * 2048], root.data(), root.size());
    std::memcpy(pvd + 156, root.data(), 34);
    pvd[156] = 34;
    uint32_t l = 17, n = 2048;
    std::memcpy(pvd + 156 + 2, &l, 4);
    std::memcpy(pvd + 156 + 10, &n, 4);
    std::memcpy(&img[18 * 2048], cnf_text.data(), cnf_text.size());
    FILE *f = std::fopen(path.c_str(), "wb");
    std::fwrite(img.data(), 1, img.size(), f);
    std::fclose(f);
    return path;
}

static uint32_t rd32(uint32_t a) {
    uint32_t v;
    std::memcpy(&v, g_ram + a, 4);
    return v;
}
static void wr32(uint32_t a, uint32_t v) {
    std::memcpy(g_ram + a, &v, 4);
}

static void read_romver(char out[15]) {
    const char *rom = "rom0:ROMVER";
    wr32(0x5000, 1);
    std::strcpy((char *)g_ram + 0x5004, rom);
    CHECK(cd_serve({0x80000001, 0, 0x5000, (uint32_t)(4 + std::strlen(rom) + 1), 0x2000, 4, 0, 0}));
    int fd = (int)rd32(0x2000);
    CHECK(fd >= 3);
    wr32(0x5000, (uint32_t)fd);
    wr32(0x5004, 0x6000);
    wr32(0x5008, 14);
    wr32(0x500c, 0);
    CHECK(cd_serve({0x80000001, 2, 0x5000, 0x10, 0x2000, 4, 0, 0}));
    CHECK(rd32(0x2000) == 14);
    std::memcpy(out, g_ram + 0x6000, 14);
    out[14] = 0;
    wr32(0x5000, (uint32_t)fd);
    CHECK(cd_serve({0x80000001, 1, 0x5000, 4, 0x2000, 4, 0, 0}));
}

int main(int argc, char **argv) {
    std::string work = argc > 1 ? argv[1] : "/tmp";
    static uint8_t ram[0x100000];
    g_ram = ram;

    // Explicit region selection for US and EU ROMVER.
    cd_reset_state();
    CHECK(std::strcmp(cd_romver(), "0200AC20040614") == 0);
    cd_set_region("eu");
    CHECK(std::strcmp(cd_romver(), "0200EC20040614") == 0);
    char rv[15]{};
    read_romver(rv);
    CHECK(std::strcmp(rv, "0200EC20040614") == 0);
    cd_set_region("us");
    read_romver(rv);
    CHECK(std::strcmp(rv, "0200AC20040614") == 0);

    // Disc SYSTEM.CNF auto-detection when region is unset.
    std::string eu_iso = make_cnf_iso(work + "/ver_eu.iso",
                                      "BOOT2 = cdrom0:\\SLES_500.78;1\nVER = 1.00\nVMODE = PAL\n");
    cd_reset_state();
    CHECK(cd_open(eu_iso.c_str()));
    CHECK(std::strcmp(cd_romver(), "0200EC20040614") == 0);
    read_romver(rv);
    CHECK(std::strcmp(rv, "0200EC20040614") == 0);

    std::string us_iso = make_cnf_iso(work + "/ver_us.iso",
                                      "BOOT2 = cdrom0:\\SLUS_200.90;1\nVER = 1.10\nVMODE = NTSC\n");
    cd_reset_state();
    CHECK(cd_open(us_iso.c_str()));
    CHECK(std::strcmp(cd_romver(), "0200AC20040614") == 0);

    std::remove(eu_iso.c_str());
    std::remove(us_iso.c_str());

    // PAL (50 Hz) vs NTSC (59.94 Hz) vblank audio timing.
    sound_reset_state();
    audio_reset();
    audio_init();
    CHECK(audio_vblank_ns() == 16683333ull);
    audio_set_vblank_ns(20000000ull);
    CHECK(audio_vblank_ns() == 20000000ull);
    for (int i = 0; i < 50; ++i)
        audio_vblank();
    CHECK(audio_stats().frames == 48000ull);

    audio_reset();
    audio_init();
    CHECK(audio_vblank_ns() == 16683333ull);
    audio_vblank();
    CHECK(audio_stats().frames == 800ull);

    std::printf("version_test: %d checks passed, %d failed\n", g_ok, g_fail);
    return g_fail ? 1 : 0;
}
