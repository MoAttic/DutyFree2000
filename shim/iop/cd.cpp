// SPDX-License-Identifier: GPL-3.0-or-later
// Disc and file services for the IOP.
#include "iop/cd.h"
#include "ee/guest.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

static FILE *g_disc;

// Loose files have stable sector addresses beyond the image for the life of a mount.
struct LooseDisc {
    std::optional<dfs::ModPack> mod;
    std::filesystem::path base;
    struct Extent {
        std::string path;
        uint32_t size;
        bool override_file;
    };
    std::map<uint32_t, Extent> extents;
    std::map<std::string, uint32_t> addresses;
    uint32_t next = 1;
    // Keep only the current stream open, even for a fully extracted disc.
    dfs::Asset stream{nullptr, std::fclose};
    uint32_t current = 0;

    uint32_t read(uint32_t start, const Extent &asset, uint32_t lsn, uint32_t n, uint8_t *dst) {
        uint64_t offset = uint64_t(lsn - start) * 2048;
        std::memset(dst, 0, size_t(n) * 2048);
        if (offset >= asset.size)
            return 0;
        if (current != start) {
            stream =
                asset.override_file ? mod->lookup(asset.path) : dfs::open_asset(base, asset.path);
            current = start;
        }
        if (!stream || fseeko64(stream.get(), offset, SEEK_SET))
            return 0;
        auto bytes = std::min<uint64_t>(uint64_t(n) * 2048, asset.size - offset);
        auto count = std::fread(dst, 1, bytes, stream.get());
        return count == bytes ? (count + 2047) / 2048 : count / 2048;
    }

    bool find(const std::string &path, uint32_t *size, uint32_t *lsn, uint8_t *date) {
        auto address = addresses.find(path);
        if (address == addresses.end()) {
            auto file = mod ? mod->lookup(path) : dfs::Asset(nullptr, std::fclose);
            bool override_file = bool(file);
            if (!file && !base.empty())
                file = dfs::open_asset(base, path);
            if (!file)
                return false;
            if (fseeko64(file.get(), 0, SEEK_END))
                throw std::runtime_error("Cannot seek disc asset");
            auto length = ftello64(file.get());
            if (length < 0 || length > UINT32_MAX)
                throw std::runtime_error("Invalid disc asset size");
            auto sectors = std::max<int64_t>(1, (length + 2047) / 2048);
            if (sectors >= UINT32_MAX - next)
                throw std::runtime_error("Disc address space exhausted");
            address = addresses.emplace(path, next).first;
            extents.emplace(next, Extent{path, static_cast<uint32_t>(length), override_file});
            stream = std::move(file);
            current = next;
            next += sectors;
        }
        if (lsn)
            *lsn = address->second;
        if (size)
            *size = extents.at(address->second).size;
        if (date)
            std::memset(date, 0, 8);
        return true;
    }
};
static LooseDisc loose;
static long g_sector = 2048,
            g_user = 0; // a raw dump of 2352 byte sectors is read through its user data
static uint64_t g_file_reads = 0;
static std::string g_region;

static bool is_eu_region(const char *r) {
    if (!r || !*r)
        return false;
    std::string s(r);
    for (auto &c : s)
        c = (char)std::tolower((unsigned char)c);
    return s == "eu" || s == "pal" || s == "ec";
}

void cd_set_region(const char *region) {
    if (!region || !*region) {
        g_region.clear();
        return;
    }
    g_region = is_eu_region(region) ? "eu" : "us";
}

const char *cd_romver() {
    if (!g_region.empty())
        return g_region == "eu" ? "0200EC20040614" : "0200AC20040614";
    const char *env = std::getenv("TS_REGION");
    if (env && is_eu_region(env))
        return "0200EC20040614";
    return "0200AC20040614";
}

