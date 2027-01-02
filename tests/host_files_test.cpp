// SPDX-License-Identifier: GPL-3.0-or-later
// The files of file/file.c, file/inflate.c and file/preload.c: the files that the host brings by
// name, the packs of a made up disc and the queue of the loads of a level. The functions of other
// units that they call are made up.
#include "dfs_check.h"
#include "fakes/fake_diagnostics.h"
#include "g_guest.h"
#include "g_public.h"
#include "native_table.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
constexpr const char *kEditions[] = {"us-2.0", "us-1.1", "eu"};
/** Where the guest of the test keeps its names, its buffers and what it takes memory from. */
constexpr uint32_t kName = 0x1000, kOther = 0x1100, kTarget = 0x100000, kSize = 0x2000,
                   kHeap = 0x400000;
constexpr uint32_t kSector = 2048, kFromDisc = 77, kPackMagic = 0x4b433450;
constexpr int kAnswer = 2, kFirst = 4;

std::vector<uint8_t> g_memory(PS2_RAM_SIZE);
std::vector<uint8_t> g_disc(64 * kSector);
uint32_t g_heap = kHeap;
/** What the functions of other units were called with, in the order of the calls. */
std::vector<std::pair<char, uint32_t>> g_calls;

uint32_t word(uint32_t at) {
    uint32_t value;
    std::memcpy(&value, g_memory.data() + at, sizeof value);
    return value;
}

void put(uint32_t at, uint32_t value) {
    std::memcpy(g_memory.data() + at, &value, sizeof value);
}

uint32_t argument(R5900Context *ctx, int i) {
    return static_cast<uint32_t>(_mm_cvtsi128_si32(ctx->r[kFirst + i]));
}

void answer(R5900Context *ctx, uint32_t value) {
    ctx->r[kAnswer] = _mm_cvtsi32_si128(static_cast<int>(value));
}

void allocate(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    g_heap = (g_heap + 63) & ~63u;
    answer(ctx, g_heap);
    g_heap += argument(ctx, 0);
}

void left(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    g_calls.emplace_back('x', argument(ctx, 0));
}

void textures(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    g_calls.emplace_back('o', argument(ctx, 0));
}

void by_name(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    g_calls.emplace_back('n', argument(ctx, 0));
    put(argument(ctx, 2), 5);
}

void by_number(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    g_calls.emplace_back('#', argument(ctx, 0));
}

/** Stands in for the guest, which walks the directory of its disc. */
void guest_body(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    answer(ctx, kFromDisc);
}

uint32_t call_at(uint32_t address, uint32_t first = 0, uint32_t second = 0, uint32_t third = 0) {
    static PS2Runtime runtime{shim_imports()};
    R5900Context ctx{};
    int at = kFirst;
    for (const uint32_t value : {first, second, third}) {
        ctx.r[at++] = _mm_cvtsi32_si128(static_cast<int32_t>(value));
    }
    const auto handler = game_promote_lookup(address);
    CHECK(handler != nullptr);
    if (handler) {
        handler(g_memory.data(), &ctx, &runtime);
    }
    return static_cast<uint32_t>(_mm_cvtsi128_si32(ctx.r[kAnswer]));
}

uint32_t call(const char *symbol, uint32_t first = 0, uint32_t second = 0, uint32_t third = 0) {
    return call_at(game_symbol_address(symbol), first, second, third);
}

uint32_t name_at(uint32_t at, const std::string &name) {
    std::memcpy(g_memory.data() + at, name.c_str(), name.size() + 1);
    return at;
}

uint32_t name_file(const std::string &name) {
    return name_at(kName, name);
}

/** One file of a made up pack. A compressed one lies on the disc as a gzip image. */
struct Made {
    std::string name;
    std::vector<uint8_t> bytes;
    bool compressed;
};

/** The gzip image of some bytes, as one stored block. */
std::vector<uint8_t> gzip(const std::vector<uint8_t> &bytes) {
    std::vector<uint8_t> image = {0x1f, 0x8b, 8, 8, 0, 0, 0, 0, 0, 0, 'n', 0, 1};
    const auto length = static_cast<uint16_t>(bytes.size());
    for (const uint16_t value : {length, static_cast<uint16_t>(~length)}) {
        image.push_back(static_cast<uint8_t>(value));
        image.push_back(static_cast<uint8_t>(value >> 8));
    }
    image.insert(image.end(), bytes.begin(), bytes.end());
    return image;
}

