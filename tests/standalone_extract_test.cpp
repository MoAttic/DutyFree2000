// SPDX-License-Identifier: GPL-3.0-or-later
// The game data intake of the standalone game: where a disc comes from, how it is extracted beside
// the installed edition and what each end does. The disc reader and the window are faked.
#include "dfs_check.h"
#include "fakes/fake_standalone.h"

namespace fs = std::filesystem;
using df::host::fake_disk;

namespace {

const fs::path kRoot = "/home/p/.local/share/dutyfree2000";
const fs::path kEdition = kRoot / "packs/eu";

StandaloneOptions options() {
    StandaloneOptions opts{};
    opts.exe_dir = fs::path("/opt/df");
    opts.xdg_data_home = "/home/p/.local/share";
    opts.xdg_data_dirs = "/nowhere";
    opts.home = "/home/p";
    opts.slug = "timesplitters";
    opts.disc_env = "";
    opts.has_display = true;
    return opts;
}

int launch(const StandaloneOptions &opts) {
    char program[] = "timesplitters";
    return standalone_launch(program, fake::boot, opts);
}

/** The disc the last extraction read, or nothing. */
std::string extracted_disc() {
    return fake::state.extracted.empty() ? std::string{} : fake::state.extracted.front();
}

void a_named_disc_extracts_over_a_ready_edition_and_keeps_the_saves() {
    fake::reset();
    fake::put_edition(kEdition, "SLES_500.78");
    fake_disk().put(kEdition / "memcards/card1", "save");
    fake_disk().put(kEdition / "old.bin", "old");
    fake_disk().put("/media/named.chd", "disc");
    auto opts = options();
    opts.disc_path = "/media/named.chd";
    CHECK(launch(opts) == 41);
    CHECK(
        (fake::state.extracted ==
         std::vector<std::string>{"/media/named.chd", (kRoot / "packs/eu.stage").string(), "eu"}));
    CHECK(fake_disk().text(kEdition / "memcards/card1") == "save");
    // A file that the new extraction does not write stays.
    CHECK(fake_disk().text(kEdition / "old.bin") == "old");
    CHECK(!fake_disk().has(kRoot / "packs/eu.stage"));
    CHECK(!fake_disk().has(kRoot / "packs/eu.previous"));
    CHECK(fake::state.boots.size() == 1 && fake::state.boots[0].folder == kEdition);
}

void an_environment_disc_is_used_only_when_nothing_is_ready() {
    fake::reset();
    fake_disk().put("/media/env.iso", "disc");
    auto opts = options();
    opts.disc_env.reset();
    fake::state.env["DUTYFREE2000_DISC"] = "/media/env.iso";
    CHECK(launch(opts) == 41);
    CHECK(extracted_disc() == "/media/env.iso");
    fake::state.extracted.clear();
    CHECK(launch(opts) == 42);
    CHECK(fake::state.extracted.empty());
}

void the_data_folder_is_scanned_before_the_package_folder() {
    fake::reset();
    fake_disk().put(kRoot / ".hidden.iso", "disc");
    fake_disk().put(kRoot / "b.iso", "disc");
    fake_disk().put(kRoot / "a.iso", "disc");
    fake_disk().put("/home/p/.local/share/timesplitters/0.iso", "disc");
    CHECK(launch(options()) == 41);
    CHECK(extracted_disc() == (kRoot / "a.iso").string());
    CHECK(fake::state.asked == 0);

    fake::reset();
    fake_disk().put("/home/p/.local/share/timesplitters/0.iso", "disc");
    CHECK(launch(options()) == 41);
    CHECK(extracted_disc() == "/home/p/.local/share/timesplitters/0.iso");
}

void a_portable_game_keeps_its_data_beside_the_program() {
    fake::reset();
    fake_disk().put("/opt/df/portable.txt", "portable\n");
    fake_disk().put("/opt/df/game.iso", "disc");
    CHECK(launch(options()) == 41);
    CHECK(fake::state.boots.size() == 1 && fake::state.boots[0].folder == "/opt/df/packs/eu");
}

void the_player_picks_until_a_disc_is_supported() {
    fake::reset();
    fake_disk().put("/media/good.iso", "disc");
    fake::state.picks = {"/media/missing.iso", "/media/good.iso"};
    CHECK(launch(options()) == 41);
    CHECK(fake::state.asked == 2 && fake::state.errors.size() == 1);
    CHECK(fake::state.progress_closed == 1);

    fake::reset();
    CHECK(launch(options()) == 0);
    CHECK(fake::state.boots.empty() && fake::state.extracted.empty());
}

void without_a_window_the_player_is_told_where_to_put_the_disc() {
    fake::reset();
    fake_disk().put("/media/good.iso", "disc");
    fake::state.picks = {"/media/good.iso"};
    auto opts = options();
    opts.no_dialog = true;
    CHECK(launch(opts) == 3);
    CHECK(fake::state.asked == 0);
    CHECK(fake::state.messages.find(kRoot.string()) != std::string::npos);

    fake::state.window_fails = true;
    fake::state.messages.clear();
    CHECK(launch(options()) == 3);
    CHECK(fake::state.messages.find("Cannot open a window.") != std::string::npos);
}

void a_failed_or_cancelled_extraction_keeps_the_installed_edition() {
    fake::reset();
    fake::put_edition(kEdition, "SLES_500.78");
    fake_disk().put("/media/named.iso", "disc");
    auto opts = options();
    opts.disc_path = "/media/named.iso";
    fake::state.extract_error = "disk full";
    CHECK(launch(opts) == 1);
    CHECK(fake::state.errors == std::vector<std::string>{"disk full"});
    CHECK(fake::state.messages.find("DutyFree2000: disk full\n") != std::string::npos);

    fake::state.extract_error.clear();
    fake::state.closes_window = true;
    CHECK(launch(opts) == 0);
    CHECK(fake::state.errors.size() == 1);
    CHECK(fake_disk().has(kEdition / "pack.json"));
    CHECK(!fake_disk().has(kRoot / "packs/eu.stage"));
    CHECK(fake::state.boots.empty());
}

/** A new extraction keeps every disc image: the one that an older release put into the edition and
 *  those of the player. */
void a_new_extraction_keeps_every_disc_image() {
    fake::reset();
    fake::put_edition(kEdition, "SLES_500.78");
    fake_disk().put(kEdition / "disc.bin", "old copy");
    fake_disk().put(kEdition / "mine.iso", "of the player");
    fake_disk().put("/media/named.iso", "disc");
    auto opts = options();
    opts.disc_path = "/media/named.iso";
    CHECK(launch(opts) == 41);
    CHECK(fake_disk().text(kEdition / "disc.bin") == "old copy");
    CHECK(fake_disk().text(kEdition / "mine.iso") == "of the player");
    CHECK(fake_disk().text("/media/named.iso") == "disc");
}

void an_interrupted_swap_is_recovered() {
    fake::reset();
    fake_disk().put(kRoot / "packs/eu.previous/memcards/card1", "save");
    fake_disk().put(kRoot / "packs/eu.stage/partial", "half");
    fake_disk().put("/media/named.iso", "disc");
    auto opts = options();
    opts.disc_path = "/media/named.iso";
    CHECK(launch(opts) == 41);
    CHECK(fake_disk().text(kEdition / "memcards/card1") == "save");
    CHECK(!fake_disk().has(kEdition / "partial"));
}

void a_file_in_the_place_of_the_edition_is_refused() {
    fake::reset();
    fake_disk().put(kEdition, "a file");
    fake_disk().put("/media/named.iso", "disc");
    auto opts = options();
    opts.disc_path = "/media/named.iso";
    CHECK(launch(opts) == 1);
    CHECK(fake::state.messages.find("Invalid edition folder") != std::string::npos);
    CHECK(fake::state.extracted.empty());
}

void the_screen_shows_the_fonts_the_reports_and_the_end_in_order() {
    fake::reset();
    fake_disk().put("/media/named.iso", "disc");
    auto opts = options();
    opts.disc_path = "/media/named.iso";
    CHECK(launch(opts) == 41);
    CHECK((fake::state.screen == std::vector<std::string>{"begin eu", "PAK/MISC.PAK", "finish 3"}));
    CHECK(fake::state.progress_closed == 1);
}

void a_screen_closed_at_the_fonts_extracts_nothing_and_at_the_end_keeps_the_edition() {
    fake::reset();
    fake_disk().put("/media/named.iso", "disc");
    auto opts = options();
    opts.disc_path = "/media/named.iso";
    fake::state.closes_at_fonts = true;
    CHECK(launch(opts) == 0);
    CHECK(fake::state.extracted.empty() && !fake_disk().has(kEdition / "pack.json"));

    fake::state.closes_at_fonts = false;
    fake::state.closes_at_end = true;
    CHECK(launch(opts) == 0);
    CHECK(fake_disk().has(kEdition / "pack.json") && !fake_disk().has(kRoot / "packs/eu.stage"));
    CHECK(fake::state.boots.empty());
}

const fs::path kLost = kEdition / fake::kTexture;
const fs::path kOwnDisc = kRoot / "own.iso";

void an_installed_edition_boots_with_no_disc_and_no_prompt() {
    fake::reset();
    fake::put_edition(kEdition, "SLES_500.78");
    fake_disk().put(kEdition / "textures/added.png", "of another release");
    CHECK(launch(options()) == 41);
    CHECK(fake::state.extracted.empty() && fake::state.shown.empty());
    CHECK(fake::state.screen.empty() && fake::state.asked == 0);
}

void a_lost_file_is_read_again_and_the_changes_of_the_player_stay() {
    fake::reset();
    fake::put_edition(kEdition, "SLES_500.78");
    fake_disk().put(kEdition / "PAK/asset-MISC.PAK", "modded");
    fake_disk().put(kEdition / "textures/added.png", "added");
    fake_disk().remove_tree(kLost);
    fake_disk().put(kOwnDisc, "disc");
    CHECK(launch(options()) == 41);
    CHECK(fake_disk().text(kLost) == "png");
    CHECK(fake_disk().text(kEdition / "PAK/asset-MISC.PAK") == "modded");
    CHECK(fake_disk().text(kEdition / "textures/added.png") == "added");
    CHECK(fake_disk().text(kOwnDisc) == "disc");
    CHECK(!fake_disk().has(kEdition / ".repair"));
    CHECK(
        (fake::state.screen == std::vector<std::string>{"repair eu", "PAK/MISC.PAK", "finish 3"}));
}

void a_broken_file_is_written_over_from_the_remembered_disc() {
    fake::reset();
    fake_disk().put("/media/far.iso", "disc");
    auto opts = options();
    opts.disc_path = "/media/far.iso";
    CHECK(launch(opts) == 41);
    fake_disk().put(kEdition / "SLES_500.78", "cut short");
    CHECK(launch(options()) == 42);
    CHECK(fake_disk().text(kEdition / "SLES_500.78") == "eu");
    CHECK(fake_disk().text("/media/far.iso") == "disc");
}

void the_open_files_of_an_older_release_are_written_over() {
    fake::reset();
    fake::put_edition(kEdition, "SLES_500.78");
    fake_disk().put(kEdition / "defs/disc.json", R"({"MISC.PAK": []})");
    fake_disk().put(kLost, "older form");
    fake_disk().put(kEdition / "textures/added.png", "added");
    fake_disk().put(kOwnDisc, "disc");
    CHECK(launch(options()) == 41);
    CHECK(fake_disk().text(kLost) == "png");
    CHECK(fake_disk().text(kEdition / "textures/added.png") == "added");
    CHECK(fake_disk().text(kOwnDisc) == "disc");
}

void a_lost_file_with_no_disc_exits_and_touches_nothing() {
    fake::reset();
    fake::put_edition(kEdition, "SLES_500.78");
    fake_disk().remove_tree(kLost);
    const auto before = fake_disk().files;
    CHECK(launch(options()) == 1);
    CHECK(fake::state.boots.empty() && fake::state.extracted.empty());
    CHECK(fake::state.shown.size() == 1 && fake::state.shown[0].essential);
    CHECK(fake::state.messages.find("textures/misc/a.png") != std::string::npos);
    CHECK(fake_disk().files == before);

    // A list of open files that names no file is corrupt.
    fake_disk().put(kLost, "png");
    fake_disk().put(
        kEdition / "defs/disc.json",
        R"({"schema": 6, "packs": {"MISC.PAK": [1], "MUSIC": [], "BG.PAK": [], "OB.PAK": [],
                        "ANIM.PAK": [], "FRONTEND.PAK": [],
                        "SFX.PAK": []}})");
    CHECK(launch(options()) == 1);
    CHECK(fake::state.messages.find("1 files corrupt") != std::string::npos);
}

