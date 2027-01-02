// SPDX-License-Identifier: GPL-3.0-or-later
// file/file.c: the packs of the disc and the files in them. Every model, texture and sound is read
// by its name: the guest asks fileSize how large it is, takes memory for it and lets fileLoadTo
// fill that. A file that the host brings is answered first, and every other one is looked up in the
// packs of the disc, whose sectors the host reads.
#include "g_file_native.h"
#include "g_cast.h"
#include "g_inflate_native.h"
#include "g_public.h"
#include "g_sceecd_native.h"
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace {
/** What every name of the guest starts with. The packs leave it out. */
constexpr std::string_view kNameStart = "host0:";

/** The most letters that a name of the guest is read for. */
constexpr uint32_t kTextLetters = 256;

constexpr uint32_t kSectorBytes = 2048;
constexpr int kSectorShift = 11;
/** The most sectors of one read. */
constexpr int kReadSectors = 10240;
/** Bytes of the read mode of the drive. */
constexpr uint32_t kReadModeBytes = 3;

/** The packs. */
constexpr int kPackSlots = 8;
constexpr uint32_t kPackRecordBytes = 32;
constexpr uint32_t kPackMagic = 0x4b433450; // P4CK
constexpr uint32_t kDirectoryLimit = 0x3c000;
constexpr uint32_t kRoundMask = 15;
constexpr uint32_t kEternalPool = 2;
constexpr uint32_t kLevelPool = 1;
constexpr int kFrontEndLevel = 102;
/** The letters of cdrom0: that a search of the disc leaves out. */
constexpr uint32_t kDeviceLetters = 7;
/** What a compressed file needs beside its own bytes. */
constexpr int kInflateSlack = 256;
constexpr uint32_t kCopyBufferBytes = 0x400000;

/** The first words of a pack. */
struct PackHeader {
    uint32_t magic, unused, size;
};

GameFileSource g_file_source;
GameDiscRead g_disc_read;

/** Reads whole sectors of the disc. */
void read_sectors(uint32_t sector, uint32_t count, uint8_t *to) {
    if (!g_disc_read) {
        throw std::runtime_error("A file of the disc is read and no disc is open");
    }
    g_disc_read(sector, count, to);
}

/** Reads bytes of the disc from a sector into guest memory. The tail goes through the one block
 *  buffer of the guest, as the guest does it. */
void read_disc(GuestCall &c, int32_t sector, uint32_t to, int32_t size) {
    const GuestSymbols &g = c.globals;
    auto *mode = c.memory<uint8_t>(g.rmode, kReadModeBytes);
    mode[0] = 0;
    mode[1] = 1;
    mode[2] = 0;
    auto at = static_cast<uint32_t>(sector);
    int sectors = size >> kSectorShift;
    const uint32_t rest = static_cast<uint32_t>(size) & (kSectorBytes - 1);
    while (sectors > 0) {
        const int run = std::min(sectors, kReadSectors);
        const uint32_t bytes = static_cast<uint32_t>(run) * kSectorBytes;
        read_sectors(at, static_cast<uint32_t>(run), c.memory<uint8_t>(to, bytes));
        c.runtime->eeCheckpointDue();
        to += bytes;
        sectors -= run;
        at += static_cast<uint32_t>(run);
    }
    if (rest) {
        auto *block = c.memory<uint8_t>(g.oneblockbuffer, kSectorBytes);
        read_sectors(at, 1, block);
        std::memcpy(c.memory<uint8_t>(to, rest), block, rest);
        c.runtime->eeCheckpointDue();
    }
}

/** The text of a name as it is compared. A name of the host loses its device, and the address
 *  moves past it. */
std::string sought_name(const GuestCall &c, uint32_t &name) {
    std::string text = c.text(name, kTextLetters);
    // The guest orders the two texts and does not test the start.
    if (std::string_view(text) >= kNameStart) {
        name += static_cast<uint32_t>(kNameStart.size());
        text = c.text(name, kTextLetters);
    }
    return text;
}

/** Tells whether an entry has the name, comparing words up to the first zero word of the entry. */
bool entry_matches(const PackEntry &entry, const char (&key)[kPackNameLetters]) {
    for (size_t at = 0; at < kPackNameLetters; at += sizeof(uint32_t)) {
        uint32_t word, sought;
        std::memcpy(&word, entry.name + at, sizeof word);
        std::memcpy(&sought, key + at, sizeof sought);
        if (word == 0) {
            break;
        }
        if (word != sought) {
            return false;
        }
    }
    return true;
}

/** The guest address of the entry of a name in one pack, or zero. */
uint32_t seek_in_pack(const GuestCall &c, const PackFile &file,
                      const char (&key)[kPackNameLetters]) {
    if (file.count <= 0) {
        return 0;
    }
    const auto count = static_cast<uint32_t>(file.count);
    const PackEntry *entries = c.memory<PackEntry>(file.entries, count);
    for (uint32_t i = 0; i < count; ++i) {
        if (entry_matches(entries[i], key)) {
            return static_cast<uint32_t>(file.entries + i * sizeof(PackEntry));
        }
    }
    return 0;
}

/** The guest address of the entry of a name, or zero. The last one found is tried first, and a
 *  match tells which pack has it. */
uint32_t seek_entry(GuestCall &c, uint32_t name) {
    const GuestSymbols &g = c.globals;
    const std::string text = sought_name(c, name);
    const uint32_t last = c.word(g.remember);
    if (last && text == c.text(last, kTextLetters)) {
        return last;
    }
    char key[kPackNameLetters] = {};
    std::memcpy(key, text.data(), std::min<size_t>(text.size(), kPackNameLetters));
    const auto packs = static_cast<uint32_t>(std::max(0, c.sword(g.numpackfiles)));
    for (uint32_t i = 0; i < packs; ++i) {
        const uint32_t pack = c.word(g.packfiles + i * kWordBytes);
        if (const uint32_t found = seek_in_pack(c, *c.memory<PackFile>(pack), key)) {
            c.slot(g.remember) = found;
            c.slot(g.pakfilefound) = pack;
            return found;
        }
    }
    return 0;
}

/** The pack that the last search found its entry in. */
const PackFile &found_pack(const GuestCall &c) {
    return *c.memory<PackFile>(c.word(c.globals.pakfilefound));
}

/** A number of bytes rounded up to what an aligned buffer takes. */
constexpr uint32_t rounded(uint32_t bytes) {
    return (bytes + kRoundMask) & ~kRoundMask;
}

/** Reads the header of a pack, and for a level pack the whole of it. The address of the whole pack
 *  is zero for one that stays on the disc. */
PackHeader read_header(GuestCall &c, const GameDiscPlace &place, int level, uint32_t pool,
                       uint32_t &mem) {
    PackHeader header{};
    const auto sector = static_cast<int32_t>(place.sector);
    if (level) {
        mem = c.nestedCall(c.globals.memAllocAlign64, 0, {rounded(place.size), pool});
        read_disc(c, sector, mem, static_cast<int32_t>(place.size));
        std::memcpy(&header, c.memory<uint8_t>(mem, sizeof header), sizeof header);
    } else {
        auto *block = c.memory<uint8_t>(c.globals.oneblockbuffer, kSectorBytes);
        read_sectors(place.sector, 1, block);
        std::memcpy(&header, block, sizeof header);
    }
    return header;
}

/** Fills the record of a pack and reads its directory when the pack stays on the disc. */
void fill_pack(GuestCall &c, PackFile &pack, const GameDiscPlace &place, uint32_t mem,
               uint32_t directory) {
    pack.sector = static_cast<int32_t>(place.sector);
    pack.size = static_cast<int32_t>(place.size);
    pack.mem = mem;
    if (mem) {
        pack.entries = mem + place.size - directory;
        pack.handle = -1;
        return;
    }
    pack.entries = c.nestedCall(c.globals.memAllocAlign64, 0, {rounded(directory), kEternalPool});
    const auto skipped = static_cast<int32_t>(place.size - directory) >> kSectorShift;
    read_disc(c, pack.sector + skipped, pack.entries, static_cast<int32_t>(directory));
    pack.handle = 0;
}

/** Opens a pack of the disc and registers its directory for lookups by name. */
void load_pack(GuestCall &c, const std::string &path, int level, uint32_t pool) {
    const GuestSymbols &g = c.globals;
    const bool permanent = !level || pool == kEternalPool;
    if (permanent && c.word(g.numlevelpackfiles)) {
        c.guestCall(g.exit, static_cast<uint32_t>(-1));
        return;
    }
    const GameDiscPlace place = disc_place(path);
    auto *found = c.memory<uint32_t>(g.cdfp, 2);
    found[0] = place.sector;
    found[1] = place.size;
    const bool full = c.sword(g.numpackfiles) >= kPackSlots;
    const bool empty = level && static_cast<int32_t>(place.size) <= 0;
    if (full || empty) {
        return;
    }
    uint32_t mem = 0;
    const PackHeader header = read_header(c, place, level, pool, mem);
    if (header.magic != kPackMagic || header.size > kDirectoryLimit) {
        return;
    }
    const uint32_t record = c.nestedCall(g.memAlloc, 0, {kPackRecordBytes, pool});
    PackFile &pack = *c.memory<PackFile>(record);
    fill_pack(c, pack, place, mem, header.size);
    const uint32_t slot = c.word(g.numpackfiles);
    c.slot(g.packfiles + slot * kWordBytes) = record;
    c.slot(g.numpackfiles) = slot + 1;
    pack.count = static_cast<int32_t>(header.size / sizeof(PackEntry));
    if (level && pool == kLevelPool) {
        c.slot(g.numlevelpackfiles) += 1;
    }
}

/** Reads one file of a pack from the disc, and inflates a compressed one in the buffer. */
int32_t load_packed(GuestCall &c, uint32_t name, uint32_t to, uint32_t room) {
    if (!c.sword(c.globals.numpackfiles)) {
        return 0;
    }
    const uint32_t at = seek_entry(c, name);
    if (!at) {
        return 0;
    }
    const PackEntry &entry = *c.memory<PackEntry>(at);
    const int32_t sector = found_pack(c).sector + (entry.off >> kSectorShift);
    if (!entry.inflated) {
        read_disc(c, sector, to, entry.size);
        return entry.size;
    }
    // The compressed bytes lie at the end of the buffer and inflate to its start.
    const auto packed = static_cast<uint32_t>(entry.inflated);
    const uint32_t staged = to + (room & ~kRoundMask) - rounded(packed);
    read_disc(c, sector, staged, entry.inflated);
    return static_cast<int32_t>(file_inflate(c, staged, packed, to));
}

/** Writes a file of the host computer. The host serves none for writing, so the guest ends the run
 *  as it does for a file that will not open. */
void save_file(GuestCall &c) {
    c.guestCall(c.globals.exit, 0);
}
} // namespace

