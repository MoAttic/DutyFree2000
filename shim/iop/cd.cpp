// SPDX-License-Identifier: GPL-3.0-or-later
// Disc and file services for the IOP.
#include "iop/cd.h"
#include "ee/guest.h"
#include "ee/guest_parts.h"
#include "sys/sys_diagnostics.h"
#include "sys/sys_report.h"
#include "sys/sys_watch.h"
extern "C" {
#include <motech/text.h>
}
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

/** Sector and frame sizes of the disc formats, in bytes. */
static constexpr uint32_t kSectorBytes = 2048;
static constexpr uint32_t kRawFrameBytes = 2352;
static constexpr uint32_t kMode1UserOffsetBytes = 16;
static constexpr uint32_t kMode2UserOffsetBytes = 24;
/** Bytes read from the start of an image to tell a raw dump from a plain one. */
static constexpr size_t kRawProbeBytes = 32;
static constexpr size_t kRawSyncEndIndex = 11;
static constexpr size_t kRawModeIndex = 15;
static constexpr uint8_t kRawSyncByte = 0xFF;
static constexpr uint8_t kRawMode1 = 1;
/** Bytes of a record date in the file lookup. */
static constexpr size_t kDateBytes = 8;
/** Bytes of a date inside an ISO 9660 directory record. */
static constexpr size_t kIsoDateBytes = 7;
/** Layout of the ISO 9660 volume descriptor and directory records, in bytes. */
static constexpr uint32_t kIsoDescriptorLsn = 16;
static constexpr char kIsoMagic[] = "CD001";
static constexpr size_t kIsoMagicOffsetBytes = 1;
static constexpr size_t kIsoRootRecordOffsetBytes = 156;
static constexpr size_t kIsoLbaOffsetBytes = 2;
static constexpr size_t kIsoSizeOffsetBytes = 10;
static constexpr size_t kIsoDateOffsetBytes = 18;
static constexpr size_t kIsoFlagsOffsetBytes = 25;
static constexpr size_t kIsoNameLenOffsetBytes = 32;
static constexpr size_t kIsoNameOffsetBytes = 33;
static constexpr uint8_t kIsoDirFlag = 2;
/** Prefixes and suffixes that a disc path may carry. */
static constexpr std::string_view kCdromPrefix = "cdrom0:";
static constexpr std::string_view kVersionSuffix = ";1";
/** Region names kept by the shim. */
static constexpr const char *kRegionEu = "eu";
static constexpr const char *kRegionUs = "us";
/** ROMVER strings of the European and the American console. */
static constexpr const char *kRomverEu = "0200EC20040614";
static constexpr const char *kRomverUs = "0200AC20040614";
static constexpr uint32_t kRomverBytes = 14;
/** Lines the CD log prints before it needs the diagnostics switch. */
static constexpr int kLogLines = 80;

static FILE *g_disc;
/** Guards the image and the loose files, which the music reader thread reads beside the guest. */
static std::recursive_mutex g_disc_mutex;

/** One file of the loose disc with its path, size, sectors and origin. */
struct LooseExtent {
    std::string path;
    uint32_t size;
    uint32_t sectors;
    bool override_file;
    /** The bytes of a file that was built, which no file of the host holds. */
    std::optional<std::vector<uint8_t>> built{};
};

/** The sectors that a file takes, at least one. */
static uint32_t sectors_of(uint32_t bytes) {
    return std::max<uint32_t>(1, bytes / kSectorBytes + (bytes % kSectorBytes != 0 ? 1 : 0));
}

/** Loose files have stable sector addresses for the life of a mount. They lie beyond the disc, but
 * a built file that fits has the place that it had on it. */
struct LooseDisc {
    CdLookup files;
    /** Builds the files of an edition that has no disc. Empty for an image and for a folder. */
    CdBuild build;
    std::map<std::string, CdPlace, std::less<>> places;
    std::filesystem::path base;
    std::map<uint32_t, LooseExtent> extents;
    std::map<std::string, uint32_t> addresses;
    uint32_t next = 1;
    // Keep only the current stream open, even for a fully extracted disc.
    dfs::sys::Asset stream{nullptr, std::fclose};
    uint32_t current = 0;

