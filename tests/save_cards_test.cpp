// SPDX-License-Identifier: GPL-3.0-or-later
// The two cards of the player: what goes in and out, the handles of open files, and the calls on
// files and folders that the save code makes.
#include "dfs_check.h"
#include "fakes/fake_disk.h"
#include "sys/sys_save.h"
#include <array>
#include <cstring>
#include <string>
#include <vector>

namespace {
namespace mc = dfs::sys::mc;
namespace save = dfs::sys::save;

/** The card folder of every case, on the fake disk. */
const std::string folder = "/cards";

/** The places in an entry of a listing and in the block of setinfo. */
constexpr size_t kModified = 8, kSize = 16, kMode = 20, kName = 32, kDates = 16;

mc::Card &first() {
    return *save::card(0, 0);
}
int open(const char *path, unsigned flags) {
    return save::open(0, 0, path, flags);
}
/** The entries of the first card that a pattern finds. */
std::vector<mc::TableEntry> list(const char *pattern) {
    std::vector<mc::TableEntry> entries;
    CHECK(first().getdir(pattern, false, entries, 8) == static_cast<int>(entries.size()));
    return entries;
}
std::string name_of(const mc::TableEntry &entry) {
    return reinterpret_cast<const char *>(entry.data() + kName);
}
unsigned mode_of(const mc::TableEntry &entry) {
    return entry[kMode] | static_cast<unsigned>(entry[kMode + 1]) << 8;
}

/** A folder and a file: written in two parts, listed, read back, renamed and dated. */
void file_calls() {
    const int free = first().free_clusters();
    CHECK(free > 0 && first().formatted());
    CHECK(open("/BESLUS-TEST", save::kMakeFolder) == 0);
    CHECK(open("/BESLUS-TEST", save::kMakeFolder) == 0); // already there
    int file = open("/BESLUS-TEST/data", 0x203);
    CHECK(file >= 0);
    const std::string head = "012", data = "3456789abcdefghij";
    const auto bytes = [](const std::string &text) {
        return std::span(reinterpret_cast<const uint8_t *>(text.data()), text.size());
    };
    CHECK(save::card_of(file).write(file, bytes(head), bytes(data)) == 20);
    CHECK(save::card_of(file).close(file) == 0);
    CHECK(save::card_of(file).close(file) == save::kMissing); // closed already
    CHECK(first().free_clusters() < free);
    const auto inside = list("/BESLUS-TEST/*"), root = list("/*");
    uint32_t size = 0;
    std::memcpy(&size, inside[0].data() + kSize, sizeof size);
    CHECK(inside.size() == 1 && name_of(inside[0]) == "data" && size == 20);
    CHECK(mode_of(inside[0]) == 0x8497);
    CHECK(root.size() == 1 && name_of(root[0]) == "BESLUS-TEST" && root[0][kMode] == 0x27);
    CHECK(list("/NOPE*").empty());

    file = open("/BESLUS-TEST/data", 1);
    std::array<uint8_t, 8> part{};
    CHECK(first().seek(file, 5, 0) == 5 && first().read(file, part) == 8);
    CHECK(std::memcmp(part.data(), "56789abc", part.size()) == 0);
    CHECK(first().seek(file, 0, 2) == 20 && first().close(file) == 0);
    CHECK(first().chdir("/BESLUS-TEST") == 0 && first().cwd() == "/BESLUS-TEST");
    file = open("data", 1);
    CHECK(file >= 0 && first().close(file) == 0);
    CHECK(first().chdir("/NODIR") < 0);

    CHECK(first().move("/BESLUS-TEST/data", "/BESLUS-TEST/renamed") == 0);
    std::array<uint8_t, 64> info = {0, 12, 30, 10, 5, 6, 0xe8, 7, 0, 13, 31, 11, 5, 6, 0xe9, 7};
    info[kMode] = 0x95;
    info[kMode + 1] = 0x84;
    CHECK(first().setinfo("/BESLUS-TEST/renamed", 7, info.data()) == 0);
    CHECK(open("/BESLUS-TEST/renamed", 2) < 0);
    info[kMode] = 0x97;
    CHECK(first().setinfo("/BESLUS-TEST/renamed", 4, info.data()) == 0);
    CHECK(std::memcmp(list("/BESLUS-TEST/*")[0].data(), info.data(), kDates) == 0);
}

/** A new save folder takes the attributes of the game, keeps its dates and then takes a new
 *  modified time. All of it is still there, with the save inside, when the card goes back in. */
void folder_info() {
    CHECK(first().format(true) == 0);
    CHECK(open("/BESLUS-TEST", save::kMakeFolder) == 0);
    const int file = open("/BESLUS-TEST/data", 0x203);
    const std::array<uint8_t, 4> data = {'s', 'a', 'v', 'e'};
    CHECK(first().write(file, {}, data) == 4 && first().close(file) == 0);
    const auto fresh = list("/*")[0];

    // The block of the game names attributes only, so its empty dates must not arrive.
    std::array<uint8_t, 64> info{};
    info[kMode] = 0x2f;
    CHECK(first().setinfo("/BESLUS-TEST", 4, info.data()) == 0);
    const auto guarded = list("/*")[0];
    CHECK(mode_of(guarded) == 0x802f);
    CHECK(std::memcmp(guarded.data(), fresh.data(), kDates) == 0);

    const std::array<uint8_t, 8> modified = {0, 13, 31, 11, 5, 6, 0xe9, 7};
    std::memcpy(info.data() + kModified, modified.data(), modified.size());
    info[kMode] = 0;
    CHECK(first().setinfo("/BESLUS-TEST", 2, info.data()) == 0);
    CHECK(save::insert(false, false) && save::insert(true, false));
    const auto stored = list("/*")[0];
    CHECK(mode_of(stored) == 0x802f);
    CHECK(std::memcmp(stored.data(), fresh.data(), kModified) == 0);
    CHECK(std::memcmp(stored.data() + kModified, modified.data(), modified.size()) == 0);

    std::array<uint8_t, 4> read{};
    const int again = open("/BESLUS-TEST/data", 1);
    CHECK(first().read(again, read) == 4 && read == data && first().close(again) == 0);
}

/** Refused paths, deletion and the format calls. */
void removal_and_format() {
    CHECK(open("/BESLUS-TEST", save::kMakeFolder) == 0);
    const int file = open("/BESLUS-TEST/renamed", 0x203);
    CHECK(file >= 0 && first().close(file) == 0);
    CHECK(open("/BESLUS-TEST/none", 1) == save::kMissing);
    CHECK(open("../../etc/passwd", 1) < 0);
    CHECK(first().remove("/BESLUS-TEST") == -6);
    CHECK(first().remove("/BESLUS-TEST/renamed") == 0);
    CHECK(first().remove("/BESLUS-TEST/renamed") == save::kMissing);
    CHECK(first().remove("/BESLUS-TEST") == 0);
    CHECK(first().free_entries("/") > 0);
    CHECK(first().format(false) == 0 && !first().formatted());
    CHECK(first().format(true) == 0 && first().formatted());
}

/** The second port takes its own card, and a handle names the card that it is on. */
void two_cards() {
    CHECK(!save::card(1, 0) && !save::card(0, 1) && !save::card(2, 0));
    CHECK(save::insert(true, true));
    CHECK(save::card(1, 0) && save::card(1, 0)->formatted());
    CHECK(save::open(1, 0, "/SLOT-TWO", save::kMakeFolder) == 0);
    CHECK(dfs::test::fake_disk().text(folder + "/mc1.ps2").size() == 8650752);
    CHECK(open("/SLOT-TWO", 1) < 0 && list("/*").empty());
    const int one = open("/a", 0x203), two = save::open(1, 0, "/a", 0x203);
    CHECK(&save::card_of(one) == save::card(0, 0) && &save::card_of(two) == save::card(1, 0));
}

/** Cards that left, and handles that name no file. */
void ejected_cards() {
    CHECK(save::insert(true, true) && save::insert(true, false));
    CHECK(!save::card(1, 0) && save::open(1, 0, "/a", 1) == save::kNoCard);
    const int file = open("/a", 0x203);
    CHECK(save::insert(false, true));
    CHECK(!save::card(0, 0) && open("/a", 1) == save::kNoCard);
    CHECK(save::card_of(file).close(file) == save::kMissing);
    CHECK(save::card_of(-1).close(-1) == save::kMissing);
    CHECK(save::insert(true, false));
}

/** A card that does not open leaves the other one out as well. */
void failed_mount() {
    auto &disk = dfs::test::fake_disk();
    CHECK(save::insert(false, false));
    disk.put(folder + "/mc1.ps2", "corrupt");
    CHECK(!save::insert(true, true) && !save::card(0, 0) && !save::card(1, 0));
    disk.files.erase(folder + "/mc1.ps2");
    CHECK(save::insert(true, false) && save::card(0, 0));
}
} // namespace

int main(int argc, char **argv) {
    test_begin();
    CaseGroup group(argc, argv);
    const auto run = [&](const char *name, void (*body)()) {
        group.run(name, [&] {
            CHECK(save::open_folder(folder.c_str()));
            body();
            // Every file of the run is a card image in the card folder.
            for (const auto &[path, bytes] : dfs::test::fake_disk().files) {
                CHECK(path.starts_with(folder + "/"));
            }
        });
    };
    run("file calls", file_calls);
    run("removal and format", removal_and_format);
    run("two cards", two_cards);
    run("ejected cards", ejected_cards);
    run("failed mount", failed_mount);
    run("folder info", folder_info);
    return test_finish();
}