bool cd_open(const char *path, std::optional<dfs::ModPack> mod) {
    if (g_disc)
        std::fclose(g_disc);
    g_disc = nullptr;
    loose = {};
    loose.mod = std::move(mod);
    g_sector = 2048;
    g_user = 0;
    if (std::filesystem::is_directory(path)) {
        loose.base = path;
    } else {
        g_disc = std::fopen(path, "rb");
        if (!g_disc)
            return false;
        uint8_t h[32] = {0};
        if (std::fread(h, 1, 32, g_disc) == 32 && h[0] == 0 && h[11] == 0 && h[1] == 0xFF) {
            g_sector = 2352;
            g_user = h[15] == 1 ? 16 : 24;
        }
        if (loose.mod) {
            auto bytes = std::filesystem::file_size(path);
            if (bytes / g_sector >= UINT32_MAX - 1)
                return false;
            loose.next = static_cast<uint32_t>(bytes / g_sector + 1);
        }
    }
    if (g_region.empty()) {
        uint32_t sz = 0, lsn = 0;
        if (cd_find_file("SYSTEM.CNF", &sz, &lsn, nullptr) && sz > 0) {
            uint8_t buf[2048]{};
            if (cd_read_sectors(lsn, 1, buf) == 1) {
                std::string cnf((const char *)buf, sz < sizeof buf ? sz : sizeof buf);
                if (cnf.find("SLES_") != std::string::npos || cnf.find("PAL") != std::string::npos)
                    g_region = "eu";
                else if (cnf.find("SLUS_") != std::string::npos ||
                         cnf.find("NTSC") != std::string::npos)
                    g_region = "us";
            }
        }
    }
    return true;
}

static void zero(uint32_t a, uint32_t n) {
    if (a && n)
        std::memset(ram_ptr(a), 0, n);
}

// Reads n sectors from lsn into dst. A sector past the end of the disc is zeros. Returns the count
// read from the file.
uint32_t cd_read_sectors(uint32_t lsn, uint32_t n, uint8_t *dst) {
    if (!g_disc && loose.base.empty())
        shim_missing("cd read with no disc open");
    auto extent = loose.extents.upper_bound(lsn);
    if (extent != loose.extents.begin()) {
        const auto &[start, asset] = *std::prev(extent);
        return loose.read(start, asset, lsn, n, dst);
    }
    if (!g_disc) {
        std::memset(dst, 0, size_t(n) * 2048);
        return 0;
    }
    if (!n)
        return 0;
    // One seek and one read for the whole run. A raw image reads its frames into a scratch buffer
    // and keeps the user data of each. Sectors past the end of the image are zeros.
    ++g_file_reads;
    uint32_t got = 0;
    if (!fseeko64(g_disc, int64_t(lsn) * g_sector, SEEK_SET)) {
        if (g_sector == 2048) {
            got = uint32_t(std::fread(dst, 2048, n, g_disc));
        } else {
            static std::vector<uint8_t> frames;
            frames.resize(size_t(n) * size_t(g_sector));
            got = uint32_t(std::fread(frames.data(), size_t(g_sector), n, g_disc));
            for (uint32_t i = 0; i < got; ++i)
                std::memcpy(dst + size_t(i) * 2048,
                            frames.data() + size_t(i) * size_t(g_sector) + size_t(g_user), 2048);
        }
    }
    if (got < n)
        std::memset(dst + size_t(got) * 2048, 0, size_t(n - got) * 2048);
    return got;
}

uint64_t cd_file_reads() {
    return g_file_reads;
}