/** Writes a pack at a sector: a header, each file on a sector of its own and the directory. */
GameDiscPlace write_pack(uint32_t sector, const std::vector<Made> &files) {
    const size_t start = size_t(sector) * kSector;
    std::vector<uint8_t> directory;
    uint32_t at = kSector;
    for (const Made &file : files) {
        const auto stored = file.compressed ? gzip(file.bytes) : file.bytes;
        std::copy(stored.begin(), stored.end(), g_disc.begin() + start + at);
        char name[48] = {};
        file.name.copy(name, sizeof name);
        const uint32_t words[] = {at, static_cast<uint32_t>(file.bytes.size()),
                                  file.compressed ? static_cast<uint32_t>(stored.size()) : 0};
        directory.insert(directory.end(), name, name + sizeof name);
        const auto *raw = reinterpret_cast<const uint8_t *>(words);
        directory.insert(directory.end(), raw, raw + sizeof words);
        at += (static_cast<uint32_t>(stored.size()) + kSector - 1) / kSector * kSector;
    }
    const auto size = static_cast<uint32_t>(at + directory.size());
    const uint32_t header[] = {kPackMagic, 0, static_cast<uint32_t>(directory.size())};
    std::memcpy(g_disc.data() + start, header, sizeof header);
    std::copy(directory.begin(), directory.end(), g_disc.begin() + start + at);
    return {sector, size};
}

std::vector<uint8_t> pattern(size_t size, int seed) {
    std::vector<uint8_t> bytes(size);
    for (size_t i = 0; i < size; ++i) {
        bytes[i] = static_cast<uint8_t>(i * 7 + seed);
    }
    return bytes;
}

const std::vector<uint8_t> kBig = pattern(kSector + 100, 1), kPacked = pattern(300, 2),
                           kHeld = pattern(64, 3);
GameDiscPlace g_misc, g_empty, g_front;

void make_disc() {
    g_misc = write_pack(8, {{"ob/big.raw", kBig, false}, {"ob/small.raw", kPacked, true}});
    g_empty = write_pack(20, {});
    g_front = write_pack(30, {{"front/held.raw", kHeld, false}});
    game_set_disc_search([](const std::string &path) -> GameDiscPlace {
        if (path == "\\PAK\\MISC.PAK;1") {
            return g_misc;
        }
        if (path == "\\PAK\\FRONTEND.PAK;1") {
            return g_front;
        }
        if (path == "\\PAK\\NONE.PAK;1") {
            throw std::runtime_error("no " + path);
        }
        return g_empty;
    });
    game_set_disc_read([](uint32_t sector, uint32_t count, uint8_t *to) {
        std::memcpy(to, g_disc.data() + size_t(sector) * kSector, size_t(count) * kSector);
    });
}

/** A fresh guest of an edition whose memory and exit are made up. */
const GuestSymbols &begin(const char *edition) {
    std::ranges::fill(g_memory, uint8_t{0});
    g_heap = kHeap;
    g_calls.clear();
    game_promote_clear();
    CHECK(game_register_native_promotions(edition));
    game_set_body_runner(guest_body);
    const GuestSymbols &g = *game_symbols();
    const std::pair<uint32_t, game_native_fn> made_up[] = {{g.memAlloc, allocate},
                                                           {g.memAllocAlign64, allocate},
                                                           {g.malloc, allocate},
                                                           {g.exit, left},
                                                           {g.obPreloadTextures, textures},
                                                           {g.emLoadTextureName, by_name},
                                                           {g.emLoadTextureNum, by_number}};
    for (const auto &[address, handler] : made_up) {
        game_native_fn previous = nullptr;
        CHECK(game_promote_wrap(address, handler, &previous));
    }
    return g;
}

bool holds(uint32_t at, const std::vector<uint8_t> &bytes) {
    return std::memcmp(g_memory.data() + at, bytes.data(), bytes.size()) == 0;
}

