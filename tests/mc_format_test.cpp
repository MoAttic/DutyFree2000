// SPDX-License-Identifier: GPL-3.0-or-later
// The image format of a memory card and the folder it lives in, on the fake disk. A card is 8 MiB
// and its parity is costly, so each case runs as a unit test of its own.
#include "audio_fake.h"
#include "dfs_check.h"
#include "fakes/fake_disk.h"
#include "iop/mc.h"
#include "iop/ps2_mc_fs.h"
#include "sys/sys_public.h"
#include "ui/options_store.h"
#include <algorithm>
#include <bit>
#include <cassert>
#include <cstdlib>
#include <cstring>

namespace fs = std::filesystem;
static uint8_t memory[65536];
uint8_t *g_ram = memory;
[[noreturn]] void shim_missing(const std::string &) {
    std::abort();
}
void k_call_guest(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {
    std::abort();
}

namespace {
using dfs::test::fake_disk;
constexpr unsigned packet = 1024, result = 4096, buffer = 8192;
constexpr int count = 3077;
const fs::path cards = "/w/cards", profile = "/w/profile";

unsigned word(const void *p) {
    uint32_t x;
    std::memcpy(&x, p, 4);
    return x;
}
void set(unsigned off, unsigned value) {
    std::memcpy(memory + packet + off, &value, 4);
}
void start(unsigned port = 0, const char *name = "") {
    std::memset(memory + packet, 0, 1280);
    set(0, port);
    std::strcpy(reinterpret_cast<char *>(memory + packet + 20), name);
}
int call(unsigned fn) {
    assert(mc_serve({0x80000400, fn, packet, 1280, result, 16, 0, 0}));
    return int32_t(word(memory + result));
}
unsigned info(unsigned port, bool formatted = true) {
    start();
    set(4, port);
    set(28, buffer);
    assert(call(1) == 0);
    assert(word(memory + buffer) == 2 && word(memory + buffer + 144) == formatted);
    return word(memory + buffer + 4);
}
int open_file(unsigned port, const char *path, unsigned flags) {
    start(port, path);
    set(8, flags);
    return call(2);
}
std::string load(const fs::path &p) {
    std::string bytes;
    assert(dfs::sys::read_file(p, bytes) == dfs::sys::Read::ok);
    return bytes;
}

/** The last image whose pages count as checked. */
std::string passed;

// Independent parity checks use complementary masks for each column bit. A page that is the same as
// in the last image that passed has passed already.
void verify_ecc(const std::string &image) {
    assert(image.size() == 8650752);
    constexpr unsigned masks[] = {0x55, 0x33, 0x0f, 0xaa, 0xcc, 0xf0};
    for (size_t off = 0; off < image.size(); off += 528) {
        if (!passed.empty() && !std::memcmp(image.data() + off, passed.data() + off, 528))
            continue;
        auto p = reinterpret_cast<const uint8_t *>(image.data() + off);
        for (int q = 0; q < 4; ++q) {
            unsigned parity = 0, even = 127, odd = 127;
            for (unsigned i = 0; i < 128; ++i) {
                unsigned byte = p[q * 128 + i];
                parity ^= byte;
                if (std::popcount(byte) % 2) {
                    even ^= 127 - i;
                    odd ^= i;
                }
            }
            unsigned col = 0x77;
            for (int i = 0; i < 6; ++i)
                if (std::popcount(parity & masks[i]) % 2)
                    col ^= 1u << (i + i / 3);
            auto code = p + 512 + 3 * q;
            assert(code[0] == col && code[1] == even && code[2] == odd);
        }
        assert(word(p + 524) == 0);
    }
    passed = image;
}
unsigned fat(const std::string &image, unsigned c) {
    unsigned indirect = word(image.data() + 80);
    unsigned table = word(image.data() + indirect * 1056 + (c / 256) * 4);
    return word(image.data() + table * 1056 + c / 128 % 2 * 528 + c % 128 * 4);
}
void layout(const std::string &image) {
    verify_ecc(image);
    auto s = image.data();
    assert(std::string(s, 35) == "Sony PS2 Memory Card Format 1.2.0.0");
    assert(word(s + 40) == 0x00020200 && word(s + 44) == 0xff000010);
    assert(word(s + 48) == 8192 && word(s + 52) == 41 && word(s + 56) == 8135 && word(s + 60) == 0);
    assert(word(s + 64) == 1023 && word(s + 68) == 1022 && word(s + 80) == 8);
    for (unsigned i = 0; i < 32; ++i) {
        assert(word(s + 208 + i * 4) == 0xffffffff);
        assert(word(s + 16 * 528 + i * 4) == 9 + i);
    }
    assert(s[336] == 2 && s[337] == 0x2b);
    assert(fat(image, 0) == 0xffffffff);
    for (unsigned i = 1; i < 8135; ++i)
        assert(fat(image, i) == 0x7fffffff);
    auto root = s + 82 * 528;
    assert(word(root) == 0x8427 && word(root + 4) == 2 && word(root + 16) == 0);
    assert(!std::strcmp(root + 64, ".") && !std::strcmp(root + 528 + 64, ".."));
    assert(word(root + 528) == 0xa426);
    assert(root[8] == 0 && root[12] > 0 && root[13] > 0 && (word(root + 14) & 65535) >= 2000);
}
/** Writes the pattern of the save file to an open handle. */
void write_pattern(int fd) {
    for (int i = 0; i < count; ++i)
        memory[buffer + i] = uint8_t(i * 37);
    start(fd);
    set(12, count);
    set(24, buffer);
    assert(call(6) == count);
}

/** A new card has the whole layout, and the second slot has none until it is asked for. */
void a_new_card() {
    assert(mc_set_dir(cards.c_str()));
    layout(load(cards / "mc0.ps2"));
    assert(!fake_disk().has(cards / "mc1.ps2"));
}

/** Saves on two cards, with what a save costs and when it reaches the file. */
void save_files() {
    auto first = cards / "mc0.ps2";
    assert(mc_set_dir(cards.c_str()));
    // "a new card" checks every page of such a card, so only the pages a save changes are checked.
    passed = load(first);
    assert(mc_set_slots(true, true));
    unsigned free = info(0);
    assert(free == 8000 && info(1) == free);
    assert(open_file(0, "/save", 0x40) == 0);
    start(0, "/save");
    set(16, buffer);
    assert(call(0xc) == 0 && !std::strcmp(reinterpret_cast<char *>(memory + buffer), "/save"));
    int fd = open_file(0, "part1", 0x203);
    assert(fd >= 0);
    auto other = open_file(1, "/part1", 0x203);
    assert(other >= 0 && other != fd);
    write_pattern(fd);
    set(0, other);
    set(12, 1);
    assert(call(6) == 1 && call(3) == 0);
    start(fd);
    set(16, -5);
    set(20, 2);
    assert(call(4) == count - 5);
    set(12, 10);
    set(24, buffer);
    assert(call(5) == 5 && memory[buffer] == uint8_t((count - 5) * 37));
    // The file holds the old card until the flush.
    const std::string old = load(first);
    assert(word(old.data() + 84 * 528 + 4) == 2);
    assert(call(0xa) == 0 && call(3) == 0);
    auto image = load(first);
    assert(image != old);
    verify_ecc(image);
    assert(info(0) == free - 7 && info(1) == free - 2);
    auto dot = image.data() + 86 * 528;
    assert(word(dot + 16) == 0 && word(dot + 20) == 2);
    assert(!std::strcmp(dot + 64, ".") && !std::strcmp(dot + 528 + 64, ".."));
    auto file = image.data() + 88 * 528;
    assert(word(file + 4) == count && word(file + 16) == 4);
    for (unsigned c = 4; c < 7; ++c)
        assert(fat(image, c) == 0x80000000u + c + 1);
    assert(fat(image, 7) == 0xffffffff);
}

/** Saves two files in a folder of the first card. */
void save_two_parts() {
    assert(open_file(0, "/save", 0x40) == 0);
    int fd = open_file(0, "/save/part1", 0x203);
    assert(fd >= 0);
    write_pattern(fd);
    start(fd);
    assert(call(3) == 0);
    assert(open_file(0, "/save/part2", 0x203) >= 0);
    start(word(memory + result));
    assert(call(3) == 0);
}

/** Moves the first part out of the folder. */
void move_first_part() {
    start(0, "/save/part1");
    set(16, buffer);
    std::strcpy(reinterpret_cast<char *>(memory + buffer), "/moved");
    assert(call(0x13) == 0);
}

/** A listing, a move and a read of the moved file after a remount. */
void move_and_remount() {
    assert(mc_set_dir(cards.c_str()));
    save_two_parts();
    start(0, "/save/part?");
    set(12, 1);
    set(16, buffer);
    assert(call(0xd) == 1 && !std::strcmp(reinterpret_cast<char *>(memory + buffer + 32), "part1"));
    set(8, 1);
    assert(call(0xd) == 1 && !std::strcmp(reinterpret_cast<char *>(memory + buffer + 32), "part2"));
    assert(call(0xd) == 0);
    move_first_part();
    assert(mc_set_dir(cards.c_str()));
    assert(open_file(0, "/save/part1", 1) < 0);
    int fd = open_file(0, "/moved", 1);
    assert(fd >= 0);
    std::memset(memory + buffer, 0, count);
    start(fd);
    set(12, count);
    set(24, buffer);
    assert(call(5) == count);
    for (int i = 0; i < count; ++i)
        assert(memory[buffer + i] == uint8_t(i * 37));
    assert(call(6) < 0 && call(3) == 0);
}

/** Deleting every file gives back its clusters. */
void delete_all() {
    auto first = cards / "mc0.ps2";
    assert(mc_set_dir(cards.c_str()));
    const unsigned free = info(0);
    save_two_parts();
    move_first_part();
    start(0, "/moved");
    assert(call(0xf) == 0);
    auto deleted = load(first);
    for (unsigned i = 4; i <= 7; ++i)
        assert(fat(deleted, i) == 0x7fffffff);
    start(0, "/save/part2");
    assert(call(0xf) == 0);
    start(0, "/save");
    assert(call(0xf) == 0 && info(0) == free);
}

/** The format of one card leaves the card beside it alone. */
void format_beside_another() {
    auto first = cards / "mc0.ps2", second = cards / "mc1.ps2";
    fake_disk().put(second, std::string(8388608, '\xff'));
    assert(mc_set_dir(cards.c_str()) && mc_set_slots(true, true));
    auto isolated = load(second);
    start();
    assert(call(0x11) == 0);
    assert(mc_set_dir(cards.c_str()) && info(0, false) == 0);
    assert(open_file(0, "/lost", 0x203) < 0);
    assert(load(second) == isolated);
    assert(fake_disk().files.size() == 2);
}

/** An erased card takes a new file system when the guest formats it. */
void format_an_erased_card() {
    auto first = cards / "mc0.ps2";
    fake_disk().put(first, std::string(8650752, '\xff'));
    assert(mc_set_dir(cards.c_str()) && info(0, false) == 0);
    start();
    assert(call(0x10) == 0 && info(0) == 8000);
    layout(load(first));
}

/** A card with parity refuses a changed bit and keeps the file as it is. */
void damaged_parity_card() {
    auto path = cards / "mc0.ps2";
    assert(mc_set_dir(cards.c_str()));
    const auto image = load(path);
    for (auto index : {0, 512, 528 * 82 + 512, 528 * 1024 + 1}) {
        auto broken = image;
        broken[index] ^= 1;
        assert(dfs::sys::write_atomic(path, broken));
        assert(!mc_set_dir(cards.c_str()) && load(path) == broken);
    }
}

/** The path of a new formatted card without parity, the other size a card file may have. */
fs::path raw_card() {
    auto path = cards / "mc0.ps2";
    fake_disk().put(path, std::string(8388608, '\xff'));
    ps2_mc::Card card;
    assert(card.mount(path) && card.format(true) == 0 && load(path).size() == 8388608);
    return path;
}

/** A card without parity is refused with any of these bytes changed. */
void refuses_changed_bytes(std::initializer_list<unsigned> indexes) {
    const auto path = raw_card();
    const auto raw = load(path);
    for (unsigned index : indexes) {
        auto broken = raw;
        broken[index] ^= 1;
        assert(dfs::sys::write_atomic(path, broken));
        assert(!mc_set_dir(cards.c_str()) && load(path) == broken);
    }
}

void damaged_raw_super_block() {
    refuses_changed_bytes({0, 52, 80});
}

/** A card without parity refuses changed tables, a changed root and a short file. */
void damaged_raw_tables() {
    refuses_changed_bytes({8192, 9216, 82 * 512 + 64});
    const auto path = cards / "mc0.ps2";
    assert(dfs::sys::write_atomic(path, "short") && !mc_set_dir(cards.c_str()));
    assert(load(path) == "short");
}

/** The size of the long file of the chain cases. */
constexpr size_t big = 270 * 1024;

/** Writes a long file to a new card without parity. */
fs::path card_with_long_file() {
    const auto path = raw_card();
    ps2_mc::Card card;
    assert(card.mount(path));
    assert(card.open("/big", 0x203, 7) == 7);
    std::vector<uint8_t> bytes(big, 0xa5);
    assert(card.write(7, {}, bytes) == int(bytes.size()));
    assert(card.close(7) == 0 && load(path).size() == 8388608);
    return path;
}

/** A damaged cluster chain is refused. */
void damaged_chains() {
    const auto path = card_with_long_file();
    ps2_mc::Card card;
    auto large = load(path);
    // Make the second data cluster refer to itself, then cross-link it with the root.
    for (unsigned link : {0x80000003u, 0x80000000u, 0x80001fffu, 0xffffffffu}) {
        auto broken = large;
        std::memcpy(broken.data() + 9 * 1024 + 3 * 4, &link, 4);
        assert(dfs::sys::write_atomic(path, broken) && !card.mount(path));
        assert(load(path) == broken);
    }
    assert(dfs::sys::write_atomic(path, large) && card.mount(path));
}

/** Reading to the end of a long file, a full card and a truncation. */
void full_card_and_truncation() {
    const auto path = card_with_long_file();
    ps2_mc::Card card;
    std::vector<uint8_t> bytes(big, 0xa5);
    assert(card.mount(path) && card.open("/big", 3, 8) == 8);
    assert(card.seek(8, -1, 2) == int(bytes.size() - 1));
    uint8_t last = 0;
    assert(card.read(8, {&last, 1}) == 1 && last == 0xa5);
    assert(card.seek(8, 8000 * 1024, 0) > 0 && card.write(8, {}, {&last, 1}) == -3);
    assert(card.close(8) == 0);
    assert(card.open("/big", 0x603, 9) == 9 && card.free_clusters() == 7999);
    assert(card.seek(9, 1025, 0) == 1025 && card.write(9, {&last, 1}, {}) == 1);
    assert(card.seek(9, 0, 0) == 0 && card.read(9, bytes) == 1026);
    assert(std::all_of(bytes.begin(), bytes.begin() + 1025, [](auto b) { return b == 0; }));
    assert(bytes[1025] == last && card.close(9) == 0);
}

/** Folder moves, the two formats and a write that the host refuses. */
void moves_and_refused_writes() {
    const auto path = raw_card();
    ps2_mc::Card card;
    assert(card.mount(path));
    assert(card.open("/a", 0x40, 10) == 0);
    assert(card.open("/a/b", 0x40, 10) == 0);
    assert(card.open("/a/b/c", 0x40, 10) == 0);
    assert(card.chdir("/a/b/c") == 0);
    assert(card.move("/a", "/a/b/moved") < 0);
    assert(card.move("/a/b", "/b") == 0 && card.cwd() == "/b/c");
    assert(card.mount(path) && card.chdir("/b/c") == 0 && card.chdir("../..") == 0);
    assert(card.cwd() == "/");
    assert(card.open("/b/c/stale", 0x203, 10) == 10);
    assert(card.format(false) == 0 && card.close(10) < 0 && card.mount(path) && !card.formatted());
    assert(card.format(true) == 0 && load(path).size() == 8388608);
    auto prior = load(path);
    assert(card.open("/blocked", 0x203, 11) == 11);
    // A file stands where the card folder was, so no write below it can succeed.
    fake_disk().put(cards, "directory unavailable");
    assert(card.close(11) < 0);
    fake_disk().files.erase(cards.string());
    assert(load(path) == prior && card.mount(path) && card.open("/blocked", 1, 12) < 0);
}

/** The settings of the port and the cards never write into each other. */
void settings_apart_from_cards() {
    OptionsStore options(std::make_shared<dfs::Engine>(profile / "user"), fake_audio());
    TsOptions next;
    next.fov = 65;
    assert(options.request(next).empty());
    auto settings = load(profile / "user" / "config.cfg");
    assert(mc_set_dir(cards.c_str()));
    assert(open_file(0, "/config.cfg", 1) < 0);
    int fd = open_file(0, "/save", 0x203);
    assert(fd >= 0);
    start(fd);
    assert(call(3) == 0);
    assert(load(cards / "mc0.ps2").find("config.cfg") == std::string::npos);
    assert(load(profile / "user" / "config.cfg") == settings);
    auto before = load(cards / "mc0.ps2");
    next.fov = 50;
    assert(options.request(next).empty() && load(cards / "mc0.ps2") == before);
    assert(load(profile / "user" / "config.cfg") != settings);
}

/** Where the card folder is on each kind of install. */
void card_folders() {
    const fs::path root = "/w";
    // Windows defaults memcards under LOCALAPPDATA/DutyFree2000/memcards so read-only Program Files
    // boots cleanly.
    fs::path fake_lad = root / "local_app_data";
    assert(mc_resolve_dir({nullptr, fake_lad.c_str(), true}) ==
           fake_lad / "DutyFree2000" / "memcards");
    assert(mc_resolve_dir({"", fake_lad.c_str(), true}) == fake_lad / "DutyFree2000" / "memcards");
    assert(mc_resolve_dir({"/custom/mc", fake_lad.c_str(), true}) == fs::path("/custom/mc"));
    assert(mc_resolve_dir({nullptr, nullptr, true}) == fs::path("memcards"));
    assert(mc_resolve_dir({nullptr, "", true}) == fs::path("memcards"));
    assert(mc_resolve_dir({nullptr, fake_lad.c_str(), false}) == fs::path("memcards"));

    // Portable mode keeps settings and memcards beside the executable whenever portable.txt exists.
    fs::path portable_root = root / "portable_dir";
    fake_disk().make_folders(portable_root);
    assert(dfs::sys::resolve_portable_dir(portable_root).empty());
    assert(dfs::sys::resolve_preferences_dir(portable_root, profile) == profile);
    fake_disk().put(portable_root / "portable.txt", "");
    auto edition = portable_root / "us-2.0";
    fake_disk().make_folders(edition);
    assert(dfs::sys::resolve_portable_dir(edition).empty());
    fake_disk().put(edition / "version.json", "{}");
    assert(dfs::sys::resolve_preferences_dir(edition, profile) == edition);
    assert(mc_resolve_dir({nullptr, nullptr, false, dfs::sys::resolve_portable_dir(edition)}) ==
           edition / "user" / "memcards");
    auto detected_portable = dfs::sys::resolve_portable_dir(portable_root);
    assert(detected_portable == portable_root);
    assert(dfs::sys::resolve_preferences_dir(portable_root, profile) == portable_root);
    assert(mc_resolve_dir({nullptr, fake_lad.c_str(), true, detected_portable}) ==
           portable_root / "user" / "memcards");
    assert(mc_resolve_dir({nullptr, nullptr, false, detected_portable}) ==
           portable_root / "user" / "memcards");
    assert(mc_resolve_dir({"/custom/mc", fake_lad.c_str(), true, detected_portable}) ==
           fs::path("/custom/mc"));

    // Linux non-portable installs default memcards under writable
    // XDG_DATA_HOME/dutyfree2000/memcards.
    fs::path fake_xdg = root / "xdg_data_home";
    fs::path fake_home = root / "fake_home";
    assert(mc_resolve_dir({nullptr, nullptr, false, {}, fake_xdg.c_str(), fake_home.c_str()}) ==
           fake_xdg / "dutyfree2000" / "memcards");
    assert(mc_resolve_dir({"", nullptr, false, {}, "", fake_home.c_str()}) ==
           fake_home / ".local" / "share" / "dutyfree2000" / "memcards");
    assert(mc_resolve_dir(
               {"/custom/linux/mc", nullptr, false, {}, fake_xdg.c_str(), fake_home.c_str()}) ==
           fs::path("/custom/linux/mc"));
    assert(mc_resolve_dir({nullptr, nullptr, false, detected_portable, fake_xdg.c_str(),
                           fake_home.c_str()}) == portable_root / "user" / "memcards");

    // The card is made in the folder that was resolved, and nowhere beside the program.
    auto win_cards = mc_resolve_dir({nullptr, fake_lad.c_str(), true});
    assert(mc_set_dir(win_cards.c_str()));
    assert(fake_disk().has(fake_lad / "DutyFree2000" / "memcards" / "mc0.ps2"));
    assert(!fake_disk().has("memcards"));
    mc_reset_state();
#if !defined(_WIN32) && !defined(__ANDROID__)
    assert(setenv("XDG_DATA_HOME", fake_xdg.c_str(), 1) == 0);
    assert(mc_set_dir(nullptr));
    assert(fake_disk().has(fake_xdg / "dutyfree2000" / "memcards" / "mc0.ps2"));
    assert(!fake_disk().has("memcards"));
    mc_reset_state();
#endif
}
} // namespace

int main(int argc, char **argv) {
    test_begin();
    CaseGroup group(argc, argv);
    group.run("a new card", a_new_card);
    group.run("save files", save_files);
    group.run("move and remount", move_and_remount);
    group.run("delete all", delete_all);
    group.run("format beside another", format_beside_another);
    group.run("format an erased card", format_an_erased_card);
    group.run("damaged parity card", damaged_parity_card);
    group.run("damaged raw super block", damaged_raw_super_block);
    group.run("damaged raw tables", damaged_raw_tables);
    group.run("damaged chains", damaged_chains);
    group.run("full card and truncation", full_card_and_truncation);
    group.run("moves and refused writes", moves_and_refused_writes);
    group.run("settings apart from cards", settings_apart_from_cards);
    group.run("card folders", card_folders);
    return test_finish();
}
