// SPDX-License-Identifier: GPL-3.0-or-later
// The standalone command line, the folders searched for disc data and the boot of an explicit
// folder. The host files are held in memory, so no engine or process runs.
#include "dfs_check.h"
#include "fakes/fake_standalone.h"
#include "toolkit_name.h"
#include <algorithm>

namespace fs = std::filesystem;
using df::host::fake_disk;

namespace {

StandaloneArgs parse(std::vector<std::string> words) {
    words.insert(words.begin(), "timesplitters");
    std::vector<char *> argv;
    for (auto &word : words)
        argv.push_back(word.data());
    return standalone_parse_args(static_cast<int>(argv.size()), argv.data());
}

void command_line_reads_the_standalone_options() {
    auto a = parse({});
    CHECK(a.use_standalone && !a.error && !a.no_dialog && a.disc_path.empty());
    a = parse({"--no-dialog"});
    CHECK(a.use_standalone && !a.error && a.no_dialog && a.disc_path.empty());
    a = parse({"--disc", "/tmp/game.chd", "--no-dialog"});
    CHECK(a.use_standalone && !a.error && a.no_dialog && a.disc_path == "/tmp/game.chd");
    a = parse({"--disc=/tmp/other.iso"});
    CHECK(a.use_standalone && !a.error && !a.no_dialog && a.disc_path == "/tmp/other.iso");
    a = parse({"--disc"});
    CHECK(a.use_standalone && a.error);
    a = parse({"--disc="});
    CHECK(a.use_standalone && a.error);
    a = parse({"--no-dialog", "--unknown"});
    CHECK(a.use_standalone && a.error && a.error_message.find("--unknown") != std::string::npos);
    a = parse({"SLUS_200.90"});
    CHECK(!a.use_standalone && !a.error);
    a = parse({"--mod", "night"});
    CHECK(a.use_standalone && !a.error && a.mod == "night");
    a = parse({"--mod", "night", "--no-dialog", "--disc=/a.iso"});
    CHECK(a.use_standalone && !a.error && a.mod == "night" && a.no_dialog);
    // With a program the command line boot takes the mod.
    a = parse({"--mod", "night", "SLUS_200.90"});
    CHECK(!a.use_standalone && !a.error);
    for (const auto &words : {std::vector<std::string>{"--mod"},
                              {"--mod", ""},
                              {"--mod", "a", "--mod", "b"},
                              {"--no-dialog", "--mod", "a", "SLUS_200.90"}}) {
        a = parse(words);
        CHECK(a.use_standalone && a.error);
    }
}

StandaloneOptions search_options() {
    StandaloneOptions opts{};
    opts.exe_dir = fs::path("/usr/games/df/bin");
    opts.xdg_data_home = "/var/games/player/.local/share";
    opts.xdg_data_dirs = "";
    opts.slug = "timesplitters";
    return opts;
}

/** The position of a folder in the search, or the count of folders when it is not searched. */
size_t at(const std::vector<fs::path> &dirs, const fs::path &folder) {
    return static_cast<size_t>(std::find(dirs.begin(), dirs.end(), folder) - dirs.begin());
}

void search_tries_the_folders_in_order() {
    fake::reset();
    const auto dirs = standalone_search_dirs(search_options());
    const std::string home = "/var/games/player/.local/share/";
    const std::vector<fs::path> ordered = {
        "/usr/games/df/bin",
        "/usr/games/df/bin/data",
        home + "dutyfree2000",
        home + "dutyfree2000/packs/us-2.0",
        home + "timesplitters",
        home + "timesplitters/packs/us-2.0",
        "/usr/local/share/dutyfree2000",
        "/usr/local/share/timesplitters",
        "/usr/share/dutyfree2000",
        "/usr/share/timesplitters",
        "/usr/share/timesplitters/packs/us-2.0",
    };
    for (size_t i = 0; i + 1 < ordered.size(); ++i)
        CHECK(at(dirs, ordered[i]) < at(dirs, ordered[i + 1]));
    CHECK(at(dirs, ordered.back()) < dirs.size());
    // The bare edition folder is not searched.
    CHECK(at(dirs, "/usr/share/timesplitters/us-2.0") == dirs.size());

    // The environment names the system folders when the options do not. A relative entry is not
    // searched.
    auto opts = search_options();
    opts.xdg_data_dirs.reset();
    fake::state.env["XDG_DATA_DIRS"] = "relative:/opt/share";
    const auto named = standalone_search_dirs(opts);
    CHECK(at(named, "/opt/share/dutyfree2000") < named.size());
    CHECK(at(named, "relative/dutyfree2000") == named.size());
    CHECK(at(named, "/usr/share/dutyfree2000") == named.size());

    // An explicit folder takes precedence and stays isolated.
    opts = search_options();
    opts.explicit_dir = "/custom/disc";
    const auto only = standalone_search_dirs(opts);
    CHECK(!only.empty() && only.front() == "/custom/disc");
    CHECK(at(only, "/custom/disc/packs/us-2.0") < only.size());
    CHECK(at(only, "/usr/share/timesplitters") == only.size());
}

void an_explicit_folder_boots_its_edition() {
    fake::reset();
    fake::put_edition("/data/packs/eu", "SLES_500.78");
    char program[] = "timesplitters";
    CHECK(standalone_launch(program, fake::boot, fs::path("/data")) == 41);
    CHECK(fake::state.boots.size() == 1);
    if (fake::state.boots.size() != 1)
        return;
    const auto &started = fake::state.boots[0];
    CHECK(started.folder == "/data/packs/eu" && started.elf == "SLES_500.78");
    // The edition has no disc image, and the game is told of none.
    CHECK(started.disc.empty() && started.stack == size_t(512) << 20);
    CHECK(!fake_disk().has("/data/packs/eu/disc.bin"));
    CHECK(started.mod.empty());
    // An edition from before the text was an open file writes it at this start.
    const auto text = fs::path("/data/packs/eu/ui/strings/english.json");
    fake_disk().remove_tree(text);
    StandaloneOptions options{};
    options.explicit_dir = "/data";
    options.mod = "night";
    CHECK(standalone_launch(program, fake::boot, options) == 42);
    CHECK(fake_disk().has(text));
    CHECK(fake::state.boots.back().mod == "night" && fake::state.boots.back().elf == "SLES_500.78");
}

void an_incomplete_pack_is_passed_over() {
    fake::reset();
    fake::put_edition("/data", "SLUS_200.90");
    fake::put_edition("/data/packs/eu", "SLES_500.78");
    fake_disk().remove_tree(fs::path("/data") / fake::kTexture);
    char program[] = "timesplitters";
    CHECK(standalone_launch(program, fake::boot, fs::path("/data")) == 41);
    CHECK(!fake::state.boots.empty() && fake::state.boots[0].folder == "/data/packs/eu");
    CHECK(fake::state.shown.empty() && fake::state.extracted.empty());
}

/** The first start of a changed program replaces the lighting data, and only that of the pack it
 *  boots. A pack that cannot be written still boots. */
void older_lighting_data_is_replaced_once() {
    fake::reset();
    fake::put_edition("/data/packs/eu", "SLES_500.78");
    fake::state.dim = {"/data/packs/eu"};
    char program[] = "timesplitters";
    CHECK(standalone_launch(program, fake::boot, fs::path("/data")) == 41);
    CHECK(standalone_launch(program, fake::boot, fs::path("/data")) == 42);
    CHECK(fake::state.relit == std::vector<fs::path>{"/data/packs/eu"});
    CHECK(fake::state.messages.find("no lighting data for level 6") != std::string::npos);
    fake::state.dim = {"/data/packs/eu"};
    fake::state.relight_error = "read only";
    CHECK(standalone_launch(program, fake::boot, fs::path("/data")) == 43);
    CHECK(fake::state.messages.find("cannot replace the lighting data") != std::string::npos);
}

void a_pack_from_before_the_cursors_writes_them_once() {
    fake::reset();
    fake::put_edition("/data/packs/eu", "SLES_500.78");
    const auto cursor = fs::path("/data/packs/eu") / df::level::cursor_files().front();
    fake_disk().remove_tree(cursor);
    char program[] = "timesplitters";
    CHECK(standalone_launch(program, fake::boot, fs::path("/data")) == 1);
    CHECK(fake::state.messages.find("no mouse cursor from ob/brick") != std::string::npos);
    CHECK(fake::state.messages.find("1 files missing") != std::string::npos);
    CHECK(fake::state.boots.empty());
    fake::state.curable = {"/data/packs/eu"};
    CHECK(standalone_launch(program, fake::boot, fs::path("/data")) == 41);
    CHECK(standalone_launch(program, fake::boot, fs::path("/data")) == 42);
    CHECK(fake::state.cured.size() == 1);
}

/** An edition of an older release converts its own packs, and keeps every file it had. */
void older_open_files_are_converted_once() {
    fake::reset();
    const fs::path edition = "/data/packs/eu";
    fake::put_edition(edition, "SLES_500.78");
    fake_disk().put(edition / "disc.bin", "disc"); // An older release kept the disc.
    fake_disk().put(edition / "defs/disc.json",
                    R"({"MISC.PAK": [{"disc": "a.qpm", "file": "textures/misc/a.png"}]})");
    for (const char *pack : {"ANIM", "BG", "FRONTEND", "MISC", "OB"}) {
        fake_disk().put(edition / ("PAK/asset-" + std::string(pack) + ".PAK"), "pack");
    }
    char program[] = "timesplitters";
    // Without its copy of the sounds it has to be read from a disc again.
    CHECK(standalone_launch(program, fake::boot, fs::path("/data")) == 1);
    CHECK(fake::state.converted.empty());
    fake_disk().put(edition / "PAK/asset-SFX.PAK", "sounds");
    fake::state.convert_error = "read only";
    CHECK(standalone_launch(program, fake::boot, fs::path("/data")) == 1);
    CHECK(fake::state.messages.find("cannot convert the game files: read only") !=
          std::string::npos);
    fake::state.convert_error.clear();
    CHECK(standalone_launch(program, fake::boot, fs::path("/data")) == 41);
    CHECK(standalone_launch(program, fake::boot, fs::path("/data")) == 42);
    CHECK(fake::state.converted == std::vector<fs::path>{edition});
    CHECK(fake::state.messages.find("not converted: textures/bad.qpm") != std::string::npos);
    CHECK(fake_disk().text(edition / "disc.bin") == "disc" && fake::state.extracted.empty());
    CHECK(fake_disk().text(edition / "PAK/asset-SFX.PAK") == "sounds");
}

/** An edition of an earlier release has some packs as open files alone. */
void an_edition_with_open_packs_is_converted_without_a_disc() {
    const fs::path edition = "/data/packs/eu";
    // The packs that each release kept its copy of.
    const std::vector<std::pair<int, std::vector<std::string>>> releases{
        {2, {"BG.PAK", "MISC.PAK", "OB.PAK", "ANIM.PAK", "FRONTEND.PAK"}},
        {3, {"MISC.PAK", "ANIM.PAK", "FRONTEND.PAK"}},
        {4, {"ANIM.PAK", "FRONTEND.PAK"}},
        {5, {}}};
    for (const auto &[schema, copies] : releases) {
        fake::reset();
        fake::put_edition(edition, "SLES_500.78");
        fake_disk().put(edition / "disc.bin", "disc");
        fake_disk().put(edition / "defs/disc.json",
                        R"({"schema": )" + std::to_string(schema) +
                            R"(, "packs": {"MISC.PAK": [], "BG.PAK": [], "OB.PAK": [],
                            "ANIM.PAK": [], "FRONTEND.PAK": [],
                            "SFX.PAK": [{"disc": "a.vag", "file": "", "note": "empty"}]}})");
        // Those releases played the music from the disc image that the edition keeps.
        fake_disk().files.erase(edition / fake::kSong);
        char program[] = "timesplitters";
        int boots = 40;
        for (const std::string &copy : copies) {
            // The list of that release does not stand in for a pack that it read from its copy.
            CHECK(standalone_launch(program, fake::boot, fs::path("/data")) == 1);
            CHECK(fake::state.converted.empty());
            fake_disk().put(edition / ("PAK/asset-" + copy), "pack");
        }
        fake_disk().files.erase(edition / "disc.bin");
        CHECK(standalone_launch(program, fake::boot, fs::path("/data")) == 1);
        CHECK(fake::state.converted.empty());
        fake_disk().put(edition / "disc.bin", "disc");
        CHECK(standalone_launch(program, fake::boot, fs::path("/data")) == ++boots);
        CHECK(standalone_launch(program, fake::boot, fs::path("/data")) == ++boots);
        CHECK(fake::state.converted == std::vector<fs::path>{edition});
        CHECK(fake::state.extracted.empty());
        CHECK(fake_disk().text(edition / "disc.bin") == "disc");
        // A track that is lost later needs the disc again, and is named.
        fake_disk().files.erase(edition / fake::kSong);
        CHECK(standalone_launch(program, fake::boot, fs::path("/data")) == 1);
        CHECK(fake::state.messages.find(fake::kSong) != std::string::npos);
    }
}

