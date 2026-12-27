// SPDX-License-Identifier: GPL-3.0-or-later
// The native setup: disc reading, the install folder, the command line and the callbacks of the
// window. The host files are held in memory and Shimmy is faked, so nothing is built or started.
// The editions are synthetic: the program of a disc is its edition key.
#include "chd_fixture.h"
#include "dfs_check.h"
#include "disc.h"
#include "fakes/fake_host.h"
#include "install.h"
#include "uninstall.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <shimmy/desktop.h>
#include <shimmy/paths.h>
#include <shimmy/payload.h>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using df::host::fake_disk;

int setup_main(int argc, char **argv);
namespace installer {
void install_windows_runtime(const fs::path &stage, const fs::path &destination);
}

// The linker defines these from the embedded files. Each pair brackets one short text.
asm(".section .rodata\n"
    ".globl _binary_dutyfree2000_title_png_start\n_binary_dutyfree2000_title_png_start:\n"
    ".ascii \"TITLE\"\n"
    ".globl _binary_dutyfree2000_title_png_end\n_binary_dutyfree2000_title_png_end:\n"
    ".globl _binary_installer_png_start\n_binary_installer_png_start:\n.ascii \"SETUPICON\"\n"
    ".globl _binary_installer_png_end\n_binary_installer_png_end:\n"
    ".globl _binary_game_png_start\n_binary_game_png_start:\n.ascii \"GAMEICON\"\n"
    ".globl _binary_game_png_end\n_binary_game_png_end:\n"
    ".globl _binary_dutyfree2000_exe_gz_start\n_binary_dutyfree2000_exe_gz_start:\n"
    ".ascii \"PACKED\"\n"
    ".globl _binary_dutyfree2000_exe_gz_end\n_binary_dutyfree2000_exe_gz_end:\n"
    ".previous\n");