    /** Reads sectors of one loose file into dst and returns the count that came from the file. */
    uint32_t read(uint32_t start, const LooseExtent &asset, uint32_t lsn, uint32_t n,
                  uint8_t *dst) {
        uint64_t offset = uint64_t(lsn - start) * kSectorBytes;
        std::memset(dst, 0, size_t(n) * kSectorBytes);
        if (offset >= asset.size) {
            return 0;
        }
        const auto bytes = static_cast<size_t>(
            std::min<uint64_t>(uint64_t(n) * kSectorBytes, asset.size - offset));
        if (asset.built) {
            std::memcpy(dst, asset.built->data() + offset, bytes);
            return static_cast<uint32_t>((bytes + kSectorBytes - 1) / kSectorBytes);
        }
        if (current != start) {
            stream =
                asset.override_file ? files(asset.path) : dfs::sys::open_asset(base, asset.path);
            current = start;
        }
        if (!stream || fseeko64(stream.get(), static_cast<int64_t>(offset), SEEK_SET)) {
            return 0;
        }
        dfs::sys::watch_touch({dst, bytes}); // the system writes into guest memory here
        auto count = std::fread(dst, 1, bytes, stream.get());
        return static_cast<uint32_t>(count == bytes ? (count + kSectorBytes - 1) / kSectorBytes
                                                    : count / kSectorBytes);
    }

    /** Takes a run of sectors behind every other file. */
    uint32_t reserve(uint32_t sectors) {
        if (sectors >= UINT32_MAX - next) {
            throw std::runtime_error("Disc address space exhausted");
        }
        return std::exchange(next, next + sectors);
    }

    /** The file that holds a sector, or null. */
    const std::pair<const uint32_t, LooseExtent> *holding(uint32_t lsn) const {
        const auto after = extents.upper_bound(lsn);
        if (after == extents.begin()) {
            return nullptr;
        }
        const auto &extent = *std::prev(after);
        return lsn - extent.first < extent.second.sectors ? &extent : nullptr;
    }

    /** Gives a built file the sectors that it had on the disc, since the guest keeps their number
     * and a recorded guest then finds the file again. One that outgrew them goes behind the disc.
     */
    std::map<std::string, uint32_t>::iterator add_built(const std::string &path,
                                                        std::vector<uint8_t> bytes) {
        const auto size = static_cast<uint32_t>(bytes.size());
        const uint32_t sectors = sectors_of(size);
        const auto place = places.find(path);
        const bool fits = place != places.end() && sectors <= place->second.sectors;
        const uint32_t start = fits ? place->second.start : reserve(sectors);
        extents.emplace(start, LooseExtent{path, size, sectors, false, std::move(bytes)});
        return addresses.emplace(path, start).first;
    }

    /** Opens a path and gives it a sector range, or returns the end iterator when it is absent. */
    std::map<std::string, uint32_t>::iterator add(const std::string &path) {
        auto file = files ? files(path) : dfs::sys::Asset(nullptr, std::fclose);
        bool override_file = bool(file);
        auto built = !file && build ? build(path) : std::nullopt;
        if (built) {
            return add_built(path, std::move(*built));
        }
        if (!file && !base.empty()) {
            file = dfs::sys::open_asset(base, path);
        }
        if (!file) {
            return addresses.end();
        }
        if (fseeko64(file.get(), 0, SEEK_END)) {
            throw std::runtime_error("Cannot seek disc asset");
        }
        auto length = ftello64(file.get());
        if (length < 0 || length > UINT32_MAX) {
            throw std::runtime_error("Invalid disc asset size");
        }
        const auto size = static_cast<uint32_t>(length);
        const uint32_t sectors = sectors_of(size);
        current = reserve(sectors);
        stream = std::move(file);
        extents.emplace(current, LooseExtent{path, size, sectors, override_file});
        return addresses.emplace(path, current).first;
    }

    /** Looks a path up and fills its size, start sector and date when the caller wants them. */
    bool find(const std::string &path, uint32_t *size, uint32_t *lsn, uint8_t *date) {
        auto address = addresses.find(path);
        if (address == addresses.end()) {
            address = add(path);
        }
        if (address == addresses.end()) {
            return false;
        }
        if (lsn) {
            *lsn = address->second;
        }
        if (size) {
            *size = extents.at(address->second).size;
        }
        if (date) {
            std::memset(date, 0, kDateBytes);
        }
        return true;
    }
};
static LooseDisc loose;
// A raw dump of 2352 byte sectors is read through its user data.
static uint32_t g_sector = kSectorBytes;
static uint32_t g_user = 0;
static uint64_t g_file_reads = 0;
static std::string g_region;

/** Tells whether a region word names the European console. */
static bool is_eu_region(const char *r) {
    if (!r || !*r) {
        return false;
    }
    std::string s(r);
    for (auto &c : s) {
        c = (char)std::tolower((unsigned char)c);
    }
    return s == kRegionEu || s == "pal" || s == "ec";
}

void cd_set_region(const char *region) {
    if (!region || !*region) {
        g_region.clear();
        return;
    }
    g_region = is_eu_region(region) ? kRegionEu : kRegionUs;
}