void a_game_that_is_gone_exits_where_a_first_start_asks() {
    fake::reset();
    fake_disk().put("/media/named.iso", "disc");
    auto opts = options();
    opts.disc_path = "/media/named.iso";
    CHECK(launch(opts) == 41);
    fake_disk().remove_tree("/media/named.iso");
    fake_disk().remove_tree(kEdition);
    CHECK(launch(options()) == 1);
    CHECK(fake::state.asked == 0);
    CHECK(fake::state.shown.size() == 1 && fake::state.shown[0].result.whole);
}

void a_broken_mod_is_named_and_the_game_goes_on_without_it() {
    fake::reset();
    fake::put_edition(kEdition, "SLES_500.78");
    fake_disk().put(kRoot / "user/mods/good/mod.json", "{}");
    fake_disk().put(kRoot / "user/mods/worse/mod.json", "{}");
    fake::state.broken_mods = {"worse"};
    CHECK(launch(options()) == 41);
    CHECK(fake::state.shown.size() == 1 && !fake::state.shown[0].essential);
    CHECK(fake::state.shown[0].pack == "mod worse");
    CHECK(fake_disk().has(kRoot / "user/mods/worse/mod.json"));

    fake::state.closes_failures = true;
    CHECK(launch(options()) == 0);
    CHECK(fake::state.boots.size() == 1);
}

} // namespace

