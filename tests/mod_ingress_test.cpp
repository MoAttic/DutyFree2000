// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "fakes/fake_disk.h"
#include "iop/cd.h"
#include "sys/sys_disk.h"
#include "ui/options_store.h"
#include <cassert>
#include <cstdlib>
#include <cstring>

namespace fs = std::filesystem;
using dfs::ModPack;
using dfs::test::fake_disk;

uint8_t *g_ram = nullptr;
[[noreturn]] void shim_missing(const std::string &what) {
    throw std::runtime_error(what);
}
void k_call_guest(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {
    std::abort();
}

static void write_file(const fs::path &file, std::string_view bytes) {
    fake_disk().put(file, bytes);
}

static void manifests(const fs::path &root) {
    assert(ModPack::discover(root).empty());
    for (auto name :
         {"", ".", "..", "/absolute", "../x", "a/b", "x\\y", "Upper", "a.b", "a b", "c:x"})
        assert(!ModPack::load(root, name) && !dfs::valid_mod_name(name));
    assert(dfs::valid_mod_name(std::string(64, 'a')));
    assert(!dfs::valid_mod_name(std::string(65, 'a')));
    assert(!dfs::valid_mod_name(std::string("abc\0def", 7)));
    for (auto text :
         {"", "{", "null", "[]", "{}", R"({"name":2})", R"({"name":"other"})",
          R"({"name":"../bad"})", R"({"name":"bad","name":"bad"})", R"({"name":"bad","root":".."})",
          R"({"name":"bad"}junk)", R"({"name":[{}]})"}) {
        write_file(root / "bad/mod.json", text);
        assert(!ModPack::load(root, "bad"));
    }
    std::string valid = R"({"name":"bad"})";
    write_file(root / "bad/mod.json", valid + '\0' + "junk");
    assert(!ModPack::load(root, "bad"));
    write_file(root / "bad/mod.json", valid + std::string(4096, ' '));
    write_file(root / "z/mod.json", R"({"name":"z"})");
    write_file(root / "a_1-x/mod.json", R"( { "name" : "a_1-x" } )");
    fake_disk().link(root / "alias");
    fake_disk().make_folders(root / "link");
    write_file(root / "outside", R"({"name":"link"})");
    fake_disk().link(root / "link/mod.json");
    // A file no lookup could ask for refuses its whole pack and is named.
    write_file(root / "upper/mod.json", R"({"name":"upper"})");
    write_file(root / "upper/pak/BIG.PAK", "x");
    try {
        ModPack::load(root, "upper");
        assert(false);
    } catch (const std::invalid_argument &refused) {
        assert(std::strstr(refused.what(), "upper/pak/BIG.PAK is not a lowercase pack path"));
    }
    assert((ModPack::discover(root) == std::vector<std::string>{"a_1-x", "z"}));
    // Without a name every mod that loads is used, in name order, and the others are left out.
    const auto all = dfs::load_mods(root, "");
    assert(all.size() == 2 && all[0].name() == "a_1-x" && all[1].name() == "z");
    try {
        dfs::load_mods(root, "bad");
        assert(false);
    } catch (const std::invalid_argument &) {
    }
}

static ModPack selection(const fs::path &root) {
    char elf[] = "program", names[] = "symbols", disc[] = "disc", flag[] = "--mod", mod[] = "a_1-x";
    char invalid[] = "../escape";
    char *args[]{flag, mod, elf, names, disc};
    auto launch = dfs::parse_command(args);
    assert(launch && launch->elf == elf && launch->names == names && launch->disc == disc);
    char *tail[]{elf, flag, mod, flag, mod};
    assert(dfs::parse_command({tail, 3})->mod == mod);
    assert(!dfs::parse_command(tail) && !dfs::parse_command({tail, 2}));
    assert(!dfs::parse_command({args, 2}));
    for (auto arg : {invalid, flag, static_cast<char *>(nullptr)}) {
        tail[2] = arg;
        assert(!dfs::parse_command({tail, 3}));
    }
    // A file that no lookup could ask for is refused by name.
    write_file(root / mod / "PAK/BIG.PAK", "x");
    std::string refusal;
    try {
        dfs::load_mods(root, mod);
    } catch (const std::invalid_argument &error) {
        refusal = error.what();
    }
    assert(refusal.find("a_1-x/PAK/BIG.PAK") != refusal.npos);
    assert(dfs::sys::remove_tree(root / mod / "PAK"));
    auto pack = dfs::load_mods(root, launch->mod);
    assert(pack.size() == 1 && pack[0].name() == mod && !pack[0].lookup("mod.json"));
    return pack[0];
}

static void traversal(const fs::path &dir, const ModPack &pack) {
    auto root = dir / "mods" / pack.name();
    fake_disk().link(root / "redirect");
    fake_disk().link(root / "link");
    for (auto path : {"", ".", "..", "../disc/base", "/base", "c:/base", "a//b", "a/", "a/./b",
                      "a/../b", "a\\..\\base", "redirect/base", "link"}) {
        try {
            pack.lookup(path);
            assert(false);
        } catch (const std::invalid_argument &) {
        } catch (const std::system_error &) {
        }
    }
    assert(!dfs::sys::valid_asset_path(std::string("a\0b", 3)));
    assert(!pack.lookup("absent"));
}

/** Wraps a pack as the lookup the CD server takes. */
static CdLookup lookup_of(const ModPack &pack) {
    return [pack](std::string_view path) { return pack.lookup(path); };
}

static void assets(const fs::path &dir, const ModPack &pack) {
    auto base = dir / "disc";
    auto root = dir / "mods" / pack.name();
    write_file(base / "base", "original");
    write_file(base / "link", "blocked");
    write_file(base / "dir/item", "old");
    write_file(root / "dir/item", std::string(2048, 'a') + "tail");
    write_file(root / "empty", "");
    traversal(dir, pack);
    assert(cd_open(base.c_str(), lookup_of(pack)));
    uint32_t size, sector, again;
    uint8_t data[4096], date[8];
    assert(cd_find_file("cdrom0:\\dir\\item;1", &size, &sector, date) && size == 2052);
    assert(cd_find_file("dir/item", nullptr, &again, nullptr) && again == sector);
    assert(cd_read_sectors(sector, 2, data) == 2 && data[2047] == 'a' && data[2052] == 0);
    assert(cd_read_sectors(sector + 1, 1, data) == 1 && !std::memcmp(data, "tail", 4) && !data[4]);
    assert(cd_find_file("base", &size, &again, nullptr) && size == 8 && again != sector);
    assert(cd_read_sectors(again, 1, data) == 1 && !std::memcmp(data, "original", 8));
    assert(cd_read_sectors(sector, 1, data) == 1 && data[0] == 'a');
    assert(cd_read_sectors(again, 1, data) == 1 && !std::memcmp(data, "original", 8));
    assert(cd_find_file("empty", &size, nullptr, nullptr) && size == 0);
    for (auto path :
         {"missing", "link", "redirect/base", "cdrom0:\\..\\base", "dir/../base", "//base"})
        assert(!cd_find_file(path, nullptr, nullptr, nullptr));
    assert(cd_open(base.c_str()));
    assert(cd_find_file("dir/item", &size, &sector, nullptr) && size == 3);
    assert(cd_read_sectors(sector, 1, data) == 1 && !std::memcmp(data, "old", 3));
    assert(!g_ram);
}

// Synthetic ISO with two entries sharing the same underlying sector.
static void image(const fs::path &dir, const ModPack &pack) {
    std::string bytes(19 * 2048, '\0');
    auto put = [&](size_t at, uint32_t number) { std::memcpy(&bytes[at], &number, 4); };
    size_t descriptor = 16 * 2048;
    bytes.replace(descriptor + 1, 5, "CD001");
    put(descriptor + 158, 17);
    put(descriptor + 166, 2048);
    size_t record = 17 * 2048;
    for (std::string name : {"ITEM;1", "BASE;1"}) {
        bytes[record] = 40;
        put(record + 2, 18);
        put(record + 10, 4);
        bytes[record + 32] = name.size();
        bytes.replace(record + 33, name.size(), name);
        record += 40;
    }
    bytes.replace(18 * 2048, 4, "disc");
    write_file(dir / "base.iso", bytes);
    write_file(dir / "mods" / pack.name() / "item", "loose");
    assert(cd_open((dir / "base.iso").c_str(), lookup_of(pack)));
    uint32_t size, sector;
    uint8_t data[2048];
    assert(cd_find_file("ITEM;1", &size, &sector, nullptr) && size == 5 && sector >= 19);
    assert(cd_read_sectors(sector, 1, data) == 1 && !std::memcmp(data, "loose", 5));
    assert(cd_find_file("BASE", &size, &sector, nullptr) && size == 4 && sector == 18);
    assert(cd_read_sectors(sector, 1, data) == 1 && !std::memcmp(data, "disc", 4));
    // In an installed edition a file of the mod wins over a built one.
    const CdBuild build = [](std::string_view) {
        return std::optional(std::vector<uint8_t>{'b', 'u', 'i', 'l', 't', '!'});
    };
    cd_mount({19, {{"ITEM", {17, 1}}, {"BASE", {18, 1}}}}, lookup_of(pack), build);
    assert(cd_find_file("ITEM;1", &size, &sector, nullptr) && size == 5 && sector == 20);
    assert(cd_find_file("BASE", &size, &sector, nullptr) && size == 6 && sector == 18);
    assert(cd_read_sectors(sector, 1, data) == 1 && !std::memcmp(data, "built!", 6));
}

int main() {
    test_begin();
    const fs::path dir = "/ingress";
    const auto root = dir / "mods";
    fake_disk().make_folders(root);
    manifests(root);
    auto pack = selection(root);
    assets(dir, pack);
    image(dir, pack);
    return test_finish();
}