const char *cd_romver() {
    if (!g_region.empty() && g_region == kRegionEu) {
        return kRomverEu;
    }
    return kRomverUs;
}

/** Switches to raw frame reads when the image starts like a raw 2352 byte dump. */
static void probe_raw_image() {
    uint8_t h[kRawProbeBytes] = {0};
    const bool synced =
        std::fread(h, 1, sizeof h, g_disc) == sizeof h && h[0] == 0 && h[kRawSyncEndIndex] == 0;
    if (synced && h[1] == kRawSyncByte) {
        g_sector = kRawFrameBytes;
        g_user = h[kRawModeIndex] == kRawMode1 ? kMode1UserOffsetBytes : kMode2UserOffsetBytes;
    }
}

/** Opens an image file and reserves loose sector addresses behind it. */
static bool open_image(const char *path) {
    g_disc = dfs::sys::open_image(path).release();
    if (!g_disc) {
        return false;
    }
    probe_raw_image();
    if (loose.files) {
        // Every later read seeks first, so the place the stream is left at does not matter.
        const auto bytes = fseeko64(g_disc, 0, SEEK_END) ? -1 : ftello64(g_disc);
        if (bytes < 0 || static_cast<uint64_t>(bytes) / g_sector >= UINT32_MAX - 1) {
            return false;
        }
        loose.next = static_cast<uint32_t>(static_cast<uint64_t>(bytes) / g_sector + 1);
    }
    return true;
}

/** Forgets the last disc and every sector address of it. */
static void close_disc() {
    if (g_disc) {
        if (std::fclose(g_disc) != 0) {
            std::perror("cd: cannot close the last disc image");
        }
    }
    g_disc = nullptr;
    loose = {};
    g_sector = kSectorBytes;
    g_user = 0;
}

/** Tells whether an image, a folder or an installed edition is open. */
static bool disc_open() {
    return g_disc || loose.build || !loose.base.empty();
}

void cd_mount(CdVolume volume, CdLookup files, CdBuild build) {
    const std::lock_guard<std::recursive_mutex> lock(g_disc_mutex);
    close_disc();
    loose.files = std::move(files);
    loose.build = std::move(build);
    loose.places = std::move(volume.places);
    loose.next = volume.sectors + 1;
}

bool cd_open(const char *path, CdLookup files) {
    const std::lock_guard<std::recursive_mutex> lock(g_disc_mutex);
    close_disc();
    loose.files = std::move(files);
    if (dfs::sys::is_folder(path)) {
        loose.base = path;
    } else if (!open_image(path)) {
        return false;
    }
    return true;
}

/** Clears a span of guest memory when both the address and the size are set. */
static void zero(uint32_t a, uint32_t n) {
    if (a && n) {
        std::memset(ram_ptr(a), 0, n);
    }
}

/** Reads a run of sectors from the open image and returns how many were read. */
static uint32_t read_image_run(uint32_t lsn, uint32_t n, uint8_t *dst) {
    if (fseeko64(g_disc, static_cast<int64_t>(uint64_t(lsn) * g_sector), SEEK_SET)) {
        return 0;
    }
    if (g_sector == kSectorBytes) {
        dfs::sys::watch_touch({dst, size_t(n) * kSectorBytes}); // the system writes here too
        return uint32_t(std::fread(dst, kSectorBytes, n, g_disc));
    }
    static std::vector<uint8_t> frames;
    frames.resize(size_t(n) * size_t(g_sector));
    uint32_t got = uint32_t(std::fread(frames.data(), size_t(g_sector), n, g_disc));
    for (uint32_t i = 0; i < got; ++i) {
        std::memcpy(dst + size_t(i) * kSectorBytes,
                    frames.data() + size_t(i) * size_t(g_sector) + size_t(g_user), kSectorBytes);
    }
    return got;
}

/** Reads n sectors from lsn into dst, with zeros past the end, and returns the file count. */
uint32_t cd_read_sectors(uint32_t lsn, uint32_t n, uint8_t *dst) {
    const std::lock_guard<std::recursive_mutex> lock(g_disc_mutex);
    if (!disc_open()) {
        shim_missing("cd read with no disc open");
    }
    if (const auto *extent = loose.holding(lsn)) {
        return loose.read(extent->first, extent->second, lsn, n, dst);
    }
    if (!n) {
        return 0;
    }
    if (loose.build) {
        // Zeros would leave the guest to search for a file for ever.
        shim_missing("cd read of sector " + std::to_string(lsn) +
                     ", which no open file of the edition has");
    }
    if (!g_disc) {
        std::memset(dst, 0, size_t(n) * kSectorBytes);
        return 0;
    }
    // One seek and one read for the whole run. A raw image reads its frames into a scratch buffer
    // and keeps the user data of each. Sectors past the end of the image are zeros.
    ++g_file_reads;
    uint32_t got = read_image_run(lsn, n, dst);
    if (got < n) {
        std::memset(dst + size_t(got) * kSectorBytes, 0, size_t(n - got) * kSectorBytes);
    }
    return got;
}

