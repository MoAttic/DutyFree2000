// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio_fake.h"
#include "dfs_check.h"
#include "fakes/fake_disk.h"
#include "fakes/fake_pack.h"
#include "qcommon/com_mod.h"
#include "qcommon/com_pack.h"
#include "sys/sys_disk.h"
#include "ui/options_store.h"
#include <cassert>

namespace fs = std::filesystem;
using dfs::test::fake_disk;
using dfs::test::put_pack;

static void put(const fs::path &path, const std::string &text) {
    fake_disk().put(path, text);
}

static std::string get(const fs::path &path) {
    return fake_disk().text(path);
}

static std::shared_ptr<dfs::Engine> open_engine(const fs::path &install) {
    return std::make_shared<dfs::Engine>(install / "user");
}

// Settings are written to user/config.cfg and survive a wiped or replaced packs/.
static void settings_survive_pack_wipe(const fs::path &root) {
    const auto install = root / "write";
    put_pack(install / "packs" / "us-2.0", "us-2.0", "d");
    OptionsStore store(open_engine(install), fake_audio());
    assert(store.load().empty());
    TsOptions next;
    next.fov = 40;
    assert(store.request(next).empty());
    assert(dfs::sys::is_file(install / "user" / "config.cfg"));
    assert(!fake_disk().has(install / "config.cfg"));
    assert(!fake_disk().has(install / "packs" / "us-2.0" / "config.cfg"));

    assert(dfs::sys::remove_tree(install / "packs"));
    put_pack(install / "packs" / "eu-1.0", "eu-1.0", "e");
    OptionsStore reopened(open_engine(install), fake_audio());
    assert(reopened.load().empty() && reopened.effective().fov == 40);
}

// Only user/mods supplies mods. A mods folder inside a pack is ignored. Every mod is used unless
// the launch names one, and the highest one wins.
static void user_mods_only(const fs::path &root) {
    const auto pack = root / "mods-pack", user = root / "mods-user";
    put_pack(pack, "us-2.0", "d");
    put(pack / "textures/a.png", "base");
    put(pack / "mods/zed/textures/a.png", "pack-zed");
    for (const std::string name : {"alpha", "beta"}) {
        put(user / "mods" / name / "textures/a.png", "user-" + name);
        put(user / "mods" / name / "mod.json", "{\"name\":\"" + name + "\"}");
    }
    put(user / "mods/alpha/textures/only-alpha.png", "alpha");
    put(user / "mods/broken/textures/a.png", "no manifest");
    fake_disk().make_folders(user / "mods/not a name");

    dfs::PackLayers layers(pack);
    assert(layers.layers().size() == 1 && get(*layers.resolve("textures/a.png")) == "base");

    const auto read = [](const dfs::ModSet &mods, const char *path) {
        const auto file = dfs::lookup_mods(mods, path);
        std::string text;
        for (int c = file ? std::getc(file.get()) : EOF; c != EOF; c = std::getc(file.get())) {
            text += static_cast<char>(c);
        }
        return file ? text : std::string("none");
    };
    const auto all = dfs::load_mods(user / "mods", "");
    assert(all.size() == 2);
    assert(read(all, "TEXTURES/A.PNG") == "user-beta");
    assert(read(all, "textures/only-alpha.png") == "alpha");
    const auto one = dfs::load_mods(user / "mods", "alpha");
    assert(one.size() == 1 && read(one, "textures/a.png") == "user-alpha");
    assert(dfs::load_mods(user / "absent", "").empty());

    put(pack / "mods/zed/mod.json", "{\"name\":\"zed\"}");
    bool refused = false;
    try {
        dfs::load_mods(user / "mods", "zed");
    } catch (const std::invalid_argument &) {
        refused = true;
    }
    assert(refused);
}

// Settings left in a pack folder or the root and the older settings.json are never read or touched.
static void no_fallback(const fs::path &root) {
    TsOptions saved;
    saved.fov = 35;
    OptionsStore first(open_engine(root / "first"), fake_audio());
    assert(first.request(saved).empty());
    const auto text = get(root / "first/user/config.cfg");
    const std::string json = "{\"fov\": 35}";

    for (const char *where : {"", "packs/us-2.0", "us-2.0"}) {
        const auto install = root / (std::string("old-") + (*where ? where : "root"));
        put_pack(install / where, "us-2.0", "d");
        put(install / where / "config.cfg", text);
        put(install / "user/settings.json", json);
        OptionsStore store(open_engine(install), fake_audio());
        assert(store.load().empty() && store.effective().fov == TsOptions{}.fov);

        auto changed = saved;
        changed.fov = 10;
        assert(store.request(changed).empty());
        assert(get(install / where / "config.cfg") == text);
        assert(get(install / "user/settings.json") == json);
        assert(get(install / "user/config.cfg").find("seta fov \"10\"") != std::string::npos);
    }
}

int main() {
    test_begin();
    const fs::path root = "/bucket";
    fake_disk().make_folders(root);
    settings_survive_pack_wipe(root);
    user_mods_only(root);
    no_fallback(root);
    return test_finish();
}
