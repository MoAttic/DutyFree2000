// SPDX-License-Identifier: GPL-3.0-or-later
// The MoTech file table and the settings file over the fake disk: missing, large, linked and
// refused.
#include "dfs_check.h"
#include "fakes/fake_disk.h"
#include "qcommon/com_public.h"
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>

namespace fs = std::filesystem;

/** Reads a file through the table. Returns the status and fills the text on success. */
static int table_read(const MoTechFs &table, const char *path, size_t max, std::string &out) {
    void *data = nullptr;
    size_t size = 0;
    const int status = table.read(table.self, path, max, &data, &size);
    if (status == MOTECH_OK) {
        assert(static_cast<const char *>(data)[size] == '\0');
        out.assign(static_cast<const char *>(data), size);
        std::free(data);
    }
    return status;
}

static void table_checks(const fs::path &root) {
    const dfs::sys::HostFs files(root);
    const MoTechFs &table = *files.table();
    std::string out = "prior";
    assert(table_read(table, "file", 9, out) == MOTECH_ERR_NOT_FOUND && out == "prior");
    assert(table.write(table.self, "file", "a\0b", 3) == MOTECH_OK);
    assert(table_read(table, "file", 3, out) == MOTECH_OK && out == std::string("a\0b", 3));
    assert(table_read(table, "file", 2, out) == MOTECH_ERR_FORMAT);
    assert(table.write(table.self, "file", "", 0) == MOTECH_OK);
    assert(table_read(table, "file", 0, out) == MOTECH_OK && out.empty());
    assert(table.mkdir(table.self, "dir") == MOTECH_OK && table.mkdir(table.self, "dir") == 0);
    assert(table.mkdir(table.self, "file") == MOTECH_ERR_IO);
    assert(table.kind(table.self, "dir") == MOTECH_FS_DIR);
    assert(table.write(table.self, "dir", "x", 1) == MOTECH_ERR_IO);
    assert(table_read(table, "dir", 9, out) == MOTECH_ERR_IO);
    // A link is seen as a link and never read or replaced.
    dfs::test::fake_disk().link(root / "link");
    assert(table.kind(table.self, "link") == MOTECH_FS_SYMLINK);
    assert(table_read(table, "link", 9, out) == MOTECH_ERR_INVALID);
    assert(table.write(table.self, "link", "x", 1) == MOTECH_ERR_INVALID);
    assert(!motech_fs_contained(&table, ".", "link/below"));
    assert(table.write_private(table.self, "dir/secret", "key", 3) == MOTECH_OK);
    assert(dfs::test::fake_disk().owner_only.count((root / "dir/secret").string()) == 1);
    assert(table_read(table, "dir/secret", 3, out) == MOTECH_OK && out == "key");
    assert(table.write_private(table.self, "dir", "x", 1) == MOTECH_ERR_IO);
    assert(table.write_private(table.self, "link", "x", 1) == MOTECH_ERR_INVALID);
    // A move replaces the file there, and a refused one leaves both.
    assert(table.write(table.self, "new", "new", 3) == MOTECH_OK);
    assert(table.move(table.self, "new", "dir/secret") == MOTECH_OK);
    assert(table.kind(table.self, "new") == MOTECH_FS_MISSING);
    assert(table_read(table, "dir/secret", 3, out) == MOTECH_OK && out == "new");
    assert(table.move(table.self, "new", "file") == MOTECH_ERR_NOT_FOUND);
    assert(table.move(table.self, "dir", "file") == MOTECH_ERR_NOT_FOUND);
    assert(table.move(table.self, "link", "file") == MOTECH_ERR_INVALID);
    assert(table.move(table.self, "file", "link") == MOTECH_ERR_INVALID);
    assert(table.move(table.self, "file", "absent/file") == MOTECH_ERR_IO);
    assert(table.kind(table.self, "file") == MOTECH_FS_FILE);
    int count = 0;
    auto visit = [](void *user, const char *) {
        ++*static_cast<int *>(user);
        return 0;
    };
    assert(table.list(table.self, ".", visit, &count) == MOTECH_OK && count == 3);
    assert(table.list(table.self, "absent", visit, &count) == MOTECH_ERR_NOT_FOUND);
    // A file and a link are no folder that is merely absent.
    assert(table.list(table.self, "file", visit, &count) == MOTECH_ERR_IO);
    assert(table.list(table.self, "link", visit, &count) == MOTECH_ERR_IO && count == 3);
    assert(table.remove_all(table.self, "dir") == MOTECH_OK &&
           !dfs::test::fake_disk().has(root / "dir"));
}

static void config_checks(const fs::path &user) {
    dfs::Engine engine(user);
    engine.declare("volume", "5", [](const char *text) { return *text != 'x'; });
    assert(engine.load() == dfs::ConfigLoad::Missing);
    assert(engine.set("volume", "7") && engine.save());
    assert(engine.set("volume", "8") && engine.load() == dfs::ConfigLoad::Ok);
    assert(std::string_view(engine.get("volume")) == "7");
    assert(dfs::sys::write_atomic(user / "config.cfg", "seta volume x\n"));
    assert(engine.load() == dfs::ConfigLoad::Invalid);
    dfs::test::fake_disk().files.erase((user / "config.cfg").string());
    dfs::test::fake_disk().link(user / "config.cfg");
    assert(engine.load() == dfs::ConfigLoad::Unreadable && !engine.save());
}

int main() {
    test_begin();
    const fs::path root = "/profile";
    dfs::test::fake_disk().make_folders(root);
    table_checks(root);
    config_checks(root / "user");
    return test_finish();
}