uint64_t cd_file_reads() {
    const std::lock_guard<std::recursive_mutex> lock(g_disc_mutex);
    return g_file_reads;
}

/** Turns a disc path into a plain relative path with forward slashes and no version suffix. */
static std::string normalize_disc_path(const char *path) {
    std::string p = path;
    if (p.compare(0, kCdromPrefix.size(), kCdromPrefix) == 0) {
        p = p.substr(kCdromPrefix.size());
    }
    for (auto &c : p) {
        if (c == '\\') {
            c = '/';
        }
    }
    if (p.starts_with('/')) {
        p.erase(0, 1);
    }
    if (p.ends_with(kVersionSuffix)) {
        p.resize(p.size() - kVersionSuffix.size());
    }
    return p;
}

/** Splits a path on slashes and drops the empty parts. */
static std::vector<std::string> split_path(const std::string &p) {
    std::vector<std::string> parts;
    size_t s = 0;
    while (s <= p.size()) {
        size_t e = p.find('/', s);
        if (e == std::string::npos) {
            e = p.size();
        }
        if (e > s) {
            parts.push_back(p.substr(s, e - s));
        }
        s = e + 1;
    }
    return parts;
}

/** Removes one trailing dot from a name. */
static std::string drop_trailing_dot(std::string name) {
    if (!name.empty() && name.back() == '.') {
        name.pop_back();
    }
    return name;
}

/** Tells whether two names are equal when the case is ignored. */
static bool names_match(const std::string &a, const std::string &b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t k = 0; k < a.size(); ++k) {
        if (std::toupper((unsigned char)a[k]) != std::toupper((unsigned char)b[k])) {
            return false;
        }
    }
    return true;
}

/** The fields of one ISO 9660 directory record that the lookup returns. */
struct IsoHit {
    uint32_t lba = 0;
    uint32_t size = 0;
    uint8_t flags = 0;
    uint8_t date[kDateBytes] = {0};
};

/** Searches the records of one directory sector for a name and fills the hit when found. */
static bool scan_sector(const uint8_t *buf, const std::string &want, IsoHit &hit) {
    for (uint32_t i = 0; i < kSectorBytes;) {
        uint8_t len = buf[i];
        if (!len) {
            break;
        }
        std::string name((const char *)buf + i + kIsoNameOffsetBytes,
                         buf[i + kIsoNameLenOffsetBytes]);
        size_t sc = name.find(';');
        if (sc != std::string::npos) {
            name.resize(sc);
        }
        if (names_match(drop_trailing_dot(name), want)) {
            std::memcpy(&hit.lba, buf + i + kIsoLbaOffsetBytes, sizeof hit.lba);
            std::memcpy(&hit.size, buf + i + kIsoSizeOffsetBytes, sizeof hit.size);
            hit.flags = buf[i + kIsoFlagsOffsetBytes];
            std::memcpy(hit.date, buf + i + kIsoDateOffsetBytes, kIsoDateBytes);
            return true;
        }
        i += len;
    }
    return false;
}

/** Searches every sector of a directory extent for a name. */
static bool scan_directory(uint32_t lba, uint32_t len, const std::string &want, IsoHit &hit) {
    for (uint32_t off = 0; off < len; off += kSectorBytes) {
        uint8_t buf[kSectorBytes];
        cd_read_sectors(lba + off / kSectorBytes, 1, buf);
        if (scan_sector(buf, want, hit)) {
            return true;
        }
    }
    return false;
}

/** Reads the root directory extent of the ISO 9660 image and tells whether the image is valid. */
static bool read_iso_root(uint32_t *lba, uint32_t *len) {
    uint8_t sec[kSectorBytes];
    if (cd_read_sectors(kIsoDescriptorLsn, 1, sec) != 1 ||
        std::memcmp(sec + kIsoMagicOffsetBytes, kIsoMagic, sizeof kIsoMagic - 1) != 0) {
        return false;
    }
    std::memcpy(lba, sec + kIsoRootRecordOffsetBytes + kIsoLbaOffsetBytes, sizeof *lba);
    std::memcpy(len, sec + kIsoRootRecordOffsetBytes + kIsoSizeOffsetBytes, sizeof *len);
    return true;
}

