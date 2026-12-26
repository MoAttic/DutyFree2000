// SPDX-License-Identifier: GPL-3.0-or-later
#include "iop/ps2_mc_fs.h"
#include "sys/sys_public.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <set>

namespace ps2_mc {
namespace {
/** Pages, allocation base cluster, root entry page and cluster capacity of a card. */
constexpr unsigned pages = kPageCount, base = 41, root = base * 2, capacity = kClusterCapacity;
// One root cluster plus 8000 user clusters. The remaining clusters are spares.
constexpr unsigned usable = 8001;
/** FAT markers: in use, end of chain, vacant and reserved. */
constexpr unsigned used = 0x80000000u, end = 0xffffffffu, vacant = 0x7fffffffu;
constexpr unsigned kFatReserved = 0xfffffffdU;
constexpr char signature[] = "Sony PS2 Memory Card Format 1.2.0.0";
/** Result codes of a call, as the guest library reads them. */
constexpr int missing = -4, invalid = -5, full = -3, kNotEmpty = -6;

/** Sizes of the units of the card, in bytes. */
constexpr unsigned kPageDataBytes = 512;
constexpr unsigned kEccBytes = 12;
constexpr unsigned kPagePadOffsetBytes = 524;
constexpr unsigned kClusterBytes = 1024;
constexpr unsigned kWordBytes = 4;
constexpr unsigned kStampBytes = 8;
constexpr unsigned kNameBytes = 32;
constexpr size_t kPathLimitBytes = 1024;
constexpr unsigned kByteBits = 8;
constexpr unsigned kHalfBits = 16;
constexpr uint8_t kErasedByte = 0xff;

/** Offsets in a directory entry page, in bytes. */
constexpr unsigned kEntryLengthOffset = 4;
constexpr unsigned kEntryCreatedOffset = 8;
constexpr unsigned kEntryClusterOffset = 16;
constexpr unsigned kEntryIndexOffset = 20;
constexpr unsigned kEntryModifiedOffset = 24;
constexpr unsigned kEntryNameOffset = 64;
/** Mode bits of a directory entry. */
constexpr unsigned kModeReadable = 1;
constexpr unsigned kModeWritable = 2;
constexpr unsigned kModeFile = 0x10;
constexpr unsigned kModeDirectory = 0x20;
constexpr unsigned kModeExists = 0x8000;
constexpr unsigned kModeDirEntry = 0x8427;
constexpr unsigned kModeRootParentEntry = 0xa426;
constexpr unsigned kModeFileEntry = 0x8497;
/** Mode bits that setinfo may change and keep. */
constexpr unsigned kModeKeepMask = 0x8030;
constexpr unsigned kModeSetMask = 0x7fcf;
/** Fields that setinfo may change. */
constexpr unsigned kSetMode = 1, kSetCreated = 2, kSetModified = 4;
/** Open flags of the guest library. */
constexpr unsigned kOpenReadWrite = 3;
constexpr unsigned kOpenDirectory = 0x40;
constexpr unsigned kOpenAppend = 0x100;
constexpr unsigned kOpenCreate = 0x200;
constexpr unsigned kOpenTruncate = 0x400;
/** Origins of a seek. */
constexpr unsigned kSeekCurrent = 1, kSeekEnd = 2;

/** Offsets and values of the super block, in bytes. */
constexpr unsigned kSbPageSize = 40, kSbPagesPerCluster = 42, kSbPagesPerBlock = 44;
constexpr unsigned kSbEndian = 46, kSbClusterCount = 48, kSbAllocStart = 52, kSbAllocEnd = 56;
constexpr unsigned kSbRootCluster = 60, kSbBackupBlock = 64, kSbSpareBlock = 68;
constexpr unsigned kSbIndirect = 80, kSbBadBlocks = 208, kSbCardType = 336, kSbFlags = 337;
constexpr unsigned kSbBytes = 340, kSbBadBlockBytes = 128;
constexpr unsigned kPagesPerBlock = 16, kTotalClusters = 8192;
constexpr unsigned kBackupBlock = 1023, kSpareBlock = 1022;
constexpr unsigned kEndianTag = 0xff00;
constexpr uint8_t kCardType = 2, kCardFlags = 0x2b;
/** Clusters and pages of the FAT bookkeeping. */
constexpr unsigned kIndirectCluster = 8, kIndirectPage = 16, kFirstTableCluster = 9;
constexpr unsigned kFatEntriesPerPage = 128, kFatEntriesPerTable = 256;

/** Error correction code geometry, in bytes. */
constexpr unsigned kEccQuarterBytes = 128;
constexpr unsigned kEccParityBit = 128;
constexpr unsigned kEccColumnMask = 0x77, kEccLineMask = 127;
/** Offsets in a directory table entry that the guest reads. */
constexpr unsigned kTableModifiedOffset = 8, kTableSizeOffset = 16, kTableModeOffset = 20;
constexpr unsigned kTableNameOffset = 32;
/** Offsets in the info block of setinfo. */
constexpr unsigned kInfoModeOffset = 20, kInfoModifiedOffset = 8;
/** Offset of the time zone of the console from UTC, in seconds. */
constexpr int64_t kConsoleZoneHours = 9, kSecondsPerHour = 3600;
constexpr int64_t kConsoleZoneSeconds = kConsoleZoneHours * kSecondsPerHour;
constexpr int kEpochYear = 1900;
/** Offsets of the time stamp fields, in bytes. */
constexpr unsigned kStampMinute = 2, kStampHour = 3, kStampDay = 4, kStampMonth = 5, kStampYear = 6;
const char *const kWildcards = "*?";

/** Reads a little endian 16 bit value. */
unsigned half(const uint8_t *p) {
    return p[0] | (static_cast<unsigned>(p[1]) << kByteBits);
}
/** Reads a little endian 32 bit value. */
unsigned word(const uint8_t *p) {
    return half(p) | (half(p + 2) << kHalfBits);
}
/** Writes a little endian 16 bit value. */
void put16(uint8_t *p, unsigned x) {
    p[0] = static_cast<uint8_t>(x);
    p[1] = static_cast<uint8_t>(x >> kByteBits);
}
/** Writes a little endian 32 bit value. */
void put(uint8_t *p, unsigned x) {
    put16(p, x);
    put16(p + 2, x >> kHalfBits);
}
/** Writes the current console time as a card time stamp. */
void stamp(uint8_t *p) {
    const auto t = std::time(nullptr) + static_cast<std::time_t>(kConsoleZoneSeconds);
    std::tm now{};
#ifdef _WIN32
    gmtime_s(&now, &t);
#else
    gmtime_r(&t, &now);
#endif
    p[0] = 0;
    p[1] = static_cast<uint8_t>(now.tm_sec);
    p[kStampMinute] = static_cast<uint8_t>(now.tm_min);
    p[kStampHour] = static_cast<uint8_t>(now.tm_hour);
    p[kStampDay] = static_cast<uint8_t>(now.tm_mday);
    p[kStampMonth] = static_cast<uint8_t>(now.tm_mon + 1);
    put16(p + kStampYear, static_cast<unsigned>(now.tm_year + kEpochYear));
}

/** The values of one byte, and the bits of a column code. */
constexpr unsigned kByteValues = 256;
constexpr unsigned kColumnParityBit = 0x80, kColumnAddressShift = 4, kLastColumn = 7;

// Each set bit contributes its column address and its complement. Odd byte
// parity contributes the same pair for the row within the 128-byte quarter.
constexpr auto columns = [] {
    std::array<uint8_t, kByteValues> codes{};
    for (unsigned i = 0; i < kByteValues; ++i) {
        for (unsigned bit = 0; bit < kByteBits; ++bit) {
            if (i & (1u << bit)) {
                codes[i] ^= static_cast<uint8_t>(kColumnParityBit | (bit << kColumnAddressShift) |
                                                 (kLastColumn - bit));
            }
        }
    }
    return codes;
}();
/** Bytes of a page that one error correction group covers. */
constexpr unsigned kEccGroupBytes = 3;

/** Computes the error correction code of the 512 data bytes of a page. */
std::array<uint8_t, kEccBytes> ecc(const uint8_t *data) {
    std::array<uint8_t, kEccBytes> result{};
    for (unsigned q = 0; q < kEccBytes; q += kEccGroupBytes) {
        unsigned col = 0, low = 0, high = 0;
        for (unsigned i = 0; i < kEccQuarterBytes; ++i) {
            auto code = columns[*data++];
            col ^= code;
            if (code & kEccParityBit) {
                low ^= ~i;
                high ^= i;
            }
        }
        result[q] = static_cast<uint8_t>(~col & kEccColumnMask);
        result[q + 1] = static_cast<uint8_t>(~low & kEccLineMask);
        result[q + 2] = static_cast<uint8_t>(~high & kEccLineMask);
    }
    return result;
}
/** Tells whether every byte of a span is erased flash. */
bool erased(const uint8_t *p, size_t size) {
    return std::all_of(p, p + size, [](uint8_t b) { return b == kErasedByte; });
}
/** Tells whether the entry at a page is a directory. */
bool directory(const uint8_t *p) {
    return half(p) & kModeDirectory;
}
/** Tells whether the entry at a page is in use. */
bool exists(const uint8_t *p) {
    return half(p) & kModeExists;
}
/** Returns the stored length of an entry. */
unsigned length_of(const uint8_t *p) {
    return word(p + kEntryLengthOffset);
}
/** Reads the name of an entry. */
std::string name(const uint8_t *p) {
    auto s = reinterpret_cast<const char *>(p + kEntryNameOffset);
    return {s, strnlen(s, kNameBytes)};
}
/** Fills a directory entry page with a mode, name, first cluster and length. */
void init(uint8_t *p, unsigned mode, const std::string &leaf, unsigned cluster, unsigned length) {
    std::memset(p, 0, kPageDataBytes);
    put16(p, mode);
    put(p + kEntryLengthOffset, length);
    stamp(p + kEntryCreatedOffset);
    put(p + kEntryClusterOffset, cluster);
    std::memcpy(p + kEntryModifiedOffset, p + kEntryCreatedOffset, kStampBytes);
    std::copy(leaf.begin(), leaf.end(), p + kEntryNameOffset);
}
/** Matches a name against a pattern with star and question mark wildcards. */
bool matches(std::string_view pattern, std::string_view value) {
    size_t p = 0, v = 0, star = std::string_view::npos, retry = 0;
    while (v < value.size()) {
        const auto fits = [&] { return pattern[p] == '?' || pattern[p] == value[v]; };
        if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            retry = v;
        } else if (p < pattern.size() && fits()) {
            ++p;
            ++v;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            v = ++retry;
        } else {
            return false;
        }
    }
    return pattern.find_first_not_of('*', p) == std::string_view::npos;
}
/** Returns the directory part of an absolute path. */
std::string parent_path(const std::string &s) {
    return s.substr(0, std::max<size_t>(1, s.rfind('/')));
}
/** Tells whether the super block holds the geometry that this shim supports. */
bool header_valid(const uint8_t *s) {
    bool valid = std::memcmp(s, signature, sizeof signature) == 0 &&
                 half(s + kSbPageSize) == kPageDataBytes && half(s + kSbPagesPerCluster) == 2;
    valid = valid && half(s + kSbPagesPerBlock) == kPagesPerBlock &&
            word(s + kSbClusterCount) == kTotalClusters;
    valid = valid && word(s + kSbAllocStart) == base && word(s + kSbAllocEnd) == capacity;
    valid = valid && word(s + kSbRootCluster) == 0 && word(s + kSbBackupBlock) == kBackupBlock;
    return valid && word(s + kSbSpareBlock) == kSpareBlock && s[kSbCardType] == kCardType;
}
/** Tells whether an open call asks for access that the entry mode forbids. */
bool access_denied(const uint8_t *e, unsigned flags) {
    if (directory(e)) {
        return true;
    }
    const bool unwritable = (flags & kModeWritable) && !(half(e) & kModeWritable);
    const bool unreadable = (flags & kModeReadable) && !(half(e) & kModeReadable);
    return unwritable || unreadable;
}
} // namespace

