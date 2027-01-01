// SPDX-License-Identifier: GPL-3.0-or-later
// The native setup: the disc reading the game shares, the command line and the callback of the
// window. The host files are held in memory and Shimmy is faked, so nothing is built or started.
// The editions are synthetic: the program of a disc is its edition key.
#include "chd_fixture.h"
#include "dfs_check.h"
#include "disc.h"
#include "fakes/fake_host.h"
#include "install.h"
#include "level/music_ogg.h"
#include "level/open_pack.h"
#include "level/p4ck.h"
#include "level/sound_wav.h"
#include "record_fixture.h"
#include "setup.h"
#include "shape_fixture.h"
#include "uninstall.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <functional>
extern "C" {
#include <shimmy/desktop.h>
#include <shimmy/paths.h>
#include <shimmy/shimmy.h>
}
#include <string>
#include <vector>

namespace fs = std::filesystem;
using df::host::fake_disk;

// The linker defines these from the embedded files. Each pair brackets one short text.
asm(".section .rodata\n"
    ".globl _binary_dutyfree2000_title_png_start\n_binary_dutyfree2000_title_png_start:\n"
    ".ascii \"TITLE\"\n"
    ".globl _binary_dutyfree2000_title_png_end\n_binary_dutyfree2000_title_png_end:\n"
    ".globl _binary_installer_png_start\n_binary_installer_png_start:\n.ascii \"SETUPICON\"\n"
    ".globl _binary_installer_png_end\n_binary_installer_png_end:\n"
    ".globl _binary_game_png_start\n_binary_game_png_start:\n.ascii \"GAMEICON\"\n"
    ".globl _binary_game_png_end\n_binary_game_png_end:\n"
    ".previous\n");

