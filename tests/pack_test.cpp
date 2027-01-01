// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "fakes/fake_disk.h"
#include "fakes/fake_pack.h"
#include "sys/sys_asset.h"
#include "sys/sys_disk.h"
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

static void manifest_checks(const fs::path &root) {
    const auto pack = root / "manifest";
    put_pack(pack, "us-2.0", "abc123");
    for (const char *dir : dfs::pack_dirs)
        assert(dfs::sys::is_folder(pack / dir));
    assert(get(pack / "pack.json") ==
           "{\"game\":\"dutyfree2000\",\"edition\":\"us-2.0\",\"sha256\":\"abc123\"}\n");
    auto manifest = dfs::read_pack_manifest(pack);
    assert(manifest && manifest->game == "dutyfree2000" && manifest->edition == "us-2.0" &&
           manifest->sha256 == "abc123");
    // Writing again keeps every file the player placed in the pack.
    put(pack / "textures/wall.png", "png");
    put_pack(pack, "us-2.0", "abc123");
    assert(get(pack / "textures/wall.png") == "png");

    const auto bad = root / "bad-manifest";
    for (const char *text : {"", "[]", "{\"game\":\"other\",\"edition\":\"a\",\"sha256\":\"b\"}",
                             "{\"game\":\"dutyfree2000\",\"edition\":\"\",\"sha256\":\"b\"}",
                             "{\"game\":\"dutyfree2000\",\"edition\":\"a\"}",
                             "{\"game\":\"dutyfree2000\",\"edition\":1,\"sha256\":\"b\"}"}) {
        put(bad / "pack.json", text);
        assert(!dfs::read_pack_manifest(bad));
    }
}

static void layer_checks(const fs::path &root) {
    const auto pack = root / "layers", user = root / "layers-user";
    put_pack(pack, "eu", "d");
    put(pack / "textures/a.png", "base");
    put(pack / "textures/only-base.png", "base");
    // Expansions apply by name and mods apply after every expansion.
    put(pack / "expansions/b-two/textures/a.png", "b-two");
    put(pack / "expansions/a-one/textures/a.png", "a-one");
    put(pack / "expansions/a-one/textures/exp.png", "a-one");
    put(user / "mods/zed/textures/a.png", "zed");
    put(user / "mods/alpha/textures/a.png", "alpha");
    put(user / "mods/alpha/textures/mod-only.png", "alpha");
    fake_disk().make_folders(user / "mods/not a name");
    put(user / "mods/not a name/textures/a.png", "bad");

    dfs::PackLayers layers(pack, user);
    assert((layers.layers() == std::vector<std::string>{"base", "a-one", "b-two", "alpha", "zed"}));
    auto text = [&](std::string_view path) {
        auto found = layers.resolve(path);
        return found ? get(*found) : std::string("none");
    };
    assert(text("textures/a.png") == "zed");
    assert(text("textures/only-base.png") == "base");
    assert(text("textures/exp.png") == "a-one");
    assert(text("textures/mod-only.png") == "alpha");
    assert(text("textures/missing.png") == "none");
    assert(text("../escape") == "none" && text("/etc/passwd") == "none");
    // A pack path is lowercase, and a link inside a layer never counts as a file.
    assert(text("textures/A.png") == "none");
    fake_disk().link(user / "mods/zed/textures/only-base.png");
    assert(text("textures/only-base.png") == "base");
    // The same tree resolves the same way every time.
    dfs::PackLayers again(pack, user);
    assert(again.layers() == layers.layers());
}

// No cap: many layers and many files all resolve, and the last layer wins.
static void many_layers(const fs::path &root) {
    const auto many = root / "many", many_user = root / "many-user";
    put_pack(many, "us-2.0", "d");
    constexpr int count = 260;
    for (int i = 0; i < count; ++i) {
        std::string name = "m" +
                           std::string(i < 10    ? "00"
                                       : i < 100 ? "0"
                                                 : "") +
                           std::to_string(i);
        put(many_user / "mods" / name / "defs/shared.json", name);
        put(many_user / "mods" / name / ("defs/f" + std::to_string(i) + ".json"), name);
    }
    dfs::PackLayers big(many, many_user);
    assert(big.layers().size() == count + 1);
    auto shared = big.resolve("defs/shared.json");
    assert(shared && get(*shared) == "m259");
    for (int i = 0; i < count; ++i)
        assert(big.resolve("defs/f" + std::to_string(i) + ".json"));
}

int main(int argc, char **argv) {
    test_begin();
    const fs::path root = "/pack";
    fake_disk().make_folders(root);
    CaseGroup cases(argc, argv);
    cases.run("manifest", [&] { manifest_checks(root); });
    cases.run("layers", [&] { layer_checks(root); });
    cases.run("many_layers", [&] { many_layers(root); });
    return test_finish();
}