namespace {

/** What the fake Shimmy was asked, and what it answers. */
struct FakeShimmy {
    std::vector<std::string> argv;
    std::function<void(const ShimmyGameDescriptor &)> window;
    std::string entry_exec, entry_icon, registered, launched;
    ShimmyPayloadStatus payload = SHIMMY_PAYLOAD_OK;
} g_shimmy;

const std::string kRuntime = "synthetic runtime";

void put_u32(std::vector<uint8_t> &b, size_t off, uint32_t v) {
    for (int i = 0; i < 4; ++i)
        b[off + i] = static_cast<uint8_t>((v >> (i * 8)) & 0xFFu);
}

std::vector<uint8_t> make_disc_image(const std::string &boot, const std::string &program, int mode,
                                     const std::string &asset_name = "MISC.PAK") {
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
    auto pk = entry(asset_name + ";1", 20, 2050);
    std::memcpy(blocks[18].data(), pk.data(), pk.size());
    std::memcpy(blocks[19].data(), program.data(), program.size());
    std::memset(blocks[20].data(), 'a', 2048);
    blocks[21][0] = 'b';
    blocks[21][1] = 'c';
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

std::string read(const fs::path &path) {
    return fake_disk().text(path);
}

void every_disc_format_extracts_every_edition() {
    for (const std::string key : {"us-2.0", "us-1.1", "eu"}) {
        const std::string boot = boot_of(key);
        const auto iso = text_of(make_disc_image(boot, key, 0));
        std::vector<std::pair<std::string, std::vector<uint8_t>>> discs{
            {"game.iso", make_disc_image(boot, key, 0)},
            {"mode1.bin", make_disc_image(boot, key, 1)},
            {"mode2.bin", make_disc_image(boot, key, 2)}};
        using fixture::Format;
        const auto raw = make_disc_image(boot, key, key == "eu" ? 2 : 1);
        for (auto format :
             {Format::V4Raw, Format::V4Zlib, Format::V5Raw, Format::Cdzl, Format::Cdlz})
            discs.emplace_back(std::to_string(static_cast<int>(format)) + ".chd",
                               fixture::image(raw, format));
        for (const auto &[name, bytes] : discs) {
            fake_disk().clear();
            fake_disk().put("/media/" + name, text_of(bytes));
            fake_disk().make_folder("/stage");
            std::string version;
            CHECK(refusal([&] {
                      version = installer::extract("/media/" + name, "/stage", {}, key);
                  }).empty());
            CHECK(version == key);
            // An expanded disc is the plain ISO. A raw BIN is kept as it is.
            const bool raw_bin = name.ends_with(".bin");
            CHECK(read("/stage/disc.bin") == (raw_bin ? text_of(bytes) : iso));
            CHECK(read("/stage/" + boot) == key);
            CHECK(read("/stage/PAK/asset-MISC.PAK") == std::string(2048, 'a') + "bc");
            CHECK(read("/stage/pack.json") == "{\"game\":\"dutyfree2000\",\"edition\":\"" + key +
                                                  "\",\"sha256\":\"" +
                                                  installer::versions[key == "us-2.0"   ? 0
                                                                      : key == "us-1.1" ? 1
                                                                                        : 2]
                                                      .digest +
                                                  "\"}\n");
            CHECK(fake_disk().folders.count("/stage/textures"));
        }
    }
}

void extraction_reports_its_progress_and_checks_the_edition() {
    const fs::path disc = fresh();
    fake_disk().make_folder("/stage");
    std::vector<std::string> steps;
    int last = -1;
    bool rising = true;
    installer::extract(
        disc, "/stage",
        [&](int value, const std::string &step) {
            rising = rising && value >= last;
            last = value;
            steps.push_back(step);
        },
        "eu");
    CHECK(rising && last <= 88);
    CHECK(std::count(steps.begin(), steps.end(), "Copying disc image") > 0);
    CHECK(std::count(steps.begin(), steps.end(), "Extracting game files") > 0);
    CHECK(refusal([&] {
              installer::extract(disc, "/stage", {}, "us-2.0");
          }).find("Disc edition changed") != std::string::npos);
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
        fixture::image(make_disc_image("SLES_500.78", "ev", 1), fixture::Format::Cdlz),
        torn,
    };
    for (const auto &bytes : bad) {
        fake_disk().clear();
        fake_disk().put("/media/bad.iso", text_of(bytes));
        CHECK(!refusal([] { installer::install("/media/bad.iso", "/games"); }).empty());
        CHECK(df::host::list("/games").empty());
    }
}

void disc_selection_is_validated() {
    const fs::path disc = fresh("us-1.1");
    CHECK(installer::validate_disc(disc) == "us-1.1");
    CHECK(refusal([] { installer::validate_disc(""); }).starts_with("No disc selected"));
    CHECK(!refusal([] { installer::validate_disc("/media/missing.iso"); }).empty());
    fake_disk().put("/media/game.zip", read(disc));
    CHECK(!refusal([] { installer::validate_disc("/media/game.zip"); }).empty());
    fake_disk().put(
        "/media/GAME.CHD",
        text_of(fixture::image(make_disc_image("SLES_500.78", "eu", 2), fixture::Format::Cdlz)));
    CHECK(installer::validate_disc("/media/GAME.CHD") == "eu");
}

void install_writes_the_edition_folder() {
    const fs::path disc = fresh();
    setenv("SHIMMY_GAME_BIN", "/bundle/dutyfree2000", 1);
    CHECK(installer::install(disc, "/games") == "eu");
    CHECK(read("/games/eu/dutyfree2000") == kRuntime);
    CHECK(fake_disk().runnable.count("/games/eu/dutyfree2000"));
    CHECK(read("/games/eu/version.txt") == "0.1.0-beta.2\n");
    CHECK(read("/games/eu/disc.bin") == read(disc));
    CHECK(g_shimmy.entry_exec == "/games/eu/dutyfree2000");
    CHECK(g_shimmy.entry_icon == "/games/dutyfree2000.png");
    CHECK(fake_disk().runnable.count("/games/eu/DutyFree2000.desktop"));
    CHECK(!fake_disk().has("/games/.extracting"));
}

void install_keeps_user_files_and_refuses_to_overwrite() {
    const fs::path disc = fresh();
    setenv("SHIMMY_GAME_BIN", "/bundle/dutyfree2000", 1);
    // Only saves left by an uninstall: they return into the new install.
    fake_disk().put("/games/eu/memcards/mc0.ps2", "save");
    fake_disk().put("/games/eu/options.cfg", "options");
    CHECK(installer::install(disc, "/games") == "eu");
    CHECK(read("/games/eu/memcards/mc0.ps2") == "save");
    CHECK(read("/games/eu/options.cfg") == "options");
    CHECK(!fake_disk().has("/games/.previous-eu"));

    // An installed edition is replaced only when the caller asks.
    CHECK(refusal([&] { installer::install(disc, "/games"); }).find("already exists") !=
          std::string::npos);
    CHECK(read("/games/eu/memcards/mc0.ps2") == "save");
    fake_disk().put("/games/eu/stale.bin", "old");
    CHECK(installer::install(disc, "/games", true) == "eu");
    CHECK(read("/games/eu/memcards/mc0.ps2") == "save" && !fake_disk().has("/games/eu/stale.bin"));

    // A folder with foreign files and no install is never replaced.
    fake_disk().remove_tree("/games/eu");
    fake_disk().put("/games/eu/holiday.jpg", "photo");
    CHECK(!refusal([&] { installer::install(disc, "/games", true); }).empty());
    CHECK(read("/games/eu/holiday.jpg") == "photo");

    fake_disk().make_folder("/games/.extracting");
    CHECK(refusal([&] { installer::install(disc, "/games"); }).find("Setup directory busy") == 0);
}

void a_failed_install_puts_the_previous_folder_back() {
    const fs::path disc = fresh();
    fake_disk().put("/games/eu/memcards/mc0.ps2", "save");
    unsetenv("SHIMMY_GAME_BIN");
    CHECK(refusal([&] { installer::install(disc, "/games"); }).find("Missing bundled game") == 0);
    CHECK(read("/games/eu/memcards/mc0.ps2") == "save");
    CHECK(!fake_disk().has("/games/.extracting") && !fake_disk().has("/games/.previous-eu"));
}

void windows_runtime_unpacks_the_payload() {
    fresh();
    fake_disk().make_folder("/stage");
    installer::install_windows_runtime("/stage", "/games/eu");
    CHECK(read("/stage/dutyfree2000.exe") == "unpacked PACKED");
    CHECK(read("/stage/version.txt") == "0.1.0-beta.2\n");
    g_shimmy.payload = SHIMMY_PAYLOAD_ERR_CHECKSUM;
    CHECK(refusal([] {
              installer::install_windows_runtime("/stage", "/games/eu");
          }).find("The installer is damaged") == 0);
}

int run_main(std::vector<std::string> args) {
    std::vector<char *> argv;
    for (auto &arg : args)
        argv.push_back(arg.data());
    argv.push_back(nullptr);
    return setup_main(static_cast<int>(args.size()), argv.data());
}

void command_line_installs_with_the_bundled_files() {
    const fs::path disc = fresh();
    setenv("SHIMMY_GAME_BIN", "/bundle/dutyfree2000", 1);
    CHECK(run_main({"setup", disc.string(), "/games"}) == 0);
    CHECK(read("/games/eu/dutyfree2000") == kRuntime);
    CHECK(read("/games/dutyfree2000.png") == "GAMEICON");
    CHECK(read("/games/uninstall-dutyfree2000") == "setup program");
    CHECK(read("/games/README.txt") == "R" && read("/games/LICENSE") == "L");
    CHECK(read("/games/THIRD_PARTY.txt") == "n");
    CHECK(run_main({"setup", disc.string(), "/games"}) == 1);
}

void other_command_lines_open_the_window_or_the_uninstaller() {
    fresh();
    CHECK(run_main({"setup"}) == 5);
    CHECK((g_shimmy.argv == std::vector<std::string>{"setup"}));
    CHECK(run_main({"/games/uninstall-dutyfree2000", "--silent", "--keep-user-data"}) == 5);
    CHECK((g_shimmy.argv == std::vector<std::string>{"/games/uninstall-dutyfree2000", "--uninstall",
                                                     "--silent", "--keep-user-data"}));
}

void window_callbacks_validate_extract_and_register() {
    const fs::path disc = fresh();
    setenv("SHIMMY_GAME_BIN", "/bundle/dutyfree2000", 1);
    bool opened = false;
    g_shimmy.window = [&](const ShimmyGameDescriptor &game) {
        opened = true;
        CHECK(std::string_view(game.id) == "dutyfree2000" && game.edition_count == 3);
        CHECK(game.pack_schema_version == DF_PACK_SCHEMA_VERSION);
        CHECK(game.game_icon_png_size == 8 && game.title_banner_png_size == 5);
        const std::vector<std::string> kept(
            game.preserved_user_paths, game.preserved_user_paths + game.preserved_user_path_count);
        for (const char *path : {"memcards", "user", "eu/memcards", "us-2.0/options.cfg"})
            CHECK(std::count(kept.begin(), kept.end(), path) == 1);
        char key[32]{}, label[64]{}, err[256]{};
        CHECK(game.validate_media(disc.c_str(), key, sizeof key, label, sizeof label, err,
                                  sizeof err, game.userdata));
        CHECK(std::string_view(key) == "eu" && std::string_view(label) == "TimeSplitters (Europe)");
        CHECK(!game.validate_media("/media/none.iso", key, sizeof key, label, sizeof label, err,
                                   sizeof err, game.userdata));
        CHECK(err[0] != '\0');

        int reports = 0;
        fake_disk().make_folder("/games/.stage");
        CHECK(game.extract_media(
            disc.c_str(), "/games/.stage", "eu",
            [](int, const char *, void *count) { ++*static_cast<int *>(count); }, &reports, err,
            sizeof err, game.userdata));
        CHECK(reports > 0 && read("/games/.stage/SLES_500.78") == "eu");
        for (const auto &[stage, edition] : std::vector<std::pair<const char *, const char *>>{
                 {"relative/.stage", "eu"}, {"/.stage", "eu"}, {"/games/.stage", ""}}) {
            CHECK(!game.extract_media(disc.c_str(), stage, edition, nullptr, nullptr, err,
                                      sizeof err, game.userdata));
            CHECK(std::string_view(err).starts_with("Invalid destination"));
        }
        fake_disk().put("/blocked/eu", "a file");
        CHECK(!game.extract_media(disc.c_str(), "/blocked/.stage", "eu", nullptr, nullptr, err,
                                  sizeof err, game.userdata));
        CHECK(std::string_view(err).starts_with("Invalid edition folder"));

        fake_disk().make_folder("/games/eu");
        CHECK(game.install_binary(&game, "/games", "eu", err, sizeof err, game.userdata));
        CHECK(read("/games/eu/dutyfree2000") == kRuntime);
        CHECK(read("/games/uninstall-dutyfree2000") == "setup program");
        CHECK(game.register_shortcuts(&game, "/games", "", "/games/icon.png", true, true, err,
                                      sizeof err, game.userdata));
        CHECK(g_shimmy.registered == "/games/eu/dutyfree2000");
        CHECK(game.launch_game(&game, "/games", "", err, sizeof err, game.userdata));
        CHECK(g_shimmy.launched == "/games/eu/dutyfree2000");
    };
    CHECK(run_main({"setup"}) == 5);
    CHECK(opened);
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
bool shimmy_desktop_clean_binary_path(const ShimmyGameDescriptor *desc, const char *dir, char *out,
                                      size_t cap) {
    std::snprintf(out, cap, "%s/%s", dir, desc->executable_name);
    return true;
}
bool shimmy_desktop_register_shortcuts(const ShimmyGameDescriptor *, const char *,
                                       const char *binary, const char *, bool, bool, char *,
                                       size_t) {
    g_shimmy.registered = binary;
    return true;
}
bool shimmy_desktop_launch_binary(const char *binary, const char *, char *, size_t) {
    g_shimmy.launched = binary;
    return true;
}
ShimmyPayloadStatus shimmy_payload_decompress(const uint8_t *packed, size_t size, size_t,
                                              uint8_t **out, size_t *out_size) {
    if (g_shimmy.payload != SHIMMY_PAYLOAD_OK)
        return g_shimmy.payload;
    const std::string bytes = "unpacked " + std::string(packed, packed + size);
    *out = static_cast<uint8_t *>(std::malloc(bytes.size()));
    if (!*out)
        return SHIMMY_PAYLOAD_ERR_NOMEM;
    std::memcpy(*out, bytes.data(), bytes.size());
    *out_size = bytes.size();
    return SHIMMY_PAYLOAD_OK;
}
void shimmy_payload_free(void *p) {
    std::free(p);
}
const char *shimmy_payload_status_string(ShimmyPayloadStatus) {
    return "checksum";
}
}

int main() {
    test_begin();
    every_disc_format_extracts_every_edition();
    extraction_reports_its_progress_and_checks_the_edition();
    bad_discs_are_refused_and_leave_nothing();
    disc_selection_is_validated();
    install_writes_the_edition_folder();
    install_keeps_user_files_and_refuses_to_overwrite();
    a_failed_install_puts_the_previous_folder_back();
    windows_runtime_unpacks_the_payload();
    command_line_installs_with_the_bundled_files();
    other_command_lines_open_the_window_or_the_uninstaller();
    window_callbacks_validate_extract_and_register();
    return test_finish();
}