const uint8_t *Card::page(unsigned n) const {
    return reinterpret_cast<const uint8_t *>(image.data()) + static_cast<size_t>(n) * stride;
}
uint8_t *Card::edit(unsigned n) {
    dirty.set(n);
    return reinterpret_cast<uint8_t *>(image.data()) + static_cast<size_t>(n) * stride;
}
unsigned Card::fat(unsigned c) const {
    auto table_page = tables[c / kFatEntriesPerTable] * 2 + c / kFatEntriesPerPage % 2;
    return word(page(table_page) + static_cast<size_t>(kWordBytes) * (c % kFatEntriesPerPage));
}
void Card::link(unsigned c, unsigned v) {
    auto table_page = tables[c / kFatEntriesPerTable] * 2 + c / kFatEntriesPerPage % 2;
    put(edit(table_page) + static_cast<size_t>(kWordBytes) * (c % kFatEntriesPerPage), v);
}
unsigned Card::slot(unsigned dir, unsigned i) const {
    return root + chains.at(dir)[i / 2] * 2 + i % 2;
}

bool Card::check_ecc(bool &blank) const {
    for (unsigned i = 0; i < pages; ++i) {
        auto p = page(i);
        if (erased(p, kRawPageBytes)) {
            continue;
        }
        blank = blank && erased(p, kPageDataBytes);
        auto code = ecc(p);
        if (!std::equal(code.begin(), code.end(), p + kPageDataBytes)) {
            return false;
        }
    }
    return true;
}