/** Copies the fields of a found directory record to the optional outputs of the caller. */
static void report_hit(const IsoHit &hit, uint32_t *size, uint32_t *lsn, uint8_t *date8) {
    if (size) {
        *size = hit.size;
    }
    if (lsn) {
        *lsn = hit.lba;
    }
    if (date8) {
        std::memcpy(date8, hit.date, kDateBytes);
    }
}

/** Walks the parts of a path down the directory tree of the ISO 9660 image. */
static bool find_in_iso(const std::vector<std::string> &parts, uint32_t *size, uint32_t *lsn,
                        uint8_t *date8) {
    uint32_t dlba, dlen;
    if (!read_iso_root(&dlba, &dlen)) {
        return false;
    }
    for (size_t pi = 0; pi < parts.size(); ++pi) {
        IsoHit hit;
        if (!scan_directory(dlba, dlen, drop_trailing_dot(parts[pi]), hit)) {
            return false;
        }
        if (pi + 1 == parts.size()) {
            report_hit(hit, size, lsn, date8);
            return true;
        }
        if (!(hit.flags & kIsoDirFlag)) {
            return false;
        }
        dlba = hit.lba;
        dlen = hit.size;
    }
    return false;
}

/** Searches the image alone for a path. */
static bool find_in_image(const std::string &path, uint32_t *size, uint32_t *lsn, uint8_t *date8) {
    const auto parts = split_path(path);
    return g_disc && !parts.empty() && find_in_iso(parts, size, lsn, date8);
}

/** Looks a path up among the loose files and tells with stop whether the search must end. */
static bool find_loose(const std::string &p, uint32_t *size, uint32_t *lsn, uint8_t *date8,
                       bool &stop) {
    try {
        return loose.find(p, size, lsn, date8);
    } catch (const std::system_error &) {
        stop = true;
        return false;
    }
}

/** Searches a path like "DIR/NAME.EXT;1" on the disc and fills size and lsn, or returns false. */
bool cd_find_file(const char *path, uint32_t *size, uint32_t *lsn, uint8_t *date8) {
    const std::lock_guard<std::recursive_mutex> lock(g_disc_mutex);
    if (!path || !disc_open()) {
        return false;
    }
    std::string p = normalize_disc_path(path);
    if (!dfs::sys::valid_asset_path(p) || p.find(';') != p.npos) {
        return false;
    }
    if (loose.files || !g_disc) {
        bool stop = false;
        if (find_loose(p, size, lsn, date8, stop)) {
            return true;
        }
        if (stop || !g_disc) {
            return false;
        }
    }
    return find_in_image(p, size, lsn, date8);
}

/** First handle number given to an opened file. */
static constexpr int kFirstFioHandle = 3;

/** The state the servers keep. A test resets it. */
static struct CdState {
    uint32_t cb_fn = 0, cb_arg = 0; // the open call on the callback server
    bool inited = false;
    int fio_next = kFirstFioHandle;
    std::map<int, uint32_t> rom_positions;
} g_cd;

void cd_reset_state() {
    g_cd = CdState();
    g_region.clear();
}
uint32_t cd_callback_fn() {
    return g_cd.cb_fn;
}

/** Prints a CD trace line for the first calls, or for all of them when the switch is set. */
static void log_read(uint32_t lsn, uint32_t sectors, uint32_t buf) {
    static int n = 0;
    if (n++ < kLogLines || dfs::sys::diagnostics().cd_log) {
        dfs_write_text(stderr, "cd: read lsn %u sectors %u to 0x%08x\n", lsn, sectors, buf);
    }
}

/** Server ids of the CD, file I/O and STREAM services. */
static constexpr uint32_t kServerInit = 0x80000592;
static constexpr uint32_t kServerScmd = 0x80000593;
static constexpr uint32_t kServerNcmd = 0x80000595;
static constexpr uint32_t kServerCallback = 0x80000596;
static constexpr uint32_t kServerSearch = 0x80000597;
static constexpr uint32_t kServerQuery = 0x8000059a;
static constexpr uint32_t kServerFio = 0x80000001;
/** Bytes of the message buffer of a call that no server lists. */
static constexpr size_t kMissingMessageBytes = 96;
/** Bytes of a word in a guest packet. */
static constexpr uint32_t kWordBytes = 4;

/** One RPC call of a CD service with the guest addresses it carries. */
struct CdCall {
    uint32_t send, ssize, recv, rsize, endfn, endarg;

    /** Writes a result word into the reply when the caller left room for it. */
    void reply(uint32_t value) const {
        if (recv && rsize >= kWordBytes) {
            guest::wr32(recv, value);
        }
    }

    /** Fires the end function of the call. */
    void complete() const {
        guest::complete_rpc(endfn, endarg);
    }
};