void game_set_file_source(GameFileSource source) {
    g_file_source = std::move(source);
}

void game_set_disc_read(GameDiscRead read) {
    g_disc_read = std::move(read);
}

/** The file of the host for a name in guest memory, or nothing when the host brings none. */
std::optional<std::span<const uint8_t>> host_file(const GuestCall &call, uint32_t name) {
    if (!g_file_source || name == 0) {
        return std::nullopt;
    }
    const std::string text = call.text(name, kNameStart.size() + kPackNameLetters);
    if (!text.starts_with(kNameStart)) {
        return std::nullopt;
    }
    return g_file_source(std::string_view(text).substr(kNameStart.size()));
}

int32_t file_sector(GuestCall &call, uint32_t name) {
    const uint32_t at = seek_entry(call, name);
    if (!at) {
        return 0;
    }
    return found_pack(call).sector + (call.memory<PackEntry>(at)->off >> kSectorShift);
}

int32_t file_size(GuestCall &call, uint32_t name) {
    if (const auto file = host_file(call, name)) {
        return static_cast<int32_t>(file->size());
    }
    if (call.sword(call.globals.numpackfiles)) {
        if (const uint32_t at = seek_entry(call, name)) {
            const PackEntry &entry = *call.memory<PackEntry>(at);
            return entry.inflated ? entry.size + kInflateSlack : entry.size;
        }
    }
    return -1;
}

