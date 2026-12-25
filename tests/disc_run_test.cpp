// SPDX-License-Identifier: GPL-3.0-or-later
// The disc run helper against a faked extractor: one shared read only extraction, and no copy of
// the disc or the pack in any run folder.
#include "dfs_check.h"
#include "disc_run.h"
#include "fakes/scratch_folder.h"

namespace fs = std::filesystem;
using namespace dfs::test;

namespace {
constexpr const char *kEdition = "us-2.0";

/** Writes what a real extraction leaves, a disc image and a pack manifest. */
void fake_extract(const fs::path &pack) {
    write_file(pack / "disc.bin", "disc");
    dfs::write_pack(pack, kEdition, "digest");
}

bool writable(const fs::path &path) {
    return (fs::status(path).permissions() & fs::perms::owner_write) != fs::perms::none;
}

size_t entries(const fs::path &folder) {
    size_t count = 0;
    for (const auto &entry : fs::directory_iterator(folder)) {
        (void)entry;
        ++count;
    }
    return count;
}

/** Two runs share one extraction and neither run folder gets any of it. */
void runs_share_one_extraction(const fs::path &root) {
    int extractions = 0;
    const auto extract = [&](const fs::path &pack) {
        ++extractions;
        fake_extract(pack);
    };
    const auto data = shared_disc_data(root / "shared", kEdition, 1, extract);
    CHECK(shared_disc_data(root / "shared", kEdition, 1, extract) == data);
    CHECK(extractions == 1);
    CHECK(entries(root / "shared") == 1);
    const auto pack = data / "dutyfree2000" / "packs" / kEdition;
    CHECK(!writable(pack) && !writable(pack / "disc.bin"));

    for (int i = 0; i < 2; ++i) {
        const RunDir run(root / "runs", "disc");
        const std::string command =
            disc_run_command({run.path(), data, "/bin/game", "A=1", "/usr/share", 9});
        CHECK(command.find("--disc") == std::string::npos);
        CHECK(command.find("XDG_DATA_DIRS=\"" + data.string() + ":/usr/share\"") !=
              std::string::npos);
        CHECK(command.find("XDG_DATA_HOME=\"" + (run.path() / "xdg").string() + "\"") !=
              std::string::npos);
        CHECK(!holds_disc_data(run.path()));
        run.pass();
        CHECK(!fs::exists(run.path()));
    }
    set_read_only(data, false);
}

/** A run that does not pass keeps its folder, and a copy of the disc in one is found. */
void failed_run_stays(const fs::path &root) {
    fs::path kept;
    {
        const RunDir run(root / "failed", "disc");
        kept = run.path();
    }
    CHECK(fs::is_directory(kept));
    fs::create_directories(kept / "xdg");
    CHECK(!holds_disc_data(kept));
    write_file(kept / "xdg" / "disc.bin", "disc");
    CHECK(holds_disc_data(kept));
}

bool throws(const std::function<void()> &action) {
    try {
        action();
    } catch (const std::exception &) {
        return true;
    }
    return false;
}

/** A failed extraction publishes nothing, and a folder with no whole pack is refused. */
void bad_data_is_refused(const fs::path &root) {
    CHECK(throws([&] {
        shared_disc_data(root / "broken", kEdition, 1, [](const fs::path &pack) {
            write_file(pack / "disc.bin", "half");
            throw std::runtime_error("bad disc");
        });
    }));
    CHECK(entries(root / "broken") == 0);
    fs::create_directories(root / "stale" / "us-2.0-schema1");
    CHECK(throws([&] { shared_disc_data(root / "stale", kEdition, 1, fake_extract); }));
}

void scratch_root_has_no_default() {
    CHECK(scratch_root("/somewhere") == fs::path("/somewhere"));
    CHECK(throws([] { scratch_root(nullptr); }));
    CHECK(throws([] { scratch_root(""); }));
    CHECK(throws([] { scratch_root("relative"); }));
}
} // namespace

int main() {
    test_begin();
    const ScratchFolder scratch("df-disc-run");
    runs_share_one_extraction(scratch.path());
    failed_run_stays(scratch.path());
    bad_data_is_refused(scratch.path());
    scratch_root_has_no_default();
    return test_finish();
}