/** Function numbers of the N command server. */
static constexpr uint32_t kNRead = 1;
static constexpr uint32_t kNGetToc = 4;
static constexpr uint32_t kNSeek = 5;
static constexpr uint32_t kNPause = 8;
static constexpr uint32_t kNStream = 9;
static constexpr uint32_t kNReadIop = 0xd;
static constexpr uint32_t kNDiskReady = 0xe;
static constexpr uint32_t kNReadChain = 0xf;
/** Layout of the N command packets, in bytes. */
static constexpr uint32_t kNReadMinSendBytes = 0x18;
static constexpr uint32_t kNBufferOffsetBytes = 8;
static constexpr uint32_t kNBlockOffsetBytes = 0x10;
static constexpr uint32_t kNChainEntryBytes = 16;
static constexpr uint32_t kNChainMaxSendBytes = 0x300;
static constexpr uint32_t kNChainEndLsn = 0xFFFFFFFFu;
static constexpr uint32_t kNDiskReadyValue = 2;

/** Serves the N read call and clears the head and tail block pointers. */
static bool ncmd_read(const CdCall &c) {
    if (c.ssize < kNReadMinSendBytes) {
        shim_missing("cd N read with a short send block");
    }
    uint32_t lsn = guest::rd32(c.send), n = guest::rd32(c.send + kWordBytes);
    uint32_t buf = guest::rd32(c.send + kNBufferOffsetBytes);
    uint32_t blk = guest::rd32(c.send + kNBlockOffsetBytes);
    log_read(lsn, n, buf);
    cd_read_sectors(lsn, n, ram_ptr(buf));
    if (blk) {
        guest::wr32(blk, 0);
        guest::wr32(blk + kWordBytes, 0);
    } // the host moved every byte, the end function has no head or tail to copy
    c.complete();
    return true;
}

/** Serves the read chain: entries of lsn, sectors, buffer and mode that end at lsn 0xffffffff. */
static bool ncmd_read_chain(const CdCall &c) {
    uint32_t p = c.send, end = c.send + std::min(c.ssize, kNChainMaxSendBytes);
    while (p + kNChainEntryBytes <= end && guest::rd32(p) != kNChainEndLsn) {
        cd_read_sectors(guest::rd32(p), guest::rd32(p + kWordBytes),
                        ram_ptr(guest::rd32(p + kNBufferOffsetBytes)));
        p += kNChainEntryBytes;
    }
    c.complete();
    return true;
}

/** Serves the N commands of the server 0x80000595. */
static bool serve_ncmd(uint32_t fn, const CdCall &c) {
    if (fn == kNRead) {
        return ncmd_read(c);
    }
    if (fn == kNReadChain) {
        return ncmd_read_chain(c);
    }
    if (fn == kNDiskReady) {
        c.reply(kNDiskReadyValue);
        return true;
    }
    if (fn == kNGetToc) {
        zero(c.recv, c.rsize);
        c.reply(1);
        return true;
    }
    if (fn >= kNSeek && fn <= kNPause) { // seek, standby, stop, pause
        c.complete();
        return true;
    }
    if (fn == kNStream || fn == kNReadIop) {
        c.reply(1);
        c.complete();
        return true;
    }
    return false;
}

/** Function number and fixed result word of one S command. */
struct ScmdReply {
    uint32_t fn;
    uint32_t value;
};

/** The S commands answered with one fixed word. */
static constexpr ScmdReply kScmdReplies[] = {
    {3, 0x12},   // GetDiskType: a PS2 CD
    {4, 0},      // GetError: none
    {5, 1},      // TrayReq: done, tray state 0 follows
    {6, 1},      // the library's _sceCdRI
    {0x1a, 1},   // the library's _sceCdRM
    {0xc, 0x0a}, // Status
    {0x16, 1},   // Break
    {0x22, 1},   // Mmode
};
/** Function number of the clock read. */
static constexpr uint32_t kScmdReadClock = 1;
/** A fixed clock: a result word, status, second, minute, hour, pad, day, month, year as BCD. */
static constexpr uint8_t kScmdClock[] = {1, 0, 0, 0, 0, 0x30, 0x15, 0x12, 0, 0x01, 0x03, 0x04};

/** Finds the fixed answer of an S command, or returns null. */
static const ScmdReply *find_scmd_reply(uint32_t fn) {
    for (const auto &entry : kScmdReplies) {
        if (entry.fn == fn) {
            return &entry;
        }
    }
    return nullptr;
}