// ISO 9660 search of a path like "\\DIR\\NAME.EXT;1" or "DIR/NAME.EXT". Fills size and lsn. False
// when absent.
bool cd_find_file(const char *path, uint32_t *size, uint32_t *lsn, uint8_t *date8) {
    if (!path || (!g_disc && loose.base.empty()))
        return false;
    std::string p = path;
    if (p.compare(0, 7, "cdrom0:") == 0)
        p = p.substr(7);
    for (auto &c : p)
        if (c == '\\')
            c = '/';
    if (p.starts_with('/'))
        p.erase(0, 1);
    if (p.ends_with(";1"))
        p.resize(p.size() - 2);
    if (!dfs::valid_asset_path(p) || p.find(';') != p.npos)
        return false;
    if (loose.mod || !loose.base.empty()) {
        try {
            if (loose.find(p, size, lsn, date8))
                return true;
        } catch (const std::system_error &) {
            return false;
        }
        if (!g_disc)
            return false;
    }
    std::vector<std::string> parts;
    size_t s = 0;
    while (s <= p.size()) {
        size_t e = p.find('/', s);
        if (e == std::string::npos)
            e = p.size();
        if (e > s)
            parts.push_back(p.substr(s, e - s));
        s = e + 1;
    }
    if (parts.empty())
        return false;
    uint8_t sec[2048];
    if (cd_read_sectors(16, 1, sec) != 1 || std::memcmp(sec + 1, "CD001", 5) != 0)
        return false;
    uint32_t dlba, dlen;
    std::memcpy(&dlba, sec + 156 + 2, 4);
    std::memcpy(&dlen, sec + 156 + 10, 4);
    for (size_t pi = 0; pi < parts.size(); ++pi) {
        bool found = false;
        uint32_t nl = 0, nn = 0;
        uint8_t flags = 0, dt[8] = {0};
        for (uint32_t off = 0; off < dlen && !found; off += 2048) {
            uint8_t buf[2048];
            cd_read_sectors(dlba + off / 2048, 1, buf);
            for (uint32_t i = 0; i < 2048;) {
                uint8_t len = buf[i];
                if (!len)
                    break;
                uint8_t nlen = buf[i + 32];
                std::string nm((const char *)buf + i + 33, nlen);
                size_t sc = nm.find(';');
                if (sc != std::string::npos)
                    nm.resize(sc);
                if (nm.size() && nm.back() == '.')
                    nm.pop_back();
                std::string want = parts[pi];
                if (want.size() && want.back() == '.')
                    want.pop_back();
                bool eq = nm.size() == want.size();
                for (size_t k = 0; eq && k < nm.size(); ++k)
                    eq = std::toupper((unsigned char)nm[k]) == std::toupper((unsigned char)want[k]);
                if (eq) {
                    std::memcpy(&nl, buf + i + 2, 4);
                    std::memcpy(&nn, buf + i + 10, 4);
                    flags = buf[i + 25];
                    std::memcpy(dt, buf + i + 18, 7);
                    found = true;
                    break;
                }
                i += len;
            }
        }
        if (!found)
            return false;
        if (pi + 1 == parts.size()) {
            if (size)
                *size = nn;
            if (lsn)
                *lsn = nl;
            if (date8)
                std::memcpy(date8, dt, 8);
            return true;
        }
        if (!(flags & 2))
            return false;
        dlba = nl;
        dlen = nn;
    }
    return false;
}

// The state the servers keep. A test resets it.
static struct CdState {
    uint32_t cb_fn = 0, cb_arg = 0; // the open call on server 0x80000596
    bool inited = false;
    int fio_next = 3;
    std::map<int, uint32_t> rom_positions;
} g_cd;

void cd_reset_state() {
    g_cd = CdState();
    g_region.clear();
}
uint32_t cd_callback_fn() {
    return g_cd.cb_fn;
}

static void logn(const char *fmt, uint32_t a, uint32_t b, uint32_t c) {
    static int n = 0;
    if (n++ < 80 || std::getenv("TS_CDLOG"))
        std::fprintf(stderr, fmt, a, b, c);
}