int32_t file_load_to(GuestCall &call, uint32_t name, uint32_t to, uint32_t room) {
    const auto file = host_file(call, name);
    if (!file) {
        return load_packed(call, name, to, room);
    }
    const auto size = static_cast<uint32_t>(file->size());
    const uint32_t bytes = std::min(size, room);
    if (bytes > 0) {
        std::memcpy(call.memory<uint8_t>(to, bytes), file->data(), bytes);
    }
    return static_cast<int32_t>(size);
}

uint32_t file_load(GuestCall &call, uint32_t name, uint32_t pool, uint32_t size_word) {
    const int32_t size = file_size(call, name);
    uint32_t buffer = 0;
    if (size > 0) {
        const uint32_t room = rounded(static_cast<uint32_t>(size));
        buffer = call.nestedCall(call.globals.memAllocAlign64, 0, {room, pool});
        file_load_to(call, name, buffer, static_cast<uint32_t>(size));
    }
    if (size_word) {
        call.slot(size_word) = static_cast<uint32_t>(size);
    }
    return buffer;
}

/** Reads bytes from the disc into memory, starting at a sector. */
void FileUnit::fileLoadCD() {
    read_disc(*this, sarg(0), arg(1), sarg(2));
}

/** Registers a pack of the disc by its path. */
void FileUnit::packfileLoad() {
    load_pack(*this, text(arg(0) + kDeviceLetters, kTextLetters), sarg(1), arg(2));
}