void serves_by_name(const char *edition) {
    begin(edition);
    static const std::vector<uint8_t> made = {1, 2, 3, 4, 5};
    game_set_file_source([](std::string_view name) -> std::optional<std::span<const uint8_t>> {
        return name == "ob/a.raw" ? std::optional<std::span<const uint8_t>>(made) : std::nullopt;
    });
    name_file("host0:ob/a.raw");
    CHECK(call("fileSize", kName) == made.size());
    CHECK(call("fileLoadTo", kName, kTarget, 16) == made.size());
    CHECK(holds(kTarget, made) && g_memory[kTarget + made.size()] == 0);
    // The guest never gets more than it has room for.
    std::fill_n(g_memory.begin() + kTarget, 16, uint8_t{9});
    CHECK(call("fileLoadTo", kName, kTarget, 2) == made.size());
    CHECK(g_memory[kTarget + 1] == 2 && g_memory[kTarget + 2] == 9);
    // No pack is registered, so no other name is a file.
    for (const char *name : {"host0:ob/b.raw", "ob/a.raw", "host0:ob/a.raw2", ""}) {
        name_file(name);
        CHECK(call("fileSize", kName) == UINT32_MAX);
        CHECK(call("fileLoadTo", kName, kTarget, 16) == 0);
    }
    game_set_file_source({});
    CHECK(call("fileSize", name_file("host0:ob/a.raw")) == UINT32_MAX);
}

void reads_the_packs(const char *edition) {
    const GuestSymbols &g = begin(edition);
    call("packfileMake");
    CHECK(word(g.numpackfiles) == 4 && word(g.numlevelpackfiles) == 0);
    CHECK(call("fileSize", name_file("host0:ob/big.raw")) == kBig.size());
    CHECK(call("fileSize", name_file("host0:ob/small.raw")) == kPacked.size() + 256);
    CHECK(call("fileSize", name_file("host0:ob/none.raw")) == UINT32_MAX);
    CHECK(call("packfileSeek", name_file("host0:ob/none.raw")) == 0);
    name_file("host0:ob/big.raw");
    CHECK(call("fileGetSector", kName) == g_misc.sector + 1);
    CHECK(call("fileLoadTo", kName, kTarget, 4096) == kBig.size() && holds(kTarget, kBig));
    CHECK(g_memory[kTarget + kBig.size()] == 0);
    // A file of a pack on the disc is not in memory.
    CHECK(call("fileGetMem", kName) == 0);
    name_file("host0:ob/small.raw");
    CHECK(call("fileLoadTo", kName, kTarget + 0x10000, 1024) == kPacked.size());
    CHECK(holds(kTarget + 0x10000, kPacked));
    const uint32_t buffer = call("fileLoad", kName, 1, kSize);
    CHECK(buffer >= kHeap && word(kSize) == kPacked.size() + 256 && holds(buffer, kPacked));
    CHECK(call("fileLoad", name_file("host0:ob/none.raw"), 1, kSize) == 0 &&
          word(kSize) == UINT32_MAX);

    // The front end keeps its pack in memory until the level ends.
    put(g.lvlevelnum, 102);
    call("packfileReset");
    CHECK(word(g.numpackfiles) == 5 && word(g.numlevelpackfiles) == 1);
    const uint32_t held = call("fileGetMem", name_file("front/held.raw"));
    CHECK(held != 0 && holds(held, kHeld));
    put(g.restart, 1);
    call("packfileEnd");
    CHECK(word(g.numpackfiles) == 5);
    put(g.restart, 0);
    call("packfileEnd");
    CHECK(word(g.numpackfiles) == 4 && word(g.remember) == 0);
    CHECK(call("fileGetMem", name_file("front/held.raw")) == 0);
    call("packfileRestart");
    call("pause");
    CHECK(g_calls.empty());
}

void leaves_when_it_cannot_write(const char *edition) {
    const GuestSymbols &g = begin(edition);
    call("packfileMake");
    call("fileSave", name_file("host0:ob/big.raw"), kTarget, 4);
    CHECK(g_calls.size() == 1 && g_calls[0] == std::pair('x', 0u));
    call("fileCopy", kName, name_at(kOther, "host0:ob/copy.raw"));
    CHECK(word(g.copybuffer) >= kHeap && holds(word(g.copybuffer), kBig));
    CHECK(g_calls.size() == 2);
}