bool Card::mount(std::filesystem::path path) {
    *this = Card{};
    location = std::move(path);
    std::error_code ec;
    auto size = std::filesystem::file_size(location, ec);
    if (ec == std::errc::no_such_file_or_directory) {
        return format(true) == 0;
    }
    if (ec ||
        (size != uintmax_t{pages} * kRawPageBytes && size != uintmax_t{pages} * kPageDataBytes)) {
        return false;
    }
    stride = static_cast<unsigned>(size / pages);
    if (dfs::sys::read_file(location, image) != dfs::sys::Read::ok || image.size() != size) {
        return false;
    }
    if (erased(page(0), image.size())) {
        return true;
    }
    if (stride == kRawPageBytes) {
        bool blank = true;
        if (!check_ecc(blank)) {
            return false;
        }
        if (blank) {
            return true;
        }
    }
    ready = validate();
    return ready;
}

bool Card::load_tables(const uint8_t *s) {
    unsigned indirect = word(s + kSbIndirect);
    if (indirect < kIndirectCluster || indirect >= base) {
        return false;
    }
    std::set<unsigned> metadata{indirect};
    for (unsigned i = 0; i < tables.size(); ++i) {
        unsigned n = word(page(2 * indirect) + static_cast<size_t>(kWordBytes) * i);
        if (n < kIndirectCluster || n >= base || !metadata.insert(n).second) {
            return false;
        }
        tables[i] = n;
    }
    return true;
}