/** Looks a name up in the registered packs. */
void FileUnit::packfileSeek() {
    result(seek_entry(*this, arg(0)));
}

/** Finds a file that already lies in memory: a voice of Character Select, or a stored and aligned
 *  file of a pack held in memory. */
void FileUnit::fileGetMem() {
    if (const auto voice = cast_voice(*this, arg(0))) {
        return result(*voice);
    }
    if (sword(globals.numpackfiles)) {
        if (const uint32_t at = seek_entry(*this, arg(0))) {
            const PackEntry &entry = *memory<PackEntry>(at);
            const uint32_t mem = found_pack(*this).mem;
            if (mem && !entry.inflated && !(entry.off & static_cast<int32_t>(kRoundMask))) {
                return result(mem + static_cast<uint32_t>(entry.off));
            }
        }
    }
    result(0);
}

/** A mark after a file operation, which does nothing. */
void FileUnit::pause() {}

/** The disc sector of a packed file. */
void FileUnit::fileGetSector() {
    result(file_sector(*this, arg(0)));
}

/** Tells how many bytes a file needs. */
void FileUnit::fileSize() {
    result(file_size(*this, arg(0)));
}

/** Takes a buffer for a file and fills it. */
void FileUnit::fileLoad() {
    result(file_load(*this, arg(0), arg(1), arg(2)));
}

/** Fills guest memory with a file and tells how many bytes it has. */
void FileUnit::fileLoadTo() {
    result(file_load_to(*this, arg(0), arg(1), arg(2)));
}

/** Writes a buffer to a file of the host computer. */
void FileUnit::fileSave() {
    save_file(*this);
}

/** Copies a file through the buffer of the guest, which it takes on first use. */
void FileUnit::fileCopy() {
    const uint32_t from = arg(0);
    const int32_t size = file_size(*this, from);
    if (!word(globals.copybuffer)) {
        const uint32_t buffer = nestedCall(globals.malloc, 0, {kCopyBufferBytes});
        slot(globals.copybuffer) = buffer;
    }
    if (size > 0) {
        file_load_to(*this, from, word(globals.copybuffer), static_cast<uint32_t>(size));
        save_file(*this);
    }
}

/** Registers the four packs that stay for the whole run. */
void FileUnit::packfileMake() {
    slot(globals.numpackfiles) = 0;
    for (const char *path :
         {"\\PAK\\MISC.PAK;1", "\\PAK\\BG.PAK;1", "\\PAK\\OB.PAK;1", "\\PAK\\SFX.PAK;1"}) {
        load_pack(*this, path, 0, kEternalPool);
    }
}

/** Restarts the pack module, which has nothing to do. */
void FileUnit::packfileRestart() {}

/** Loads the packs of a new level. */
void FileUnit::packfileReset() {
    slot(globals.numlevelpackfiles) = 0;
    if (sword(globals.lvlevelnum) == kFrontEndLevel) {
        load_pack(*this, "\\PAK\\FRONTEND.PAK;1", 1, kLevelPool);
    }
}

/** Drops the packs of the level. */
void FileUnit::packfileEnd() {
    if (word(globals.restart)) {
        return;
    }
    slot(globals.remember) = 0;
    slot(globals.numpackfiles) -= word(globals.numlevelpackfiles);
}