// 0x80000595, the N commands
static bool serve_ncmd(uint32_t fn, uint32_t send, uint32_t ssize, uint32_t recv, uint32_t rsize,
                       uint32_t endfn, uint32_t endarg) {
    switch (fn) {
    case 1: { // read: lsn, sectors, buffer, three mode bytes, head and tail block pointers
        if (ssize < 0x18)
            shim_missing("cd N read with a short send block");
        uint32_t lsn = guest::rd32(send), n = guest::rd32(send + 4), buf = guest::rd32(send + 8),
                 blk = guest::rd32(send + 0x10);
        logn("cd: read lsn %u sectors %u to 0x%08x\n", lsn, n, buf);
        cd_read_sectors(lsn, n, ram_ptr(buf));
        if (blk) {
            guest::wr32(blk, 0);
            guest::wr32(blk + 4, 0);
        } // the host moved every byte, the end function has no head or tail to copy
        guest::complete_rpc(endfn, endarg);
        return true;
    }
    case 0xf: { // read chain: entries of lsn, sectors, buffer, mode, ending at lsn 0xffffffff.
                // 0x314 bytes of send.
        uint32_t p = send, end = send + (ssize < 0x300 ? ssize : 0x300);
        while (p + 16 <= end && guest::rd32(p) != 0xFFFFFFFFu) {
            cd_read_sectors(guest::rd32(p), guest::rd32(p + 4), ram_ptr(guest::rd32(p + 8)));
            p += 16;
        }
        guest::complete_rpc(endfn, endarg);
        return true;
    }
    case 0xe:
        if (recv && rsize >= 4)
            guest::wr32(recv, 2);
        return true; // NcmdDiskReady, 2 is ready
    case 4:
        zero(recv, rsize);
        if (recv && rsize >= 4)
            guest::wr32(recv, 1);
        return true; // GetToc
    case 5:
    case 6:
    case 7:
    case 8:
        guest::complete_rpc(endfn, endarg);
        return true; // seek, standby, stop, pause
    case 9:
    case 0xd:
        if (recv && rsize >= 4)
            guest::wr32(recv, 1);
        guest::complete_rpc(endfn, endarg);
        return true; // stream, read to IOP memory
    }
    return false;
}

// 0x80000593, the S commands
static bool serve_scmd(uint32_t fn, uint32_t send, uint32_t ssize, uint32_t recv, uint32_t rsize) {
    (void)send;
    (void)ssize;
    if (!recv || rsize < 4)
        return fn == 1 || fn == 3 || fn == 4 || fn == 5 || fn == 6 || fn == 0xc || fn == 0x16 ||
               fn == 0x1a || fn == 0x22;
    zero(recv, rsize);
    switch (fn) {
    case 1: { // ReadClock: a result word, then status, second, minute, hour, pad, day, month, year
              // as BCD. A fixed time.
        static const uint8_t t[] = {1, 0, 0, 0, 0, 0x30, 0x15, 0x12, 0, 0x01, 0x03, 0x04};
        std::memcpy(ram_ptr(recv), t, rsize < sizeof t ? rsize : sizeof t);
        return true;
    }
    case 3:
        guest::wr32(recv, 0x12);
        return true; // GetDiskType: a PS2 CD
    case 4:
        guest::wr32(recv, 0);
        return true; // GetError: none
    case 5:
        guest::wr32(recv, 1);
        return true; // TrayReq: done, tray state 0 follows
    case 6:
    case 0x1a:
        guest::wr32(recv, 1);
        return true; // the library's _sceCdRI and _sceCdRM
    case 0xc:
        guest::wr32(recv, 0x0a);
        return true; // Status
    case 0x16:
        guest::wr32(recv, 1);
        return true; // Break
    case 0x22:
        guest::wr32(recv, 1);
        return true; // Mmode
    }
    return false;
}

// 0x80000597, SearchFile. Send 0x124: file block of 0x20 at 0, path at 0x20.
static bool serve_search(uint32_t fn, uint32_t send, uint32_t ssize, uint32_t recv,
                         uint32_t rsize) {
    if (fn != 0 || ssize < 0x124)
        return false;
    char path[0x101];
    std::memcpy(path, ram_ptr(send + 0x20), 0x100);
    path[0x100] = 0;
    uint32_t size = 0, lsn = 0;
    uint8_t date[8] = {0};
    bool ok = cd_find_file(path, &size, &lsn, date);
    if (ok) {
        std::memcpy(ram_ptr(send), &size, 4);
        std::memcpy(ram_ptr(send + 4), &lsn, 4);
        std::memcpy(ram_ptr(send + 8), date, 8);
        const char *nm = std::strrchr(path, '\\');
        nm = nm ? nm + 1 : (std::strrchr(path, '/') ? std::strrchr(path, '/') + 1 : path);
        char n16[16] = {};
        std::memcpy(n16, nm, std::min(std::strlen(nm), sizeof n16 - 1));
        std::memcpy(ram_ptr(send + 0x10), n16, sizeof n16);
    }
    if (recv && rsize >= 4)
        guest::wr32(recv, ok ? 1 : 0);
    return true;
}