namespace {

/** What the fake Shimmy was asked, and what it answers. */
struct FakeShimmy {
    std::vector<std::string> argv;
    std::function<void(const ShimmyGameDescriptor &)> window;
    std::string entry_exec, entry_icon;
} g_shimmy;

const std::string kRuntime = "synthetic runtime";

void put_u32(std::vector<uint8_t> &b, size_t off, uint32_t v) {
    for (int i = 0; i < 4; ++i)
        b[off + i] = static_cast<uint8_t>((v >> (i * 8)) & 0xFFu);
}

/** A pack with one file. */
std::vector<uint8_t> pack_with(const std::string &name, const std::vector<uint8_t> &file) {
    const std::vector<df::p4ck::Planned> planned{{name, static_cast<uint32_t>(file.size())}};
    const auto plan = df::p4ck::plan(planned, df::p4ck::Held::OnDisc);
    std::vector<uint8_t> out(plan.size);
    std::copy(plan.header.begin(), plan.header.end(), out.begin());
    std::copy(plan.directory.begin(), plan.directory.end(), out.begin() + plan.directory_at);
    std::copy(file.begin(), file.end(), out.begin() + plan.offsets[0]);
    return out;
}

/** The first pack of a made up disc, which fills a sector and a part of the next. It names a file
 *  without a byte. */
std::vector<uint8_t> first_pack() {
    return pack_with("textures/zzz.qpm", {});
}

/** The one music track of a made up disc: two blocks for each side. */
std::vector<uint8_t> music_track() {
    std::vector<uint8_t> track(64);
    for (size_t block = 0; block < 4; ++block) {
        track[block * 16] = 3;
        std::fill_n(track.begin() + static_cast<std::ptrdiff_t>(block * 16 + 2), 14,
                    static_cast<uint8_t>(block % 2 == 0 ? 0x44 : 0xcc));
    }
    return track;
}

/** An empty stage whose music is there already, since the encoder takes longer than the rest. */
void make_stage() {
    static const std::vector<uint8_t> ogg = df::level::ogg_of(music_track(), [] { return false; });
    fake_disk().put("/stage/audio/music/1001.ogg", {ogg.begin(), ogg.end()});
}

/** The packs of a made up disc beside its first one. */
using DiscPacks = std::vector<std::pair<std::string, std::vector<uint8_t>>>;

std::vector<uint8_t> make_disc_image(const std::string &boot, const std::string &program, int mode,
                                     const std::string &asset_name = "MISC.PAK",
                                     const DiscPacks &packs = {},
                                     const std::string &music_name = "MUSIC") {
    auto entry = [](const std::string &name, uint32_t sector, uint32_t size) {
        std::vector<uint8_t> d(33 + name.size(), 0);
        d[0] = static_cast<uint8_t>(d.size());
        put_u32(d, 2, sector);
        put_u32(d, 10, size);
        d[32] = static_cast<uint8_t>(name.size());
        std::memcpy(&d[33], name.data(), name.size());
        return d;
    };
    std::vector<std::vector<uint8_t>> blocks(22, std::vector<uint8_t>(2048, 0));
    const char magic[7] = {'\1', 'C', 'D', '0', '0', '1', '\1'};
    std::memcpy(blocks[16].data(), magic, 7);
    put_u32(blocks[16], 158, 17);
    put_u32(blocks[16], 166, 2048);
    auto r1 = entry(boot + ";1", 19, static_cast<uint32_t>(program.size()));
    auto r2 = entry("PAK", 18, 2048);
    std::memcpy(blocks[17].data(), r1.data(), r1.size());
    std::memcpy(blocks[17].data() + r1.size(), r2.data(), r2.size());
    // The sectors before the volume descriptor are free on a made up disc.
    auto r3 = entry(music_name, 14, 2048);
    std::memcpy(blocks[17].data() + r1.size() + r2.size(), r3.data(), r3.size());
    const std::vector<uint8_t> track = music_track();
    auto song = entry("1001.MSC;1", 15, static_cast<uint32_t>(track.size()));
    std::memcpy(blocks[14].data(), song.data(), song.size());
    std::memcpy(blocks[15].data(), track.data(), track.size());
    const std::vector<uint8_t> first = first_pack();
    auto pk = entry(asset_name + ";1", 20, static_cast<uint32_t>(first.size()));
    std::memcpy(blocks[18].data(), pk.data(), pk.size());
    size_t record = pk.size();
    for (const auto &[name, bytes] : packs) {
        const auto one = entry(name + ";1", static_cast<uint32_t>(blocks.size()),
                               static_cast<uint32_t>(bytes.size()));
        std::memcpy(blocks[18].data() + record, one.data(), one.size());
        record += one.size();
        for (size_t at = 0; at < bytes.size(); at += 2048) {
            blocks.emplace_back(2048, uint8_t{0});
            const size_t size = std::min<size_t>(2048, bytes.size() - at);
            std::memcpy(blocks.back().data(), bytes.data() + at, size);
        }
    }
    std::memcpy(blocks[19].data(), program.data(), program.size());
    std::memcpy(blocks[20].data(), first.data(), 2048);
    std::memcpy(blocks[21].data(), first.data() + 2048, first.size() - 2048);
    std::vector<uint8_t> out;
    if (mode == 0) {
        for (const auto &b : blocks)
            out.insert(out.end(), b.begin(), b.end());
        return out;
    }
    const size_t off = (mode == 1) ? 16 : 24;
    for (const auto &b : blocks) {
        std::vector<uint8_t> raw(2352, 0);
        std::memset(&raw[1], 0xff, 10);
        raw[15] = static_cast<uint8_t>(mode);
        std::memcpy(&raw[off], b.data(), 2048);
        out.insert(out.end(), raw.begin(), raw.end());
    }
    return out;
}

std::string text_of(const std::vector<uint8_t> &bytes) {
    return std::string(bytes.begin(), bytes.end());
}

/** The message of the exception an action throws, or an empty text. */
std::string refusal(const std::function<void()> &action) {
    try {
        action();
    } catch (const std::exception &e) {
        return e.what();
    }
    return {};
}

/** The boot file of a synthetic edition. */
std::string boot_of(const std::string &key) {
    return key == "eu" ? "SLES_500.78" : "SLUS_200.90";
}

/** An empty host that holds one disc image of an edition and the folders a setup starts from. */
fs::path fresh(const std::string &key = "eu") {
    fake_disk().clear();
    g_shimmy = {};
    fake_disk().put("/media/game.iso", text_of(make_disc_image(boot_of(key), key, 0)));
    fake_disk().put("/bundle/dutyfree2000", kRuntime);
    fake_disk().put("/setup/self", "setup program");
    return "/media/game.iso";
}

std::string disk_text(const fs::path &path) {
    return fake_disk().text(path);
}

void every_disc_format_extracts_an_edition(const std::string &key) {
    const std::string boot = boot_of(key);
    const auto iso = text_of(make_disc_image(boot, key, 0));
    std::vector<std::pair<std::string, std::vector<uint8_t>>> discs{
        {"game.iso", make_disc_image(boot, key, 0)},
        {"mode1.bin", make_disc_image(boot, key, 1)},
        {"mode2.bin", make_disc_image(boot, key, 2)}};
    using fixture::Format;
    const auto raw = make_disc_image(boot, key, key == "eu" ? 2 : 1);
    for (auto format : {Format::V4Raw, Format::V4Zlib, Format::V5Raw, Format::Cdzl, Format::Cdlz})
        discs.emplace_back(std::to_string(static_cast<int>(format)) + ".chd",
                           fixture::image(raw, format));
    for (const auto &[name, bytes] : discs) {
        fake_disk().clear();
        fake_disk().put("/media/" + name, text_of(bytes));
        make_stage();
        std::string version;
        CHECK(refusal([&] {
                  version = installer::extract("/media/" + name, "/stage", {}, key).version;
              }).empty());
        CHECK(version == key);
        // An expanded disc is the plain ISO. A raw BIN is kept as it is.
        const bool raw_bin = name.ends_with(".bin");
        CHECK(disk_text("/stage/disc.bin") == (raw_bin ? text_of(bytes) : iso));
        CHECK(disk_text("/stage/" + boot) == key);
        CHECK(!fake_disk().has("/stage/PAK/asset-MISC.PAK"));
        CHECK(disk_text("/stage/defs/disc.json").find("textures/zzz.qpm") != std::string::npos);
        CHECK(disk_text("/stage/defs/disc.json").find("audio/music/1001.ogg") != std::string::npos);
        CHECK(disk_text("/stage/pack.json") == "{\"game\":\"dutyfree2000\",\"edition\":\"" + key +
                                                   "\",\"sha256\":\"" +
                                                   installer::versions[key == "us-2.0"   ? 0
                                                                       : key == "us-1.1" ? 1
                                                                                         : 2]
                                                       .digest +
                                                   "\"}\n");
        CHECK(fake_disk().folders.count("/stage/textures"));
    }
}

void extraction_reports_its_progress_and_checks_the_edition() {
    const fs::path disc = fresh();
    fake_disk().make_folder("/stage");
    std::vector<std::string> files;
    float last = 0;
    bool rising = true, counted = true;
    const installer::Extracted made = installer::extract(
        disc, "/stage",
        [&](const installer::Report &report) {
            rising = rising && report.fraction >= last && report.fraction <= 1;
            last = report.fraction;
            counted = counted && (report.activity == installer::Activity::Writing
                                      ? report.total == 0 && report.rate >= 0
                                      : report.done <= report.total && report.total > 0);
            files.push_back(report.file);
        },
        "eu");
    CHECK(rising && counted && made.version == "eu" && made.bytes > 0);
    CHECK(std::count(files.begin(), files.end(), "disc.bin") > 0);
    CHECK(std::count(files.begin(), files.end(), "PAK/MISC.PAK") > 0);
    CHECK(std::count(files.begin(), files.end(), "MUSIC/1001.MSC") == 1);
    const std::string file = disk_text("/stage/audio/music/1001.ogg");
    const std::vector<uint8_t> ogg(file.begin(), file.end());
    CHECK(df::level::music_match(music_track(), ogg) > 3);
    // The image of the edition gives the track again, as an older edition needs it.
    const auto music = installer::disc_music("/stage/disc.bin");
    CHECK(music.tracks == std::vector<std::string>{"1001.MSC"});
    CHECK(music.read("1001.MSC") == music_track());
    CHECK(std::count(files.begin(), files.end(), "mouse cursors") == 1);
    CHECK(refusal([&] {
              installer::extract(disc, "/stage", {}, "us-2.0");
          }).find("Disc edition changed") != std::string::npos);
}

/** The bytes of one made up sound. */
std::vector<uint8_t> sound_file() {
    df::level::Sound sound;
    sound.rate = 22050;
    sound.samples.assign(56, int16_t{99});
    return df::level::write_vag(sound);
}

void the_open_packs_of_the_disc_stay_as_open_files_alone() {
    const auto extract = [](const DiscPacks &packs) {
        fake_disk().clear();
        fake_disk().put("/media/game.iso",
                        text_of(make_disc_image("SLES_500.78", "eu", 0, "MISC.PAK", packs)));
        make_stage();
        return refusal([] { installer::extract("/media/game.iso", "/stage", {}, "eu"); });
    };
    const DiscPacks packs{{"ANIM.PAK", pack_with("anim/a.raw", dfs::test::animation_file())},
                          {"BG.PAK", pack_with("bg/level3/level3.raw", dfs::test::level_file())},
                          {"FRONTEND.PAK", pack_with("front/a.raw", dfs::test::object_file())},
                          {"OB.PAK", pack_with("ob/box/box.raw", dfs::test::object_file())},
                          {"SFX.PAK", pack_with("sfx/a.vag", sound_file())}};
    CHECK(extract(packs).empty());
    for (const char *file :
         {"defs/disc.json", "levels/level3/level3.glb", "models/box/box.glb", "audio/sfx/a.wav",
          "models/anim/a.glb", "models/front/a.glb", "disc.bin"}) {
        CHECK(fake_disk().has(fs::path("/stage") / file));
    }
    CHECK(fake_disk().has("/media/game.iso"));
    for (const auto &pack : df::level::kOpenPacks) {
        CHECK(!fake_disk().has("/stage/PAK/asset-" + std::string(pack.name)));
    }
    // The image of the edition still gives the packs, to which the check of a disc holds them.
    fake_disk().make_folder("/raw");
    installer::extract_packs("/stage/disc.bin", "/raw");
    for (const auto &[name, bytes] : packs) {
        CHECK(disk_text("/raw/PAK/asset-" + name) == text_of(bytes));
    }
    // A pack that does not convert is named, and the image of the player stays.
    for (size_t bad = 0; bad < packs.size(); ++bad) {
        DiscPacks torn = packs;
        torn[bad].second.assign(3000, 'x');
        CHECK(extract(torn).find(torn[bad].first) != std::string::npos);
        CHECK(fake_disk().has("/media/game.iso"));
    }
}

void bad_discs_are_refused_and_leave_nothing() {
    const auto cut = [] {
        auto bytes = make_disc_image("SLES_500.78", "eu", 0);
        bytes.resize(bytes.size() - 2048);
        return bytes;
    };
    auto torn = fixture::image(make_disc_image("SLES_500.78", "eu", 1), fixture::Format::Cdzl);
    torn.pop_back();
    const std::vector<std::vector<uint8_t>> bad = {
        {},
        make_disc_image("SLUS_200.90", "us-2.1", 0),
        cut(),
        make_disc_image("SLES_500.78", "eu", 0, "../MISC.PAK"),
        make_disc_image("SLES_500.78", "eu", 0, "MISC.PAK", {}, "SOUND"),
        fixture::image(make_disc_image("SLES_500.78", "ev", 1), fixture::Format::Cdlz),
        torn,
    };
    for (const auto &bytes : bad) {
        fake_disk().clear();
        fake_disk().put("/media/bad.iso", text_of(bytes));
        fake_disk().make_folder("/stage");
        CHECK(!refusal([] { installer::extract("/media/bad.iso", "/stage", {}, {}); }).empty());
        CHECK(!fake_disk().has("/stage/pack.json"));
    }
}

void a_disk_without_room_is_refused_before_anything_is_written() {
    constexpr uint64_t pack = uint64_t{1356} * 1024 * 1024;
    // A raw image of 22 sectors keeps 304 bytes of each beside its data.
    for (const auto &[mode, required] :
         {std::pair<int, uint64_t>{0, pack}, std::pair<int, uint64_t>{2, pack + 22 * 304}}) {
        fake_disk().clear();
        fake_disk().put("/media/game.bin", text_of(make_disc_image("SLES_500.78", "eu", mode)));
        make_stage();
        fake_disk().available = required - 1;
        const auto files = fake_disk().files.size();
        const auto folders = fake_disk().folders.size();
        CHECK(refusal([] { installer::extract("/media/game.bin", "/stage", {}, "eu"); }) ==
              "Not enough free disk space to extract the game. Required: " +
                  std::to_string(required) + " bytes. Available: " + std::to_string(required - 1) +
                  " bytes. Free some space and try again.");
        CHECK(fake_disk().files.size() == files && fake_disk().folders.size() == folders);
        fake_disk().available = required;
        CHECK(refusal([] { installer::extract("/media/game.bin", "/stage", {}, "eu"); }).empty());
    }
}

void disc_selection_is_validated() {
    const fs::path disc = fresh("us-1.1");
    CHECK(installer::validate_disc(disc) == "us-1.1");
    CHECK(refusal([] { installer::validate_disc(""); }).starts_with("No disc selected"));
    CHECK(!refusal([] { installer::validate_disc("/media/missing.iso"); }).empty());
    fake_disk().put("/media/game.zip", disk_text(disc));
    CHECK(!refusal([] { installer::validate_disc("/media/game.zip"); }).empty());
    fake_disk().put(
        "/media/GAME.CHD",
        text_of(fixture::image(make_disc_image("SLES_500.78", "eu", 2), fixture::Format::Cdlz)));
    CHECK(installer::validate_disc("/media/GAME.CHD") == "eu");
}

int run_main(std::vector<std::string> args) {
    std::vector<char *> argv;
    for (auto &arg : args)
        argv.push_back(arg.data());
    argv.push_back(nullptr);
    return installer::run_command(static_cast<int>(args.size()), argv.data());
}

void other_command_lines_open_the_window_or_the_uninstaller() {
    fresh();
    CHECK(run_main({"setup"}) == 5);
    CHECK((g_shimmy.argv == std::vector<std::string>{"setup"}));
    CHECK(run_main({"/games/uninstall-dutyfree2000", "--silent", "--keep-user-data"}) == 5);
    CHECK((g_shimmy.argv == std::vector<std::string>{"/games/uninstall-dutyfree2000", "--uninstall",
                                                     "--silent", "--keep-user-data"}));
}

void the_window_installs_the_program_and_keeps_the_saves_of_every_edition() {
    fresh();
    setenv("SHIMMY_GAME_BIN", "/bundle/dutyfree2000", 1);
    bool opened = false;
    g_shimmy.window = [&](const ShimmyGameDescriptor &game) {
        opened = true;
        CHECK(std::string_view(game.id) == "dutyfree2000");
        CHECK(game.game_icon_png_size == 8 && game.title_banner_png_size == 5);
        CHECK(!game.register_shortcuts && !game.launch_game);
        const std::vector<std::string> kept(
            game.preserved_user_paths, game.preserved_user_paths + game.preserved_user_path_count);
        for (const char *path : {"memcards", "user", "packs/eu/memcards", "packs/us-2.0/user"})
            CHECK(std::count(kept.begin(), kept.end(), path) == 1);

        char err[256]{};
        fake_disk().make_folder("/games");
        CHECK(game.install_binary(&game, "/games", err, sizeof err, game.userdata));
        CHECK(disk_text("/games/dutyfree2000") == kRuntime);
        CHECK(fake_disk().runnable.count("/games/dutyfree2000"));
        CHECK(disk_text("/games/version.txt") == "0.1.0-beta.2\n");
        CHECK(g_shimmy.entry_exec == "/games/dutyfree2000");
        CHECK(g_shimmy.entry_icon == "/games/dutyfree2000.png");
        CHECK(disk_text("/games/uninstall-dutyfree2000") == "setup program");
        CHECK(disk_text("/games/README.txt") == "R" && disk_text("/games/LICENSE") == "L");
        CHECK(disk_text("/games/THIRD_PARTY.txt") == "n");

        unsetenv("SHIMMY_GAME_BIN");
        CHECK(!game.install_binary(&game, "/games", err, sizeof err, game.userdata));
        CHECK(std::string_view(err).starts_with("Missing bundled game"));
    };
    CHECK(run_main({"setup"}) == 5);
    CHECK(opened);
}

/* The rule the uninstaller asks for every file below a folder it removes. */
void the_images_of_the_player_are_told_apart_from_the_files_of_the_setup() {
    for (const char *path :
         {"game.iso", "GAME.CHD", "disc.bin", "user/disc.bin", "media/disc.bin", "a/b/c/dump.bin",
          "roms/other.z64", "game.cue", "packs/eu/mine.bin", "packs/eu/extra/disc.bin",
          "packs/eu/own.iso", "levels/level1.albedo.bin"}) {
        CHECK(installer::is_player_image(path, nullptr));
    }
    for (const char *path :
         {"dutyfree2000", "version.txt", "video.cfg", "memcards/card.mcd", "README.txt",
          "packs/eu/disc.bin", "packs/us-2.0.stage/disc.bin", "packs/eu/.repair/disc.bin",
          "packs/eu/levels/level1.albedo.bin", "packs/eu/levels/level12.light_scene.bin",
          "packs/eu/PAK/asset-01.PAK"}) {
        CHECK(!installer::is_player_image(path, nullptr));
    }
}

void the_uninstaller_is_told_to_keep_player_images() {
    fresh();
    bool opened = false;
    g_shimmy.window = [&](const ShimmyGameDescriptor &game) {
        opened = true;
        CHECK(game.is_player_image == installer::is_player_image);
    };
    CHECK(run_main({"/games/uninstall-dutyfree2000", "--silent", "--remove-everything"}) == 5);
    CHECK(opened);
    g_shimmy.window = nullptr;
}

} // namespace

