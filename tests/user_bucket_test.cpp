// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio_fake.h"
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

static std::shared_ptr<dfs::Engine> open(const fs::path &install) {
    return std::make_shared<dfs::Engine>(install / "user");
}

// Settings are written to user/config.cfg and survive a wiped or replaced packs/.
static void settings_survive_pack_wipe(const fs::path &root) {
    const auto install = root / "write";
    dfs::write_pack(install / "packs" / "us-2.0", "us-2.0", "d");
    OptionsStore store(open(install), fake_audio());
    assert(store.load().empty());
    TsOptions next;
    next.fov = 40;
    assert(store.request(next).empty());
    assert(fs::is_regular_file(install / "user" / "config.cfg"));
    assert(!fs::exists(install / "config.cfg"));
    assert(!fs::exists(install / "packs" / "us-2.0" / "config.cfg"));

    fs::remove_all(install / "packs");
    dfs::write_pack(install / "packs" / "eu-1.0", "eu-1.0", "e");
    OptionsStore reopened(open(install), fake_audio());
    assert(reopened.load().empty() && reopened.effective().fov == 40);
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
    assert((layers.layers() == std::vector<std::string>{"base", "alpha"}));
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

// Settings left in a pack folder or the root and the older settings.json are never read or touched.
static void no_fallback(const fs::path &root) {
    TsOptions saved;
    saved.fov = 35;
    OptionsStore first(open(root / "first"), fake_audio());
    assert(first.request(saved).empty());
    const auto text = get(root / "first/user/config.cfg");
    const std::string json = "{\"fov\": 35}";

    for (const char *where : {"", "packs/us-2.0", "us-2.0"}) {
        const auto install = root / (std::string("old-") + (*where ? where : "root"));
        dfs::write_pack(install / where, "us-2.0", "d");
        put(install / where / "config.cfg", text);
        put(install / "user/settings.json", json);
        OptionsStore store(open(install), fake_audio());
        assert(store.load().empty() && store.effective().fov == TsOptions{}.fov);

        auto changed = saved;
        changed.fov = 10;
        assert(store.request(changed).empty());
        assert(get(install / where / "config.cfg") == text);
        assert(get(install / "user/settings.json") == json);
        assert(get(install / "user/config.cfg").find("seta fov \"10\"") != std::string::npos);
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