int main() {
    test_begin();
    the_screen_shows_the_fonts_the_reports_and_the_end_in_order();
    a_screen_closed_at_the_fonts_extracts_nothing_and_at_the_end_keeps_the_edition();
    a_named_disc_extracts_over_a_ready_edition_and_keeps_the_saves();
    an_environment_disc_is_used_only_when_nothing_is_ready();
    the_data_folder_is_scanned_before_the_package_folder();
    a_portable_game_keeps_its_data_beside_the_program();
    the_player_picks_until_a_disc_is_supported();
    without_a_window_the_player_is_told_where_to_put_the_disc();
    a_failed_or_cancelled_extraction_keeps_the_installed_edition();
    a_new_extraction_keeps_every_disc_image();
    an_interrupted_swap_is_recovered();
    a_file_in_the_place_of_the_edition_is_refused();
    an_installed_edition_boots_with_no_disc_and_no_prompt();
    a_lost_file_is_read_again_and_the_changes_of_the_player_stay();
    a_broken_file_is_written_over_from_the_remembered_disc();
    the_open_files_of_an_older_release_are_written_over();
    a_lost_file_with_no_disc_exits_and_touches_nothing();
    a_game_that_is_gone_exits_where_a_first_start_asks();
    a_broken_mod_is_named_and_the_game_goes_on_without_it();
    return test_finish();
}