/** The last release that kept the disc has every file open, so its disc is not read and stays. */
void a_disc_that_an_edition_still_has_stays_and_is_not_needed() {
    const fs::path disc = "/data/packs/eu/disc.bin";
    fake::reset();
    fake::put_edition("/data/packs/eu", "SLES_500.78");
    fake_disk().put(disc, "disc");
    char program[] = "timesplitters";
    CHECK(standalone_launch(program, fake::boot, fs::path("/data")) == 41);
    CHECK(fake_disk().text(disc) == "disc" && fake::state.boots[0].disc.empty());
    fake_disk().files.erase(disc);
    CHECK(standalone_launch(program, fake::boot, fs::path("/data")) == 42);
    CHECK(fake::state.converted.empty() && fake::state.extracted.empty());
}

void a_ready_system_folder_boots_without_its_edition_being_written() {
    fake::reset();
    fake::put_edition("/sys-share/timesplitters/packs/us-2.0", "SLUS_200.90");
    const auto before = fake_disk().files;
    auto opts = search_options();
    opts.explicit_dir = "/sys-share/timesplitters";
    char program[] = "timesplitters";
    CHECK(standalone_launch(program, fake::boot, opts) == 41);
    for (const auto &[path, bytes] : before) {
        CHECK(fake_disk().text(path) == bytes);
    }
}

