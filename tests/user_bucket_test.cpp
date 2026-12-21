// SPDX-License-Identifier: GPL-3.0-or-later
#include "qcommon/com_pack.h"
#include "ui/options_store.h"
#include <cassert>
#include <cstdlib>
#include <fstream>

namespace fs = std::filesystem;

static void put(const fs::path &path, const std::string &text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

static std::string get(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

// Settings are written to user/settings.json and survive a wiped or replaced packs/.
static void settings_survive_pack_wipe(const fs::path &root) {
    const auto install = root / "write";
    dfs::write_pack(install / "packs" / "us-2.0", "us-2.0", "d");
    OptionsStore store(install);
    assert(store.load().empty());
    TsOptions next;
    next.music = 40;
    assert(store.request(next).empty());
    assert(fs::is_regular_file(install / "user" / "settings.json"));
    assert(!fs::exists(install / "settings.json"));
    assert(!fs::exists(install / "packs" / "us-2.0" / "settings.json"));

    fs::remove_all(install / "packs");
    dfs::write_pack(install / "packs" / "eu-1.0", "eu-1.0", "e");
    OptionsStore reopened(install);
    assert(reopened.load().empty() && reopened.effective().music == 40);
}

// Only user/mods supplies mods. A mods folder inside a pack is ignored.
static void user_mods_only(const fs::path &root) {
    const auto pack = root / "mods-pack", user = root / "mods-user";
    dfs::write_pack(pack, "us-2.0", "d");
    put(pack / "textures/a.png", "base");
    put(pack / "mods/zed/textures/a.png", "pack-zed");
    put(pack / "mods/zed/textures/only-pack.png", "pack");
    put(user / "mods/alpha/textures/a.png", "user-alpha");
    put(user / "mods/alpha/mod.json", "{\"name\":\"alpha\"}");
    fs::create_directories(user / "mods/not a name");

    dfs::PackLayers layers(pack, user);
    assert(layers.layers().size() == 2 && layers.layers().back() == user / "mods/alpha");
    assert(get(*layers.resolve("textures/a.png")) == "user-alpha");
    assert(!layers.resolve("textures/only-pack.png"));

    dfs::PackLayers bare(pack);
    assert(bare.layers().size() == 1 && get(*bare.resolve("textures/a.png")) == "base");

    auto mod = OptionsStore::select_mod(user / "mods", "alpha");
    assert(mod && mod->name() == "alpha");
    put(pack / "mods/zed/mod.json", "{\"name\":\"zed\"}");
    bool refused = false;
    try {
        OptionsStore::select_mod(user / "mods", "zed");
    } catch (const std::invalid_argument &) {
        refused = true;
    }
    assert(refused);
}

// Settings left in a pack folder or the root are never read or touched.
static void no_fallback(const fs::path &root) {
    TsOptions saved;
    saved.music = 35;
    const auto text = options_to_json(saved);

    for (const char *where : {"", "packs/us-2.0", "us-2.0"}) {
        const auto install = root / (std::string("old-") + (*where ? where : "root"));
        dfs::write_pack(install / where, "us-2.0", "d");
        put(install / where / "settings.json", text);
        OptionsStore store(install);
        assert(store.load().empty() && store.effective().music == TsOptions{}.music);

        auto changed = saved;
        changed.music = 10;
        assert(store.request(changed).empty());
        assert(get(install / where / "settings.json") == text);
        assert(get(install / "user" / "settings.json") == options_to_json(changed));
    }
}

int main(int argc, char **argv) {
    assert(argc == 2);
    auto fresh = (fs::path(argv[1]) / "user-bucket.XXXXXX").string();
    assert(mkdtemp(fresh.data()));
    const fs::path root = fresh;
    settings_survive_pack_wipe(root);
    user_mods_only(root);
    no_fallback(root);
    fs::remove_all(root);
}