bool Card::read_chain(unsigned entry, bool dir, unsigned length, unsigned c, ClusterSet &seen) {
    auto &chain = chains[entry];
    unsigned count = dir ? (length + 1) / 2 : (length + kClusterBytes - 1) / kClusterBytes;
    for (unsigned i = 0; i < count; ++i) {
        if (c >= capacity || seen[c]) {
            return false;
        }
        seen.set(c);
        chain.push_back(c);
        unsigned next = fat(c);
        if (!(next & used)) {
            return false;
        }
        c = next == end ? end : next & vacant;
    }
    return c == end;
}

bool Card::check_dots(const Item &item) const {
    auto dot = page(slot(item.entry, 0)), up = page(slot(item.entry, 1));
    bool dotted = exists(dot) && directory(dot) && name(dot) == ".";
    dotted = dotted && exists(up) && directory(up);
    dotted = dotted && name(up) == ".." &&
             word(dot + kEntryClusterOffset) == chains.at(item.parent).front();
    return dotted && word(dot + kEntryIndexOffset) == item.index &&
           std::memcmp(up + kEntryClusterOffset, page(slot(item.parent, 0)) + kEntryClusterOffset,
                       kStampBytes) == 0;
}

bool Card::queue_children(unsigned entry, unsigned length, std::vector<Item> &pending) const {
    std::set<std::string> names;
    for (unsigned i = 2; i < length; ++i) {
        unsigned child = slot(entry, i);
        if (!exists(page(child))) {
            continue;
        }
        auto leaf = name(page(child));
        const bool reserved = leaf.empty() || leaf == "." || leaf == "..";
        if (reserved || leaf.find_first_of("/\\:") != std::string::npos ||
            !names.insert(leaf).second) {
            return false;
        }
        pending.push_back({child, entry, i});
    }
    return true;
}

bool Card::validate_entry(const Item &item, ClusterSet &seen, std::vector<Item> &pending) {
    auto e = page(item.entry);
    unsigned length = length_of(e);
    bool dir = directory(e);
    const bool stub = dir && length < 2;
    const bool mistyped = !exists(e) || dir == bool(half(e) & kModeFile);
    if (mistyped || length > capacity * kClusterBytes || stub) {
        return false;
    }
    if (!read_chain(item.entry, dir, length, word(e + kEntryClusterOffset), seen)) {
        return false;
    }
    if (!dir) {
        return true;
    }
    return check_dots(item) && queue_children(item.entry, length, pending);
}

bool Card::validate() {
    auto s = page(0);
    if (!header_valid(s) || !load_tables(s)) {
        return false;
    }
    ClusterSet seen;
    std::vector<Item> pending{{root, root, 0}};
    while (!pending.empty()) {
        Item item = pending.back();
        pending.pop_back();
        if (!validate_entry(item, seen, pending)) {
            return false;
        }
    }
    for (unsigned i = 0; i < capacity; ++i) {
        if (!seen[i] && (fat(i) & used) && fat(i) != kFatReserved) {
            return false;
        }
    }
    return true;
}