/** Serves the S commands of the server 0x80000593. */
static bool serve_scmd(uint32_t fn, const CdCall &c) {
    const ScmdReply *fixed = find_scmd_reply(fn);
    if (!c.recv || c.rsize < kWordBytes) {
        return fn == kScmdReadClock || fixed != nullptr;
    }
    zero(c.recv, c.rsize);
    if (fn == kScmdReadClock) {
        std::memcpy(ram_ptr(c.recv), kScmdClock, std::min<size_t>(c.rsize, sizeof kScmdClock));
        return true;
    }
    if (!fixed) {
        return false;
    }
    guest::wr32(c.recv, fixed->value);
    return true;
}

/** Layout of the SearchFile packet, in bytes. */
static constexpr uint32_t kSearchSendBytes = 0x124;
static constexpr uint32_t kSearchPathOffsetBytes = 0x20;
static constexpr size_t kSearchPathBytes = 0x100;
static constexpr uint32_t kSearchLsnOffsetBytes = 4;
static constexpr uint32_t kSearchDateOffsetBytes = 8;
static constexpr uint32_t kSearchNameOffsetBytes = 0x10;
static constexpr size_t kSearchNameBytes = 16;

/** Returns the part of a path after its last slash of either kind. */
static const char *base_name(const char *path) {
    const char *back = std::strrchr(path, '\\');
    if (back) {
        return back + 1;
    }
    const char *fwd = std::strrchr(path, '/');
    return fwd ? fwd + 1 : path;
}

/** Writes the found file block into the request packet of the search call. */
static void write_search_block(uint32_t send, const char *path, uint32_t size, uint32_t lsn,
                               const uint8_t *date) {
    std::memcpy(ram_ptr(send), &size, sizeof size);
    std::memcpy(ram_ptr(send + kSearchLsnOffsetBytes), &lsn, sizeof lsn);
    std::memcpy(ram_ptr(send + kSearchDateOffsetBytes), date, kDateBytes);
    const char *nm = base_name(path);
    char name[kSearchNameBytes] = {};
    // A longer name is cut so the field keeps its terminator.
    std::string_view(nm).copy(name, kSearchNameBytes - 1);
    std::memcpy(ram_ptr(send + kSearchNameOffsetBytes), name, sizeof name);
}

/** Serves SearchFile of the server 0x80000597. */
static bool serve_search(uint32_t fn, const CdCall &c) {
    if (fn != 0 || c.ssize < kSearchSendBytes) {
        return false;
    }
    char path[kSearchPathBytes + 1];
    std::memcpy(path, ram_ptr(c.send + kSearchPathOffsetBytes), kSearchPathBytes);
    path[kSearchPathBytes] = 0;
    uint32_t size = 0, lsn = 0;
    uint8_t date[kDateBytes] = {0};
    bool ok = cd_find_file(path, &size, &lsn, date);
    if (ok) {
        write_search_block(c.send, path, size, lsn, date);
    }
    c.reply(ok ? 1 : 0);
    return true;
}

/** Function numbers of the file I/O server. */
static constexpr uint32_t kFioOpen = 0;
static constexpr uint32_t kFioClose = 1;
static constexpr uint32_t kFioRead = 2;
static constexpr uint32_t kFioWrite = 3;
static constexpr uint32_t kFioSeek = 4;
/** Results and layout of the file I/O packets. */
static constexpr int32_t kFioNotFound = -2;
static constexpr int32_t kFioBadHandle = -9;
static constexpr const char kFioRomverPath[] = "rom0:ROMVER";
static constexpr uint32_t kFioNameOffsetBytes = 4;
static constexpr uint32_t kFioNameEndOffsetBytes = 15;
static constexpr uint32_t kFioDataOffsetBytes = 4;
static constexpr uint32_t kFioCountOffsetBytes = 8;
static constexpr uint32_t kFioBlockOffsetBytes = 12;
static constexpr uint32_t kFioDeltaOffsetBytes = 4;
static constexpr uint32_t kFioOriginOffsetBytes = 8;
static constexpr uint32_t kFioOriginStart = 0;
static constexpr uint32_t kFioOriginCurrent = 1;

/** Opens the ROMVER file of the console, the only file this server owns. */
static bool fio_open(const CdCall &c) {
    // Only ROMVER belongs here. Card storage belongs to the memory card RPC server.
    const auto trailing = [&] {
        return c.ssize > kFioNameEndOffsetBytes && *ram_ptr(c.send + kFioNameEndOffsetBytes);
    };
    if (c.ssize < kFioNameEndOffsetBytes ||
        std::memcmp(ram_ptr(c.send + kFioNameOffsetBytes), kFioRomverPath,
                    sizeof kFioRomverPath - 1) != 0 ||
        trailing()) {
        c.reply(static_cast<uint32_t>(kFioNotFound));
        return true;
    }
    int id = g_cd.fio_next++;
    g_cd.rom_positions[id] = 0;
    c.reply(static_cast<uint32_t>(id));
    return true;
}

