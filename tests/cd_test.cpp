// SPDX-License-Identifier: GPL-3.0-or-later
// Unit tests of the CD, file I/O and STREAM servers (shim/iop/cd.cpp). The disc is a small ISO 9660
// image made here. No game byte is used. The guest memory and the guest calls are stubs.
#include "dfs_check.h"
#include "fakes/fake_disk.h"
#include "iop/cd.h"
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

uint8_t *g_ram;
struct GuestCall {
    uint32_t addr, a0;
};
static std::vector<GuestCall> g_calls;
struct Missing : std::runtime_error {
    using std::runtime_error::runtime_error;
};
[[noreturn]] void shim_missing(const std::string &what) {
    throw Missing(what);
}
void k_call_guest(uint32_t addr, uint32_t a0, uint32_t, uint32_t, uint32_t) {
    g_calls.push_back({addr, a0});
}
inline uint8_t *ram_ptr(uint32_t a) {
    return g_ram + (a & 0x1FFFFFFFu);
}

static uint32_t R(uint32_t a) {
    uint32_t v;
    std::memcpy(&v, ram_ptr(a), 4);
    return v;
}
static void W(uint32_t a, uint32_t v) {
    std::memcpy(ram_ptr(a), &v, 4);
}
static bool missing(uint32_t id, uint32_t fn) {
    try {
        cd_serve({id, fn, 0x1000, 0x20, 0x2000, 0x20, 0, 0});
    } catch (Missing &) {
        return true;
    }
    return false;
}

static void dirrec(std::vector<uint8_t> &d, uint32_t lba, uint32_t size, uint8_t flags,
                   const std::string &name) {
    size_t at = d.size();
    uint8_t len = (uint8_t)(33 + name.size() + ((name.size() & 1) ? 0 : 1));
    d.resize(at + len, 0);
    d[at] = len;
    std::memcpy(&d[at + 2], &lba, 4);
    std::memcpy(&d[at + 10], &size, 4);
    d[at + 18] = 104;
    d[at + 19] = 1;
    d[at + 20] = 2;
    d[at + 25] = flags;
    d[at + 32] = (uint8_t)name.size();
    std::memcpy(&d[at + 33], name.data(), name.size());
}

// sector 16 volume descriptor, 17 root directory, 18 directory PAK, 20 and 21 a file of two
// sectors, 22 a small file
static std::string make_disc() {
    const std::string path = "/disc/game.iso";
    std::vector<uint8_t> img(30 * 2048, 0);
    for (size_t i = 0; i < img.size(); ++i)
        img[i] = (uint8_t)(i / 2048 + 1); // each sector filled with its own number plus one
    uint8_t *pvd = &img[16 * 2048];
    std::memset(pvd, 0, 2048);
    pvd[0] = 1;
    std::memcpy(pvd + 1, "CD001", 5);
    std::vector<uint8_t> root;
    uint32_t zero = 0;
    (void)zero;
    dirrec(root, 17, 2048, 2, std::string(1, '\0'));
    dirrec(root, 17, 2048, 2, std::string(1, '\1'));
    dirrec(root, 18, 2048, 2, "PAK");
    dirrec(root, 22, 5, 0, "SYSTEM.CNF;1");
    dirrec(root, 22, 5, 0, "LONGFILENAME.PAK;1");
    std::memset(&img[17 * 2048], 0, 2048);
    std::memcpy(&img[17 * 2048], root.data(), root.size());
    std::vector<uint8_t> pak;
    dirrec(pak, 18, 2048, 2, std::string(1, '\0'));
    dirrec(pak, 17, 2048, 2, std::string(1, '\1'));
    dirrec(pak, 20, 4096, 0, "MISC.PAK;1");
    std::memset(&img[18 * 2048], 0, 2048);
    std::memcpy(&img[18 * 2048], pak.data(), pak.size());
    std::memcpy(pvd + 156, root.data(), 34);
    pvd[156] = 34; // the root record of the descriptor
    uint32_t l = 17, n = 2048;
    std::memcpy(pvd + 156 + 2, &l, 4);
    std::memcpy(pvd + 156 + 10, &n, 4);
    dfs::test::fake_disk().put(path, {reinterpret_cast<const char *>(img.data()), img.size()});
    return path;
}