void Card::dots(unsigned dir, unsigned parent, unsigned index) {
    auto dot = edit(slot(dir, 0)), up = edit(slot(dir, 1));
    init(dot, kModeDirEntry, ".", chains.at(parent).front(), dir == root ? 2 : 0);
    put(dot + kEntryIndexOffset, index);
    auto p = page(slot(parent, 0));
    init(up, dir == root ? kModeRootParentEntry : kModeDirEntry, "..",
         word(p + kEntryClusterOffset), 0);
    put(up + kEntryIndexOffset, word(p + kEntryIndexOffset));
    std::memcpy(up + kEntryCreatedOffset, p + kEntryCreatedOffset, kStampBytes);
    std::memcpy(up + kEntryModifiedOffset, p + kEntryCreatedOffset, kStampBytes);
}

void Card::reset() {
    files.clear();
    current = "/";
    query.clear();
    cursor = 0;
}

void Card::write_super_block() {
    auto s = edit(0);
    std::memset(s, 0, kSbBytes);
    std::memcpy(s, signature, sizeof signature);
    put16(s + kSbPageSize, kPageDataBytes);
    put16(s + kSbPagesPerCluster, 2);
    put16(s + kSbPagesPerBlock, kPagesPerBlock);
    put16(s + kSbEndian, kEndianTag);
    put(s + kSbClusterCount, kTotalClusters);
    put(s + kSbAllocStart, base);
    put(s + kSbAllocEnd, capacity);
    put(s + kSbBackupBlock, kBackupBlock);
    put(s + kSbSpareBlock, kSpareBlock);
    put(s + kSbIndirect, kIndirectCluster);
    std::memset(s + kSbBadBlocks, kErasedByte, kSbBadBlockBytes);
    s[kSbCardType] = kCardType;
    s[kSbFlags] = kCardFlags;
}

void Card::write_tables() {
    for (unsigned i = 0; i < tables.size(); ++i) {
        tables[i] = kFirstTableCluster + i;
        put(edit(kIndirectPage) + static_cast<size_t>(kWordBytes) * i, tables[i]);
    }
    for (unsigned c = 0; c < capacity; ++c) {
        link(c, c ? vacant : end);
    }
    chains[root] = {0};
    dots(root, root, 0);
}

int Card::format(bool formatted) {
    reset();
    chains.clear();
    ready = formatted;
    image.assign(static_cast<size_t>(pages) * stride, '\xff');
    dirty.set();
    if (formatted) {
        write_super_block();
        write_tables();
    }
    return flush();
}

int Card::flush(int fd) {
    return files.contains(fd) ? flush() : missing;
}
int Card::flush() {
    if (dirty.none()) {
        return 0;
    }
    if (ready && stride == kRawPageBytes) {
        for (unsigned i = 0; i < pages; ++i) {
            if (dirty[i]) {
                auto p = edit(i);
                auto code = ecc(p);
                std::copy(code.begin(), code.end(), p + kPageDataBytes);
                std::memset(p + kPagePadOffsetBytes, 0, kWordBytes);
            }
        }
    }
    if (!dfs::sys::write_atomic(location, image)) {
        // A later close must never publish a change which already failed.
        ready = false;
        dirty.reset();
        reset();
        return invalid;
    }
    dirty.reset();
    return 0;
}

int Card::free_clusters() const {
    if (!ready) {
        return 0;
    }
    int count = 0;
    for (unsigned i = 0; i < usable; ++i) {
        if (!(fat(i) & used)) {
            ++count;
        }
    }
    return count;
}

// Callers reserve space for the entire operation before modifying either chain.
void Card::resize(unsigned entry, unsigned count) {
    auto &chain = chains.at(entry);
    while (chain.size() > count) {
        link(chain.back(), vacant);
        chain.pop_back();
    }
    for (unsigned i = 1; chain.size() < count; ++i) {
        if (fat(i) & used) {
            continue;
        }
        if (!chain.empty()) {
            link(chain.back(), used | i);
        }
        link(i, end);
        chain.push_back(i);
        for (unsigned j = 0; j < 2; ++j) {
            std::memset(edit(root + 2 * i + j), 0, kPageDataBytes);
        }
    }
    if (!chain.empty()) {
        link(chain.back(), end);
    }
    put(edit(entry) + kEntryClusterOffset, chain.empty() ? end : chain.front());
}