void queues_by_sector(const char *edition) {
    const GuestSymbols &g = begin(edition);
    call("packfileMake");
    call("preloadReset");
    const uint32_t small = name_file("host0:ob/small.raw"),
                   big = name_at(kOther, "host0:ob/big.raw");
    call("preloadAddOb", small, 0);
    call("preloadAddOb", big, kTarget);
    call("preloadAddOb", big, kTarget);
    call("preloadAddTexNum", 9, kSize);
    const uint32_t texture = name_at(0x1200, "host0:ob/tex");
    call("preloadAddTexName", texture, 0);
    CHECK(word(g.numpreload) == 4);
    CHECK(call("preloadGetOb", big) == g.preload + 24 && call("preloadGetFile", big) == 0);
    CHECK(call("preloadGetTexNum", 9) == g.preload + 48);
    CHECK(call("preloadGetTexName", texture) == g.preload + 72);
    call("preloadPass2AddTexNum", 7, 0, 0);
    call("preloadPass2AddTexNum", 3, 0, 0);
    call("preloadPass2AddTexNum", 5, 0, 0);
    call("preloadExec");
    // Sector 0 comes first, the entry added last before the others of that sector, then the big
    // file before the small one behind it.
    const std::vector<std::pair<char, uint32_t>> order = {
        {'n', texture}, {'#', 9}, {'o', big}, {'o', small}};
    CHECK(g_calls == order);
    CHECK(word(g.preload + 72 + 20) == 5);
    CHECK(word(g.preload + 20) == kPacked.size() + 256 && holds(word(g.preload + 16), kPacked));
    CHECK(word(g.preload + 24 + 20) == kBig.size() && holds(kTarget, kBig));
    g_calls.clear();
    call("preloadPass2Exec");
    const std::vector<std::pair<char, uint32_t>> numbers = {{'#', 3}, {'#', 5}, {'#', 7}};
    CHECK(g_calls == numbers);
}

/** The guest gets the place of a pack from the host, and never walks the directory of a disc. */
void finds_by_path(const char *edition) {
    begin(edition);
    name_file("\\PAK\\MISC.PAK;1");
    CHECK(call("sceeCdSearchFile", kTarget, kName) == 1);
    CHECK(word(kTarget) == g_misc.sector && word(kTarget + 4) == g_misc.size);
    // A file that is not there ends the run, since the guest would ask for ever.
    name_file("\\PAK\\NONE.PAK;1");
    std::string why;
    try {
        call("sceeCdSearchFile", kTarget, kName);
    } catch (const std::runtime_error &e) {
        why = e.what();
    }
    CHECK(why == "no \\PAK\\NONE.PAK;1");
}

/** With Native promotion off the guest runs its own code, except where an installed edition has
 *  nothing for that code to read. */
void finds_by_path_with_promotion_off(const char *edition) {
    dfs::sys::fake_diagnostics().native_promote = false;
    game_promote_clear();
    CHECK(game_register_native_promotions(edition));
    CHECK(!game_promote_lookup(game_symbol_address("fileSize")));
    CHECK(!game_promote_lookup(game_symbol_address("preloadExec")));
    name_file("\\PAK\\MISC.PAK;1");
    CHECK(call("sceeCdSearchFile", kTarget, kName) == 1);
    CHECK(word(kTarget) == g_misc.sector);
    dfs::sys::fake_diagnostics().native_promote = true;
}
} // namespace

/** host_files_test <first> <step> runs every step-th case of each edition from the first on, so
 * that each process stays within the time of a unit test. */
int main(int argc, char **argv) {
    test_begin();
    CHECK(argc == 3);
    if (argc != 3) {
        return test_finish();
    }
    constexpr std::array cases{serves_by_name,   reads_the_packs, leaves_when_it_cannot_write,
                               queues_by_sector, finds_by_path,   finds_by_path_with_promotion_off};
    dfs::sys::fake_diagnostics().native_promote = true;
    make_disc();
    const size_t step = std::stoul(argv[2]);
    for (size_t i = std::stoul(argv[1]); i < cases.size() * std::size(kEditions); i += step) {
        cases[i % cases.size()](kEditions[i / cases.size()]);
    }
    return test_finish();
}