/** Reads from the ROMVER file at its position and clears the optional block counters. */
static bool fio_read(const CdCall &c) {
    auto it = g_cd.rom_positions.find(static_cast<int>(guest::rd32(c.send)));
    if (it == g_cd.rom_positions.end()) {
        c.reply(static_cast<uint32_t>(kFioBadHandle));
    } else {
        uint32_t want = guest::rd32(c.send + kFioCountOffsetBytes);
        uint32_t got = std::min(want, kRomverBytes - it->second);
        uint32_t block = guest::rd32(c.send + kFioBlockOffsetBytes);
        std::memcpy(ram_ptr(guest::rd32(c.send + kFioDataOffsetBytes)), cd_romver() + it->second,
                    got);
        it->second += got;
        if (block) {
            guest::wr32(block, 0);
            guest::wr32(block + kWordBytes, 0);
        }
        c.reply(got);
    }
    c.complete();
    return true;
}

/** Moves the position of the ROMVER file and answers with the new position. */
static bool fio_seek(const CdCall &c) {
    auto it = g_cd.rom_positions.find(static_cast<int>(guest::rd32(c.send)));
    if (it == g_cd.rom_positions.end()) {
        c.reply(static_cast<uint32_t>(kFioBadHandle));
        return true;
    }
    uint32_t origin = guest::rd32(c.send + kFioOriginOffsetBytes);
    int64_t pos = kRomverBytes;
    if (origin == kFioOriginStart) {
        pos = 0;
    } else if (origin == kFioOriginCurrent) {
        pos = it->second;
    }
    pos += int32_t(guest::rd32(c.send + kFioDeltaOffsetBytes));
    it->second = static_cast<uint32_t>(std::clamp<int64_t>(pos, 0, kRomverBytes));
    c.reply(it->second);
    return true;
}

/** Serves the file I/O server 0x80000001. The layouts follow the client in the program. */
static bool serve_fio(uint32_t fn, const CdCall &c) {
    switch (fn) {
    case kFioOpen:
        return fio_open(c);
    case kFioClose:
        c.reply(static_cast<uint32_t>(
            g_cd.rom_positions.erase(static_cast<int>(guest::rd32(c.send))) ? 0 : kFioBadHandle));
        return true;
    case kFioRead:
        return fio_read(c);
    case kFioWrite:
        c.reply(static_cast<uint32_t>(kFioBadHandle));
        return true;
    case kFioSeek:
        return fio_seek(c);
    default:
        return false;
    }
}

/** Serves a call of a known server, or returns false when the function is not listed. */
static bool serve_known(uint32_t id, uint32_t fn, const CdCall &c) {
    switch (id) {
    case kServerInit: // all zero, no debug module
        if (fn != 0) {
            return false;
        }
        zero(c.recv, c.rsize);
        g_cd.inited = true;
        return true;
    case kServerCallback: // keep the call open, never fire it
        if (fn != 1) {
            return false;
        }
        g_cd.cb_fn = c.endfn;
        g_cd.cb_arg = c.endarg;
        return true;
    case kServerQuery:
        if (fn != 0) {
            return false;
        }
        c.reply(2);
        return true;
    case kServerScmd:
        return serve_scmd(fn, c);
    case kServerNcmd:
        return serve_ncmd(fn, c);
    case kServerSearch:
        return serve_search(fn, c);
    default:
        return serve_fio(fn, c);
    }
}

/** Tells whether an id belongs to a CD, file I/O or STREAM server. */
static bool is_cd_server(uint32_t id) {
    const bool command = id == kServerInit || id == kServerScmd || id == kServerNcmd;
    const bool lookup = id == kServerCallback || id == kServerSearch || id == kServerQuery;
    return command || lookup || id == kServerFio;
}

bool cd_serve(const IopCall &rpc) {
    const uint32_t id = rpc.id;
    if (!is_cd_server(id)) {
        return false; // not a CD or file server, the caller decides
    }
    const CdCall call{rpc.send, rpc.ssize, rpc.recv, rpc.rsize, rpc.endfn, rpc.endarg};
    if (serve_known(id, rpc.fn, call)) {
        return true;
    }
    char message[kMissingMessageBytes];
    motech_text_message(message, sizeof message, "cd server 0x%08x function %u (0x%x) not served",
                        id, rpc.fn, rpc.fn);
    shim_missing(message);
}

void walk_cd(dfs::guest::StateIo &io) {
    dfs::guest::fields(io, g_cd.cb_fn, g_cd.cb_arg, g_cd.inited, g_cd.fio_next);
    dfs::guest::walk_map(io, g_cd.rom_positions,
                         [](dfs::guest::StateIo &at, uint32_t &position) { at.value(position); });
}