/** Applies one path part to the working path, and tells whether the part is acceptable. */
static bool apply_part(std::string &out, const std::string &part) {
    if (part == "..") {
        out = parent_path(out);
    } else if (!part.empty() && part != ".") {
        if (part.size() > kNameBytes) {
            return false;
        }
        if (out != "/") {
            out += '/';
        }
        out += part;
    }
    return true;
}

std::string Card::absolute(const std::string &path) const {
    const bool unusable = !ready || path.empty();
    if (unusable || path.find_first_of("\\:") != std::string::npos ||
        path.find('\0') != std::string::npos) {
        return {};
    }
    std::string out = path.front() == '/' ? "/" : current;
    for (size_t pos = 0; pos < path.size();) {
        auto slash = path.find('/', pos);
        if (!apply_part(out, path.substr(pos, slash - pos))) {
            return {};
        }
        if (slash == std::string::npos) {
            break;
        }
        pos = slash + 1;
    }
    return out.size() < kPathLimitBytes ? out : std::string{};
}
unsigned Card::lookup(const std::string &path) const {
    if (path.empty()) {
        return 0;
    }
    unsigned dir = root;
    for (size_t pos = 1; pos < path.size();) {
        if (!directory(page(dir))) {
            return 0;
        }
        auto slash = path.find('/', pos);
        auto part = path.substr(pos, slash - pos);
        unsigned found = 0;
        for (unsigned i = 2; i < length_of(page(dir)); ++i) {
            auto n = slot(dir, i);
            if (exists(page(n)) && name(page(n)) == part) {
                found = n;
                break;
            }
        }
        if (!found) {
            return 0;
        }
        dir = found;
        if (slash == std::string::npos) {
            break;
        }
        pos = slash + 1;
    }
    return dir;
}
int Card::free_entries(const std::string &path) {
    auto dir = lookup(absolute(path));
    if (!dir || !directory(page(dir))) {
        return missing;
    }
    int count = free_clusters() * 2;
    for (unsigned i = 2; i < chains.at(dir).size() * 2; ++i) {
        if (i >= length_of(page(dir)) || !exists(page(slot(dir, i)))) {
            ++count;
        }
    }
    return count;
}
int Card::insert(unsigned parent, const std::string &leaf, bool dir) {
    if (!parent || !directory(page(parent)) ||
        leaf.find_first_of(kWildcards) != std::string::npos) {
        return missing;
    }
    unsigned length = length_of(page(parent)), i = 2;
    while (i < length && exists(page(slot(parent, i)))) {
        ++i;
    }
    bool grow = i == chains.at(parent).size() * 2;
    if (free_clusters() < int(grow) + int(dir)) {
        return full;
    }
    if (grow) {
        resize(parent, i / 2 + 1);
    }
    if (i == length) {
        put(edit(parent) + kEntryLengthOffset, length + 1);
    }
    stamp(edit(parent) + kEntryModifiedOffset);
    unsigned n = slot(parent, i);
    const auto entry_mode = dir ? kModeDirEntry : kModeFileEntry;
    init(edit(n), entry_mode, leaf, end, dir ? 2 : 0);
    chains.emplace(n, Chain{});
    if (dir) {
        resize(n, 1);
        dots(n, parent, i);
    }
    return static_cast<int>(n);
}
void Card::detach(unsigned parent, unsigned entry) {
    chains.erase(entry);
    std::memset(edit(entry), 0, kPageDataBytes);
    unsigned n = length_of(page(parent));
    while (n > 2 && !exists(page(slot(parent, n - 1)))) {
        --n;
    }
    put(edit(parent) + kEntryLengthOffset, n);
    stamp(edit(parent) + kEntryModifiedOffset);
    resize(parent, (n + 1) / 2);
}
bool Card::busy(unsigned n) const {
    return std::any_of(files.begin(), files.end(),
                       [n](const auto &item) { return item.second.entry == n; });
}

int Card::remove(const std::string &path) {
    auto s = absolute(path);
    auto n = lookup(s);
    if (!n || n == root || busy(n)) {
        return missing;
    }
    if (directory(page(n))) {
        for (unsigned i = 2; i < length_of(page(n)); ++i) {
            if (exists(page(slot(n, i)))) {
                return kNotEmpty;
            }
        }
        if (current == s) {
            current = "/";
        }
    }
    resize(n, 0);
    detach(lookup(parent_path(s)), n);
    return flush();
}

void Card::repair_dots(unsigned n, unsigned dest) {
    unsigned i = 2;
    while (slot(dest, i) != n) {
        ++i;
    }
    dots(n, dest, i);
    for (unsigned j = 2; j < length_of(page(n)); ++j) {
        auto child = slot(n, j);
        if (exists(page(child)) && directory(page(child))) {
            std::memcpy(edit(slot(child, 1)) + kEntryClusterOffset,
                        page(slot(n, 0)) + kEntryClusterOffset, kStampBytes);
        }
    }
}