// 0x80000001, the file I/O server. The layouts follow the client in the program.
static bool serve_fio(uint32_t fn, uint32_t send, uint32_t ssize, uint32_t recv, uint32_t rsize,
                      uint32_t endfn, uint32_t endarg) {
    auto ret = [&](int32_t v) {
        if (recv && rsize >= 4)
            guest::wr32(recv, (uint32_t)v);
    };
    switch (fn) {
    case 0: {
        // Only ROMVER belongs here. Card storage belongs to the memory card RPC server.
        if (ssize < 15 || std::memcmp(ram_ptr(send + 4), "rom0:ROMVER", 11) ||
            (ssize > 15 && *ram_ptr(send + 15))) {
            ret(-2);
            return true;
        }
        int id = g_cd.fio_next++;
        g_cd.rom_positions[id] = 0;
        ret(id);
        return true;
    }
    case 1:
        ret(g_cd.rom_positions.erase(guest::rd32(send)) ? 0 : -9);
        return true;
    case 2: {
        auto it = g_cd.rom_positions.find(guest::rd32(send));
        if (it == g_cd.rom_positions.end())
            ret(-9);
        else {
            uint32_t got = std::min(guest::rd32(send + 8), 14u - it->second);
            uint32_t block = guest::rd32(send + 12);
            std::memcpy(ram_ptr(guest::rd32(send + 4)), cd_romver() + it->second, got);
            it->second += got;
            if (block) {
                guest::wr32(block, 0);
                guest::wr32(block + 4, 0);
            }
            ret(got);
        }
        guest::complete_rpc(endfn, endarg);
        return true;
    }
    case 3:
        ret(-9);
        return true;
    case 4: {
        auto it = g_cd.rom_positions.find(guest::rd32(send));
        if (it == g_cd.rom_positions.end()) {
            ret(-9);
            return true;
        }
        uint32_t origin = guest::rd32(send + 8);
        int64_t pos = origin == 0 ? 0 : origin == 1 ? it->second : 14;
        pos += int32_t(guest::rd32(send + 4));
        it->second = std::clamp<int64_t>(pos, 0, 14);
        ret(it->second);
        return true;
    }
    }
    return false;
}

bool cd_serve(uint32_t id, uint32_t fn, uint32_t send, uint32_t ssize, uint32_t recv,
              uint32_t rsize, uint32_t endfn, uint32_t endarg) {
    bool ok;
    switch (id) {
    case 0x80000592: // init: all zero, no debug module
        if (fn != 0)
            goto missing;
        zero(recv, rsize);
        g_cd.inited = true;
        return true;
    case 0x80000596: // the callback thread: keep the call open, never fire it
        if (fn != 1)
            goto missing;
        g_cd.cb_fn = endfn;
        g_cd.cb_arg = endarg;
        return true;
    case 0x80000593:
        ok = serve_scmd(fn, send, ssize, recv, rsize);
        break;
    case 0x8000059a:
        if (fn != 0)
            goto missing;
        if (recv && rsize >= 4)
            guest::wr32(recv, 2);
        return true;
    case 0x80000595:
        ok = serve_ncmd(fn, send, ssize, recv, rsize, endfn, endarg);
        break;
    case 0x80000597:
        ok = serve_search(fn, send, ssize, recv, rsize);
        break;
    case 0x80000001:
        ok = serve_fio(fn, send, ssize, recv, rsize, endfn, endarg);
        break;
    default:
        return false; // not a CD or file server, the caller decides
    }
    if (ok)
        return true;
missing:
    char b[96];
    std::snprintf(b, sizeof b, "cd server 0x%08x function %u (0x%x) not served", id, fn, fn);
    shim_missing(b);
}