int main() {
    test_begin();
    static uint8_t ram[0x2000000];
    g_ram = ram;
    const std::string disc = make_disc();
    CHECK(cd_open(disc.c_str()));
    cd_reset_state();

    // init, answer all zero
    std::memset(ram + 0x2000, 0xAA, 16);
    CHECK(cd_serve({0x80000592, 0, 0x1000, 4, 0x2000, 16, 0, 0}));
    CHECK(R(0x2000) == 0 && R(0x200c) == 0);
    CHECK(missing(0x80000592, 1));
    // the callback thread stays open and fires nothing
    g_calls.clear();
    CHECK(cd_serve({0x80000596, 1, 0, 0, 0, 0, 0x2dde80, 0x1ff3ec8}));
    CHECK(g_calls.empty() && cd_callback_fn() == 0x2dde80);
    CHECK(missing(0x80000596, 2));
    // disk ready 2, ncmd disk ready 2
    CHECK(cd_serve({0x8000059a, 0, 0x1000, 4, 0x2000, 4, 0, 0}));
    CHECK(R(0x2000) == 2);
    CHECK(cd_serve({0x80000595, 0xe, 0, 0, 0x2000, 4, 0, 0}));
    CHECK(R(0x2000) == 2);
    // S commands
    CHECK(cd_serve({0x80000593, 3, 0, 0, 0x2000, 4, 0, 0}));
    CHECK(R(0x2000) == 0x12);
    CHECK(cd_serve({0x80000593, 4, 0, 0, 0x2000, 4, 0, 0}));
    CHECK(R(0x2000) == 0);
    CHECK(cd_serve({0x80000593, 0xc, 0, 0, 0x2000, 4, 0, 0}));
    CHECK(R(0x2000) == 0x0a);
    CHECK(cd_serve({0x80000593, 0x22, 0x1000, 4, 0x2000, 4, 0, 0}));
    CHECK(R(0x2000) == 1);
    CHECK(cd_serve({0x80000593, 5, 0x1000, 4, 0x2000, 8, 0, 0}));
    CHECK(R(0x2000) == 1 && R(0x2004) == 0);
    CHECK(cd_serve({0x80000593, 0x16, 0, 0, 0x2000, 4, 0, 0}));
    CHECK(R(0x2000) == 1);
    CHECK(cd_serve({0x80000593, 6, 0, 0, 0x2000, 16, 0, 0}));
    CHECK(R(0x2000) == 1);
    CHECK(cd_serve({0x80000593, 0x1a, 0, 0, 0x2000, 24, 0, 0}));
    CHECK(R(0x2000) == 1);
    CHECK(cd_serve({0x80000593, 1, 0, 0, 0x2000, 16, 0, 0}));
    CHECK(R(0x2000) == 1 && ram[0x2005] == 0x30 && ram[0x2006] == 0x15 && ram[0x2007] == 0x12 &&
          ram[0x2009] == 1 && ram[0x200b] == 0x04);
    CHECK(missing(0x80000593, 0x40));
    // N read: three sectors from lsn 20 into an unaligned buffer, the head block zeroed, the end
    // function run once
    g_calls.clear();
    W(0x1000, 20);
    W(0x1004, 3);
    W(0x1008, 0x100003);
    W(0x1010, 0x3000);
    W(0x3000, 77);
    W(0x3004, 88);
    CHECK(cd_serve({0x80000595, 1, 0x1000, 0x18, 0, 0, 0x2de0e8, 0x1ff4140}));
    CHECK(ram[0x100003] == 21 && ram[0x100003 + 2048] == 22 && ram[0x100003 + 3 * 2048 - 1] == 23);
    CHECK(R(0x3000) == 0 && R(0x3004) == 0);
    CHECK(g_calls.size() == 1 && g_calls[0].addr == 0x2de0e8 && g_calls[0].a0 == 0x1ff4140);
    // a read past the disc end is zeros and still served
    W(0x1000, 100);
    W(0x1004, 1);
    W(0x1008, 0x200000);
    std::memset(ram + 0x200000, 0x55, 2048);
    CHECK(cd_serve({0x80000595, 1, 0x1000, 0x18, 0, 0, 0, 0}));
    CHECK(ram[0x200000] == 0 && ram[0x2007ff] == 0);
    // short send block
    bool thrown = false;
    try {
        cd_serve({0x80000595, 1, 0x1000, 4, 0, 0, 0, 0});
    } catch (Missing &) {
        thrown = true;
    }
    CHECK(thrown);
    // read chain: two entries then the end mark
    W(0x1000, 19);
    W(0x1004, 1);
    W(0x1008, 0x300000);
    W(0x100c, 0);
    W(0x1010, 24);
    W(0x1014, 1);
    W(0x1018, 0x301000);
    W(0x101c, 0);
    W(0x1020, 0xFFFFFFFFu);
    g_calls.clear();
    CHECK(cd_serve({0x80000595, 0xf, 0x1000, 0x314, 0, 0, 0x2de0e8, 0x1}));
    CHECK(ram[0x300000] == 20 && ram[0x301000] == 25 && g_calls.size() == 1);
    // seek, standby, stop, pause finish with the end function
    for (uint32_t fn : {5u, 6u, 7u, 8u}) {
        g_calls.clear();
        CHECK(cd_serve({0x80000595, fn, 0, 0, 0, 0, 0x2de0e8, 5}));
        CHECK(g_calls.size() == 1);
    }
    CHECK(cd_serve({0x80000595, 4, 0, 12, 0x2000, 8, 0, 0}));
    CHECK(cd_serve({0x80000595, 9, 0, 0x14, 0x2000, 4, 0, 0}));
    CHECK(cd_serve({0x80000595, 0xd, 0, 0x18, 0x2000, 4, 0, 0}));
    CHECK(missing(0x80000595, 0x30));
    // search file by the library's own call: the game block at 0, the path at 0x20
    std::memset(ram + 0x4000, 0, 0x124);
    std::strcpy((char *)ram + 0x4020, "\\PAK\\MISC.PAK;1");
    W(0x4120, 0x4000);
    CHECK(cd_serve({0x80000597, 0, 0x4000, 0x124, 0x2000, 4, 0, 0}));
    CHECK(R(0x2000) == 1 && R(0x4000) == 4096 && R(0x4004) == 20);
    CHECK(std::memcmp(ram + 0x4010, "MISC.PAK;1", 10) == 0);
    std::strcpy((char *)ram + 0x4020, "LONGFILENAME.PAK;1");
    CHECK(cd_serve({0x80000597, 0, 0x4000, 0x124, 0x2000, 4, 0, 0}));
    CHECK(R(0x2000) == 1 && std::memcmp(ram + 0x4010, "LONGFILENAME.PA", 16) == 0);
    std::memset(ram + 0x4000, 0, 0x124);
    std::strcpy((char *)ram + 0x4020, "\\PAK\\NONE.PAK;1");
    CHECK(cd_serve({0x80000597, 0, 0x4000, 0x124, 0x2000, 4, 0, 0}));
    CHECK(R(0x2000) == 0);
    uint32_t sz = 0, lsn = 0;
    CHECK(cd_find_file("cdrom0:\\SYSTEM.CNF;1", &sz, &lsn, nullptr) && sz == 5 && lsn == 22);
    CHECK(!cd_find_file("\\SYSTEM.CNF\\X", nullptr, nullptr, nullptr));
    CHECK(missing(0x80000597, 3));

    // file I/O: rom0:ROMVER opens, reads 14 bytes then none, seeks, closes
    const char *rom = "rom0:ROMVER";
    W(0x5000, 1);
    std::strcpy((char *)ram + 0x5004, rom);
    CHECK(cd_serve(
        {0x80000001, 0, 0x5000, static_cast<uint32_t>(4 + std::strlen(rom) + 1), 0x2000, 4, 0, 0}));
    int fd = (int)R(0x2000);
    CHECK(fd >= 3);
    W(0x5000, (uint32_t)fd);
    W(0x5004, 0x6000);
    W(0x5008, 32);
    W(0x500c, 0x7000);
    g_calls.clear();
    CHECK(cd_serve({0x80000001, 2, 0x5000, 0x10, 0x2000, 4, 0x2d3800, 0x1ff05c0}));
    CHECK(R(0x2000) == 14 && std::memcmp(ram + 0x6000, "0200", 4) == 0 && g_calls.size() == 1);
    CHECK(cd_serve({0x80000001, 2, 0x5000, 0x10, 0x2000, 4, 0, 0}));
    CHECK(R(0x2000) == 0);
    W(0x5000, (uint32_t)fd);
    W(0x5004, 0);
    W(0x5008, 2);
    CHECK(cd_serve({0x80000001, 4, 0x5000, 12, 0x2000, 4, 0, 0}));
    CHECK(R(0x2000) == 14);
    W(0x5000, (uint32_t)fd);
    CHECK(cd_serve({0x80000001, 1, 0x5000, 4, 0x2000, 4, 0, 0}));
    CHECK(R(0x2000) == 0);
    CHECK(cd_serve({0x80000001, 1, 0x5000, 4, 0x2000, 4, 0, 0}));
    CHECK((int)R(0x2000) < 0);
    // File I/O cannot create loose memory card saves.
    W(0x5000, 0x602);
    std::strcpy((char *)ram + 0x5004, "mc0:SAVE1");
    CHECK(cd_serve({0x80000001, 0, 0x5000, 20, 0x2000, 4, 0, 0}));
    CHECK((int)R(0x2000) == -2);
    CHECK(missing(0x80000001, 9));

    // STREAM is routed by the sound server, not this CD server.
    CHECK(!cd_serve({0x534a4521, 0x8020, 0, 0, 0, 0, 0, 0}));
    // a server that is not the CD's is left to the caller
    CHECK(!cd_serve({0x80000100, 1, 0, 0, 0, 0, 0, 0}));
    CHECK(!cd_serve({0x80000701, 1, 0, 0, 0, 0, 0, 0}));

    // A contiguous load is one read of the image, not one seek and read per sector.
    {
        std::vector<uint8_t> run(8 * 2048);
        const uint64_t before = cd_file_reads();
        CHECK(cd_read_sectors(20, 8, run.data()) == 8);
        CHECK(cd_file_reads() - before == 1);
        bool sectors_ok = true;
        for (uint32_t s = 0; s < 8; ++s)
            if (run[size_t(s) * 2048] != uint8_t(s + 21) ||
                run[size_t(s) * 2048 + 2047] != uint8_t(s + 21))
                sectors_ok = false;
        CHECK(sectors_ok);
        // A run that crosses the end of the image reads what is there and gives zeros for the rest.
        std::vector<uint8_t> tail(4 * 2048, 0xEE);
        CHECK(cd_read_sectors(28, 4, tail.data()) == 2);
        CHECK(tail[2047] == 29 && tail[2048 + 2047] == 30 && tail[2 * 2048] == 0 &&
              tail[4 * 2048 - 1] == 0);
    }

    // An installed edition has no image. A built file has the sectors that it had on the disc.
    {
        std::vector<uint8_t> built(3000, 0xB1), seen(3 * 2048);
        int builds = 0;
        const auto mount = [&] {
            cd_mount({30, {{"PAK/MISC.PAK", {20, 2}}}}, {}, [&](std::string_view path) {
                builds += path == "PAK/MISC.PAK" ? 1 : 0;
                return path == "PAK/MISC.PAK" ? std::optional(built) : std::nullopt;
            });
        };
        mount();
        CHECK(cd_find_file("\\PAK\\MISC.PAK;1", &sz, &lsn, nullptr) && sz == 3000 && lsn == 20);
        CHECK(cd_find_file("PAK/MISC.PAK", &sz, &lsn, nullptr) && lsn == 20 && builds == 1);
        CHECK(cd_read_sectors(20, 2, seen.data()) == 2);
        CHECK(seen[0] == 0xB1 && seen[2999] == 0xB1 && seen[3000] == 0 && seen[4095] == 0);
        // Nothing else is there, and a read of it is named. Zeros would let the guest wait for
        // ever.
        CHECK(!cd_find_file("SYSTEM.CNF", &sz, &lsn, nullptr));
        CHECK(cd_read_sectors(16, 0, seen.data()) == 0);
        std::string why;
        try {
            cd_read_sectors(16, 1, seen.data());
        } catch (const Missing &e) {
            why = e.what();
        }
        CHECK(why.find("sector 16") != std::string::npos);
        // One that needs more sectors goes behind the disc.
        built.resize(5000, 0xB1);
        mount();
        CHECK(cd_find_file("PAK/MISC.PAK", &sz, &lsn, nullptr) && sz == 5000 && lsn == 31);
        CHECK(cd_read_sectors(lsn + 2, 1, seen.data()) == 1 && seen[903] == 0xB1 && seen[904] == 0);
        // An image that is opened next has none of it.
        CHECK(cd_open(disc.c_str()) && cd_read_sectors(20, 1, seen.data()) == 1 && seen[0] == 21);
        CHECK(cd_find_file("PAK/MISC.PAK", &sz, &lsn, nullptr) && sz == 4096 && lsn == 20);
    }

    // Nothing wrote to the disk: the image is still the only file.
    CHECK(dfs::test::fake_disk().files.size() == 1);
    return test_finish();
}