int Card::relocate(unsigned n, unsigned parent, unsigned dest, const std::string &leaf) {
    int target = insert(dest, leaf, false);
    if (target < 0) {
        return target;
    }
    std::memcpy(edit(static_cast<unsigned>(target)), page(n), kPageDataBytes);
    chains[static_cast<unsigned>(target)] = std::move(chains.at(n));
    detach(parent, n);
    if (directory(page(static_cast<unsigned>(target)))) {
        repair_dots(static_cast<unsigned>(target), dest);
    }
    return target;
}

int Card::move(const std::string &from, const std::string &to) {
    auto a = absolute(from), b = absolute(to);
    unsigned n = lookup(a);
    bool refused = !n || n == root || b.empty();
    refused = refused || lookup(b) || busy(n);
    if (refused || b.starts_with(a + "/")) {
        return missing;
    }
    bool moving_cwd = current == a || current.starts_with(a + "/");
    if (moving_cwd && current.size() - a.size() + b.size() >= kPathLimitBytes) {
        return missing;
    }
    unsigned parent = lookup(parent_path(a)), dest = lookup(parent_path(b));
    auto leaf = b.substr(b.rfind('/') + 1);
    if (leaf.find_first_of(kWildcards) != std::string::npos) {
        return missing;
    }
    if (parent != dest) {
        int target = relocate(n, parent, dest, leaf);
        if (target < 0) {
            return target;
        }
        n = static_cast<unsigned>(target);
    }
    if (moving_cwd) {
        current.replace(0, a.size(), b);
    }
    std::memset(edit(n) + kEntryNameOffset, 0, kNameBytes);
    std::memcpy(edit(n) + kEntryNameOffset, leaf.data(), leaf.size());
    return flush();
}

int Card::create_for_open(const std::string &s, unsigned flags) {
    bool dir = flags & kOpenDirectory;
    if (!dir && !(flags & kOpenCreate)) {
        return missing;
    }
    return insert(lookup(parent_path(s)), s.substr(s.rfind('/') + 1), dir);
}

int Card::open(const std::string &path, unsigned flags, int fd) {
    if (!ready) {
        return invalid;
    }
    bool dir = flags & kOpenDirectory;
    const bool unopenable = !(flags & kOpenReadWrite) || fd < 0 || files.contains(fd);
    if (!dir && unopenable) {
        return missing;
    }
    auto s = absolute(path);
    if (s.empty()) {
        return missing;
    }
    unsigned n = lookup(s);
    if (!n) {
        int index = create_for_open(s, flags);
        if (index < 0) {
            return index;
        }
        n = static_cast<unsigned>(index);
    }
    if (dir) {
        return directory(page(n)) ? flush() : missing;
    }
    if (access_denied(page(n), flags)) {
        return missing;
    }
    if ((flags & kOpenTruncate) && (flags & kModeWritable)) {
        resize(n, 0);
        put(edit(n) + kEntryLengthOffset, 0);
        stamp(edit(n) + kEntryModifiedOffset);
    }
    files[fd] = {n, (flags & kOpenAppend) ? length_of(page(n)) : 0, flags};
    return fd;
}
int Card::close(int fd) {
    if (!files.erase(fd)) {
        return missing;
    }
    return flush();
}
int Card::seek(int fd, int32_t delta, unsigned origin) {
    auto it = files.find(fd);
    if (it == files.end() || origin > kSeekEnd) {
        return missing;
    }
    auto &f = it->second;
    int64_t pos = delta;
    if (origin == kSeekCurrent) {
        pos += f.pos;
    } else if (origin == kSeekEnd) {
        pos += length_of(page(f.entry));
    }
    if (pos < 0 || pos > static_cast<int64_t>(capacity) * kClusterBytes) {
        return missing;
    }
    f.pos = static_cast<unsigned>(pos);
    return static_cast<int>(f.pos);
}
int Card::read(int fd, std::span<uint8_t> out) {
    auto it = files.find(fd);
    if (it == files.end() || !(it->second.flags & kModeReadable)) {
        return missing;
    }
    auto &f = it->second;
    unsigned length = length_of(page(f.entry));
    if (f.pos >= length) {
        return 0;
    }
    unsigned count = static_cast<unsigned>(std::min<size_t>(out.size(), length - f.pos));
    for (unsigned i = 0; i < count;) {
        unsigned bytes = std::min(count - i, kPageDataBytes - f.pos % kPageDataBytes);
        std::memcpy(out.data() + i,
                    page(slot(f.entry, f.pos / kPageDataBytes)) + f.pos % kPageDataBytes, bytes);
        i += bytes;
        f.pos += bytes;
    }
    return static_cast<int>(count);
}