extern "C" {
int shimmy_installer_main(const ShimmyGameDescriptor *desc, int argc, char **argv) {
    g_shimmy.argv.assign(argv, argv + argc);
    if (g_shimmy.window)
        g_shimmy.window(*desc);
    return 5;
}
bool shimmy_paths_binary_path(char *out, size_t cap) {
    std::snprintf(out, cap, "/setup/self");
    return true;
}
bool shimmy_desktop_write_linux_desktop_entry(const char *file, const ShimmyGameDescriptor *,
                                              const char *binary, const char *, const char *icon,
                                              char *, size_t) {
    g_shimmy.entry_exec = binary;
    g_shimmy.entry_icon = icon;
    *df::host::create(file) << "[Desktop Entry]\n";
    return true;
}
}

int main(int argc, char **argv) {
    test_begin();
    CaseGroup cases(argc, argv);
    // The long cases come first, so that each share gets one of them.
    for (const char *key : {"us-2.0", "us-1.1", "eu"}) {
        cases.run(key, [key] { every_disc_format_extracts_an_edition(key); });
    }
    cases.run("progress", extraction_reports_its_progress_and_checks_the_edition);
    cases.run("open_packs", the_open_packs_of_the_disc_stay_as_open_files_alone);
    cases.run("bad_discs", bad_discs_are_refused_and_leave_nothing);
    cases.run("room", a_disk_without_room_is_refused_before_anything_is_written);
    cases.run("selection", disc_selection_is_validated);
    cases.run("command_line", other_command_lines_open_the_window_or_the_uninstaller);
    cases.run("window", the_window_installs_the_program_and_keeps_the_saves_of_every_edition);
    cases.run("images", the_images_of_the_player_are_told_apart_from_the_files_of_the_setup);
    cases.run("uninstaller", the_uninstaller_is_told_to_keep_player_images);
    return test_finish();
}