void no_data_exits_3_and_tells_where_to_put_the_disc() {
    fake::reset();
    fake_disk().put("/data/SLES_500.78", "program"); // No pack.json beside it.
    char program[] = "timesplitters";
    CHECK(standalone_launch(program, fake::boot, fs::path("/data")) == 3);
    CHECK(fake::state.boots.empty());
    const std::string &text = fake::state.messages;
    CHECK(text.starts_with("DutyFree2000:") && text.find("--disc <path>") != std::string::npos);
    CHECK(text.find("~/.local/share/dutyfree2000") != std::string::npos);
    CHECK(text.find("usage:") == std::string::npos);
    CHECK(!names_toolkit(text.c_str()));
}

void the_display_follows_the_environment() {
    fake::reset();
    CHECK(!standalone_has_display());
    fake::state.env["DISPLAY"] = ":0";
    CHECK(standalone_has_display());
    fake::state.env = {{"WAYLAND_DISPLAY", "wayland-0"}};
    CHECK(standalone_has_display());
    for (const char *name : {"SDL_VIDEO_DRIVER", "SDL_VIDEODRIVER"}) {
        for (const char *driver : {"dummy", "offscreen"}) {
            fake::state.env = {{"DISPLAY", ":0"}, {name, driver}};
            CHECK(!standalone_has_display());
        }
    }
}

} // namespace

int main() {
    test_begin();
    command_line_reads_the_standalone_options();
    search_tries_the_folders_in_order();
    an_explicit_folder_boots_its_edition();
    an_incomplete_pack_is_passed_over();
    older_lighting_data_is_replaced_once();
    a_pack_from_before_the_cursors_writes_them_once();
    older_open_files_are_converted_once();
    an_edition_with_open_packs_is_converted_without_a_disc();
    a_disc_that_an_edition_still_has_stays_and_is_not_needed();
    a_ready_system_folder_boots_without_its_edition_being_written();
    no_data_exits_3_and_tells_where_to_put_the_disc();
    the_display_follows_the_environment();
    return test_finish();
}