int Card::grow_for_write(const File &f, unsigned length, unsigned next) {
    unsigned count = (next + kClusterBytes - 1) / kClusterBytes;
    if (count > chains.at(f.entry).size() + static_cast<size_t>(free_clusters())) {
        return full;
    }
    resize(f.entry, count);
    // Imported files can have nonzero padding in their last cluster.
    for (unsigned i = length; i < f.pos;) {
        unsigned bytes = std::min(f.pos - i, kPageDataBytes - i % kPageDataBytes);
        std::memset(edit(slot(f.entry, i / kPageDataBytes)) + i % kPageDataBytes, 0, bytes);
        i += bytes;
    }
    put(edit(f.entry) + kEntryLengthOffset, next);
    return 0;
}

int Card::write(int fd, std::span<const uint8_t> head, std::span<const uint8_t> data) {
    auto it = files.find(fd);
    if (it == files.end() || !(it->second.flags & kModeWritable)) {
        return missing;
    }
    auto &f = it->second;
    if (head.empty() && data.empty()) {
        return 0;
    }
    if (head.size() > capacity * kClusterBytes - f.pos ||
        data.size() > capacity * kClusterBytes - f.pos - head.size()) {
        return full;
    }
    unsigned length = length_of(page(f.entry));
    unsigned next = static_cast<unsigned>(f.pos + head.size() + data.size());
    if (next > length) {
        int grown = grow_for_write(f, length, next);
        if (grown) {
            return grown;
        }
    }
    for (auto part : {head, data}) {
        while (!part.empty()) {
            size_t room = kPageDataBytes - f.pos % kPageDataBytes;
            unsigned bytes = static_cast<unsigned>(std::min(part.size(), room));
            std::memcpy(edit(slot(f.entry, f.pos / kPageDataBytes)) + f.pos % kPageDataBytes,
                        part.data(), bytes);
            part = part.subspan(bytes);
            f.pos += bytes;
        }
    }
    stamp(edit(f.entry) + kEntryModifiedOffset);
    return static_cast<int>(head.size() + data.size());
}
int Card::chdir(const std::string &path) {
    auto s = absolute(path);
    auto n = lookup(s);
    if (!n || !directory(page(n))) {
        return missing;
    }
    current = s;
    return 0;
}
int Card::getdir(const std::string &path, bool more, std::vector<TableEntry> &out, unsigned limit) {
    auto s = absolute(path);
    if (s.empty()) {
        return missing;
    }
    auto dir = lookup(parent_path(s));
    if (!dir || !directory(page(dir))) {
        return missing;
    }
    if (!more || s != query) {
        cursor = 2;
        query = s;
    }
    auto pattern = s.substr(s.rfind('/') + 1);
    out.clear();
    while (cursor < length_of(page(dir)) && out.size() < limit) {
        auto e = page(slot(dir, cursor++));
        if (!exists(e) || !matches(pattern, name(e))) {
            continue;
        }
        auto &item = out.emplace_back();
        std::memcpy(item.data(), e + kEntryCreatedOffset, kStampBytes);
        std::memcpy(item.data() + kTableModifiedOffset, e + kEntryModifiedOffset, kStampBytes);
        if (!directory(e)) {
            put(item.data() + kTableSizeOffset, length_of(e));
        }
        put16(item.data() + kTableModeOffset, half(e));
        std::memcpy(item.data() + kTableNameOffset, e + kEntryNameOffset, kNameBytes);
    }
    return static_cast<int>(out.size());
}
int Card::setinfo(const std::string &path, unsigned fields, const uint8_t *info) {
    auto n = lookup(absolute(path));
    if (!n || !info) {
        return missing;
    }
    if (fields & kSetMode) {
        put16(edit(n),
              (half(page(n)) & kModeKeepMask) | (half(info + kInfoModeOffset) & kModeSetMask));
    }
    if (fields & kSetCreated) {
        std::memcpy(edit(n) + kEntryCreatedOffset, info, kStampBytes);
    }
    if (fields & kSetModified) {
        std::memcpy(edit(n) + kEntryModifiedOffset, info + kInfoModifiedOffset, kStampBytes);
    }
    return flush();
}
} // namespace ps2_mc
