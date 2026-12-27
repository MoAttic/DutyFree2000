// SPDX-License-Identifier: GPL-3.0-or-later
// The first run glue of the standalone game: what it hands Shimmy, the callbacks Shimmy calls back
// and what each answer of Shimmy does. Shimmy and the extractor are faked.
#include "dfs_check.h"
#include "fakes/fake_standalone.h"
#include <algorithm>

namespace fs = std::filesystem;
using df::host::fake_disk;

namespace {

StandaloneOptions options() {
    StandaloneOptions opts{};
    opts.exe_dir = fs::path("/opt/df");
    opts.xdg_data_home = "/home/p/.local/share";
    opts.xdg_data_dirs = "/nowhere";
    opts.home = "/home/p";
    opts.slug = "timesplitters";
    opts.disc_env = "";
    opts.no_dialog = true;
    return opts;
}

int launch(const StandaloneOptions &opts) {
    char program[] = "timesplitters";
    return standalone_launch(program, fake::boot, opts);
}

void the_options_reach_the_first_run() {
    fake::reset();
    auto opts = options();
    CHECK(launch(opts) == 0);
    const auto &run = fake::state.run;
    CHECK(run.calls == 1 && run.install_dir == "/opt/df" && run.media.empty());
    CHECK(!run.media_force && run.display == SHIMMY_FIRSTRUN_DISPLAY_NO);
    CHECK(run.xdg_data_home == "/home/p/.local/share" && run.home == "/home/p");
    // The folder of the package slug is scanned beside the data folder of the game.
    CHECK(run.extra_dirs == std::vector<std::string>{"/home/p/.local/share/timesplitters"});
    CHECK(run.gui_runner == nullptr);

    opts.slug = "dutyfree2000";
    launch(opts);
    CHECK(fake::state.run.extra_dirs.empty());
    fake_disk().put("/opt/df/portable.txt", "portable\n");
    launch(options());
    CHECK(fake::state.run.extra_dirs.empty());
}

void a_named_disc_extracts_and_an_environment_disc_does_not_force() {
    fake::reset();
    auto opts = options();
    opts.disc_env = "/media/env.iso";
    launch(opts);
    CHECK(fake::state.run.media == "/media/env.iso" && !fake::state.run.media_force);
    opts.disc_path = "/media/named.chd";
    launch(opts);
    CHECK(fake::state.run.media == "/media/named.chd" && fake::state.run.media_force);
    opts.disc_path.clear();
    opts.disc_env.reset();
    fake::state.env["DUTYFREE2000_DISC"] = "/media/from-env.bin";
    launch(opts);
    CHECK(fake::state.run.media == "/media/from-env.bin" && !fake::state.run.media_force);
}

void the_window_shows_only_with_a_display() {
    fake::reset();
    auto opts = options();
    opts.no_dialog = false;
    opts.has_display = true;
    opts.gui_runner = [](const ShimmyGameDescriptor *) { return 0; };
    launch(opts);
    CHECK(fake::state.run.display == SHIMMY_FIRSTRUN_DISPLAY_YES);
    CHECK(fake::state.run.gui_runner == opts.gui_runner);
    opts.has_display.reset();
    launch(opts);
    CHECK(fake::state.run.display == SHIMMY_FIRSTRUN_DISPLAY_NO);
    fake::state.env["DISPLAY"] = ":0";
    launch(opts);
    CHECK(fake::state.run.display == SHIMMY_FIRSTRUN_DISPLAY_YES);
    opts.no_dialog = true;
    launch(opts);
    CHECK(fake::state.run.display == SHIMMY_FIRSTRUN_DISPLAY_NO);
}

/** A first run that answers one status with a folder to boot from. */
int answered(ShimmyFirstRunStatus status, bool boots, const char *root = "/root") {
    fake::state.messages.clear();
    fake::state.first_run = [=](const ShimmyGameDescriptor &, const ShimmyFirstRunOptions &,
                                ShimmyFirstRunResult &result) {
        std::snprintf(result.ready_dir, sizeof result.ready_dir, "/ready");
        std::snprintf(result.root, sizeof result.root, "%s", root);
        std::snprintf(result.err, sizeof result.err, "disk full");
        result.launch = boots;
        return status;
    };
    return launch(options());
}

void every_first_run_answer_has_its_exit() {
    fake::reset();
    fake::put_edition("/ready", "SLES_500.78");
    CHECK(answered(SHIMMY_FIRSTRUN_READY, true) == 41);
    CHECK(answered(SHIMMY_FIRSTRUN_EXTRACTED, true) == 42);
    CHECK(answered(SHIMMY_FIRSTRUN_WIZARD, true) == 43);
    CHECK(fake::state.boots.size() == 3 && fake::state.boots.back().folder == "/ready");
    CHECK(answered(SHIMMY_FIRSTRUN_WIZARD, false) == 0);
    CHECK(answered(SHIMMY_FIRSTRUN_CANCELLED, true) == 0);
    CHECK(answered(SHIMMY_FIRSTRUN_NO_MEDIA, false) == 3);
    CHECK(fake::state.messages.find("/home/p/.local/share/dutyfree2000") != std::string::npos);
    CHECK(answered(SHIMMY_FIRSTRUN_ERROR, false) == 1);
    CHECK(fake::state.messages == "DutyFree2000: disk full\n");
    CHECK(answered(SHIMMY_FIRSTRUN_ERROR, false, "") == 3);
    CHECK(fake::state.boots.size() == 3);
    fake_disk().remove_tree("/ready");
    CHECK(answered(SHIMMY_FIRSTRUN_READY, true) == 1);
    CHECK(fake::state.messages.find("has no boot image") != std::string::npos);
}

/** Runs the first run with a check of the descriptor while it is alive. */
void with_descriptor(
    const std::function<void(const ShimmyGameDescriptor &, const ShimmyFirstRunOptions &)> &check) {
    bool called = false;
    fake::state.first_run = [&](const ShimmyGameDescriptor &desc, const ShimmyFirstRunOptions &opts,
                                ShimmyFirstRunResult &) {
        called = true;
        check(desc, opts);
        return SHIMMY_FIRSTRUN_CANCELLED;
    };
    launch(options());
    CHECK(called);
}

void the_descriptor_names_the_game_and_keeps_the_saves() {
    fake::reset();
    with_descriptor([](const ShimmyGameDescriptor &desc, const ShimmyFirstRunOptions &) {
        CHECK(std::string_view(desc.id) == "dutyfree2000");
        CHECK(std::string_view(desc.title) == "DutyFree2000");
        CHECK(std::string_view(desc.media_filter) == "*.chd;*.iso;*.bin");
        CHECK(desc.edition_count == 3 && desc.pack_schema_version == DF_PACK_SCHEMA_VERSION);
        CHECK(desc.installer_icon_png && desc.installer_icon_png_size > 0);
        CHECK(desc.game_icon_png && desc.game_icon_png_size > 0);
        CHECK(desc.title_banner_png && desc.title_banner_png_size > 0);
        const std::vector<std::string> kept(
            desc.preserved_user_paths, desc.preserved_user_paths + desc.preserved_user_path_count);
        for (const char *path : {"memcards", "mods", "user", "eu/memcards", "us-2.0/user"})
            CHECK(std::count(kept.begin(), kept.end(), path) == 1);
    });
}

void media_is_validated_by_its_edition() {
    fake::reset();
    fake_disk().put("/media/disc.chd", "disc");
    with_descriptor([](const ShimmyGameDescriptor &desc, const ShimmyFirstRunOptions &) {
        char key[64]{}, label[128]{}, err[256]{};
        const auto validate = [&](const char *path) {
            return desc.validate_media(path, key, sizeof key, label, sizeof label, err, sizeof err,
                                       desc.userdata);
        };
        CHECK(validate("/media/disc.chd"));
        CHECK(std::string_view(key) == "eu" && std::string_view(label) == "TimeSplitters (Europe)");
        CHECK(!validate("/nonexistent/disc.chd"));
        CHECK(std::string_view(err) == "Cannot read disc image.");
        fake::state.disc_edition = "jp";
        CHECK(!validate("/media/disc.chd"));
        CHECK(std::string_view(err).starts_with("Unsupported edition"));
    });
}

void media_extracts_into_the_stage_folder() {
    fake::reset();
    with_descriptor([](const ShimmyGameDescriptor &desc, const ShimmyFirstRunOptions &) {
        char err[256]{};
        int percent = 0;
        const auto extract = [&](const char *stage, const char *edition) {
            fake::state.extracted.clear();
            return desc.extract_media(
                "/media/disc.chd", stage, edition,
                [](int value, const char *, void *seen) { *static_cast<int *>(seen) = value; },
                &percent, err, sizeof err, desc.userdata);
        };
        CHECK(extract("/games/.stage", "eu") && percent == 50);
        CHECK((fake::state.extracted ==
               std::vector<std::string>{"/media/disc.chd", "/games/.stage", "eu"}));
        CHECK(!extract("relative/.stage", "eu") && !extract("/.stage", "eu"));
        CHECK(!extract("/games/.stage", ""));
        CHECK(std::string_view(err).starts_with("Invalid destination"));
        fake_disk().put("/games/eu", "a file");
        CHECK(!extract("/games/.stage", "eu"));
        CHECK(std::string_view(err).starts_with("Invalid edition folder"));
        CHECK(fake::state.extracted.empty());
    });
}

void the_ready_check_names_the_bootable_folder() {
    fake::reset();
    with_descriptor([](const ShimmyGameDescriptor &, const ShimmyFirstRunOptions &opts) {
        char dir[256]{};
        CHECK(!opts.ready("/root", dir, sizeof dir, opts.ready_userdata));
        fake::put_edition("/home/p/.local/share/dutyfree2000/packs/eu", "SLES_500.78");
        CHECK(opts.ready("/root", dir, sizeof dir, opts.ready_userdata));
        CHECK(std::string_view(dir) == "/home/p/.local/share/dutyfree2000/packs/eu");
        char small[8]{};
        CHECK(!opts.ready("/root", small, sizeof small, opts.ready_userdata));
        CHECK(fake::state.messages.find("too long") != std::string::npos);
    });
}

} // namespace

int main() {
    test_begin();
    the_options_reach_the_first_run();
    a_named_disc_extracts_and_an_environment_disc_does_not_force();
    the_window_shows_only_with_a_display();
    every_first_run_answer_has_its_exit();
    the_descriptor_names_the_game_and_keeps_the_saves();
    media_is_validated_by_its_edition();
    media_extracts_into_the_stage_folder();
    the_ready_check_names_the_bootable_folder();
    return test_finish();
}
