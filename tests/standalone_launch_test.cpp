// SPDX-License-Identifier: GPL-3.0-or-later
#include "boot/standalone.h"
#include "df_recomp.h"
#include "iop/mc.h"
#include "qcommon/com_pack.h"
#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <shimmy/wizard.h>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct EnvGuard {
    std::string name;
    bool had = false;
    std::string old_value;

    explicit EnvGuard(const char *key) : name(key) {
        if (const char *v = std::getenv(key)) {
            had = true;
            old_value = v;
        }
    }

    void set(const std::string &value) {
        assert(setenv(name.c_str(), value.c_str(), 1) == 0);
    }

    void clear() {
        assert(unsetenv(name.c_str()) == 0);
    }

    ~EnvGuard() {
        if (had)
            setenv(name.c_str(), old_value.c_str(), 1);
        else
            unsetenv(name.c_str());
    }
};

void test_parse_args() {
    char p[] = "timesplitters";
    char f_nodlg[] = "--no-dialog";
    char f_disc[] = "--disc";
    char v_disc[] = "/tmp/game.chd";
    char f_disc_eq[] = "--disc=/tmp/other.iso";
    char f_elf[] = "SLUS_200.90";
    char f_bad[] = "--unknown";

    {
        char *argv[] = {p};
        auto a = standalone_parse_args(1, argv);
        assert(a.use_standalone && !a.error && !a.no_dialog && a.disc_path.empty());
    }
    {
        char *argv[] = {p, f_nodlg};
        auto a = standalone_parse_args(2, argv);
        assert(a.use_standalone && !a.error && a.no_dialog && a.disc_path.empty());
    }
    {
        char *argv[] = {p, f_disc, v_disc, f_nodlg};
        auto a = standalone_parse_args(4, argv);
        assert(a.use_standalone && !a.error && a.no_dialog &&
               a.disc_path == fs::path("/tmp/game.chd"));
    }
    {
        char *argv[] = {p, f_disc_eq};
        auto a = standalone_parse_args(2, argv);
        assert(a.use_standalone && !a.error && !a.no_dialog &&
               a.disc_path == fs::path("/tmp/other.iso"));
    }
    {
        char *argv[] = {p, f_disc};
        auto a = standalone_parse_args(2, argv);
        assert(a.use_standalone && a.error);
    }
    {
        char *argv[] = {p, f_nodlg, f_bad};
        auto a = standalone_parse_args(3, argv);
        assert(a.use_standalone && a.error);
    }
    {
        char *argv[] = {p, f_elf};
        auto a = standalone_parse_args(2, argv);
        assert(!a.use_standalone && !a.error);
    }
}

void test_search_order() {
    StandaloneOptions opts{};
    opts.exe_dir = fs::path("/opt/game/bin");
    opts.xdg_data_home = "/home/user/.local/share";
    opts.xdg_data_dirs = "";
    opts.slug = "timesplitters";

    auto dirs = standalone_search_dirs(opts);
    auto index_of = [&](const fs::path &p) -> size_t {
        auto it = std::find(dirs.begin(), dirs.end(), p);
        assert(it != dirs.end());
        return static_cast<size_t>(it - dirs.begin());
    };

    assert(index_of("/opt/game/bin") < index_of("/opt/game/bin/data"));
    assert(index_of("/opt/game/bin/data") < index_of("/home/user/.local/share/dutyfree2000"));
    assert(index_of("/home/user/.local/share/dutyfree2000") <
           index_of("/home/user/.local/share/dutyfree2000/packs/us-2.0"));
    assert(index_of("/home/user/.local/share/dutyfree2000/packs/eu") <
           index_of("/home/user/.local/share/timesplitters"));
    assert(index_of("/home/user/.local/share/timesplitters") <
           index_of("/home/user/.local/share/timesplitters/packs/us-2.0"));
    assert(index_of("/home/user/.local/share/timesplitters/packs/eu") <
           index_of("/usr/local/share/dutyfree2000"));
    assert(index_of("/usr/local/share/dutyfree2000/packs/eu") <
           index_of("/usr/local/share/timesplitters"));
    assert(index_of("/usr/local/share/timesplitters/packs/eu") <
           index_of("/usr/share/dutyfree2000"));
    assert(index_of("/usr/share/dutyfree2000/packs/eu") < index_of("/usr/share/timesplitters"));
    assert(index_of("/usr/share/timesplitters") <
           index_of("/usr/share/timesplitters/packs/us-2.0"));
    // The bare edition folder is not searched.
    assert(std::find(dirs.begin(), dirs.end(), fs::path("/usr/share/timesplitters/us-2.0")) ==
           dirs.end());

    // Explicit directory takes precedence and stays isolated.
    opts.explicit_dir = "/custom/disc";
    auto explicit_dirs = standalone_search_dirs(opts);
    assert(explicit_dirs.front() == fs::path("/custom/disc"));
    assert(std::find(explicit_dirs.begin(), explicit_dirs.end(),
                     fs::path("/custom/disc/packs/us-2.0")) != explicit_dirs.end());
    assert(std::find(explicit_dirs.begin(), explicit_dirs.end(),
                     fs::path("/usr/share/timesplitters")) == explicit_dirs.end());
}

void test_readonly_xdg_data_dirs_and_memcards(const fs::path &root) {
    fs::path sys_share = root / "sys-share";
    fs::path ro_edition = sys_share / "timesplitters" / "packs" / "us-2.0";
    fs::path xdg_home = root / "xdg-home";
    fs::path exe_dir = root / "empty-exe";
    fs::create_directories(ro_edition);
    fs::create_directories(xdg_home);
    fs::create_directories(exe_dir);
    std::ofstream(ro_edition / "disc.bin") << "disc";
    std::ofstream(ro_edition / "SLUS_200.90") << "elf";
    dfs::write_pack(ro_edition, "us-2.0", "d");

    fs::permissions(ro_edition, fs::perms::owner_read | fs::perms::owner_exec,
                    fs::perm_options::replace);
    fs::permissions(sys_share / "timesplitters" / "packs",
                    fs::perms::owner_read | fs::perms::owner_exec, fs::perm_options::replace);
    fs::permissions(sys_share / "timesplitters", fs::perms::owner_read | fs::perms::owner_exec,
                    fs::perm_options::replace);

    EnvGuard guard_xdg("XDG_DATA_HOME");
    guard_xdg.set(xdg_home.string());

    auto saved_cwd = fs::current_path();
    static fs::path expected_ro;
    static fs::path expected_xdg;
    expected_ro = ro_edition;
    expected_xdg = xdg_home;

    StandaloneOptions opts{};
    opts.exe_dir = exe_dir;
    opts.xdg_data_home = xdg_home.string();
    opts.xdg_data_dirs = sys_share.string();
    opts.slug = "timesplitters";
    opts.no_dialog = true;

    char prog[] = "timesplitters";
    int rc = standalone_launch(
        prog,
        [](const dfs::Launch &args) {
            assert(fs::current_path() == expected_ro);
            assert(std::string_view(args.elf) == "SLUS_200.90");
            assert(std::string_view(args.disc) == "disc.bin");
            assert(mc_set_dir(nullptr));
            assert(fs::is_regular_file(expected_xdg / "dutyfree2000" / "memcards" / "mc0.ps2"));
            assert(!fs::exists(expected_ro / "memcards"));
            mc_reset_state();
            return 42;
        },
        opts);
    fs::current_path(saved_cwd);
    fs::permissions(sys_share / "timesplitters", fs::perms::owner_all, fs::perm_options::replace);
    fs::permissions(sys_share / "timesplitters" / "packs", fs::perms::owner_all,
                    fs::perm_options::replace);
    fs::permissions(ro_edition, fs::perms::owner_all, fs::perm_options::replace);
    assert(rc == 42);
}

void test_first_run_gui_wiring(const fs::path &root) {
    fs::path xdg_home = root / "gui-xdg";
    fs::path exe_dir = root / "gui-exe";
    fs::path empty_sys = root / "gui-sys";
    fs::create_directories(xdg_home);
    fs::create_directories(exe_dir);
    fs::create_directories(empty_sys);

    EnvGuard guard_xdg("XDG_DATA_HOME");
    guard_xdg.set(xdg_home.string());

    // 1) User cancels setup dialog -> exits 0 without booting.
    static bool saw_descriptor = false;
    static fs::path gui_expected_root;
    saw_descriptor = false;
    gui_expected_root = xdg_home / "dutyfree2000";

    StandaloneOptions opts{};
    opts.exe_dir = exe_dir;
    opts.xdg_data_home = xdg_home.string();
    opts.xdg_data_dirs = empty_sys.string();
    opts.slug = "timesplitters";
    opts.disc_env = "";
    opts.has_display = true;
    opts.gui_runner = [](const ShimmyGameDescriptor *desc) -> int {
        assert(desc != nullptr);
        assert(std::string_view(desc->id) == "dutyfree2000");
        assert(std::string_view(desc->title) == "DutyFree2000");
        assert(std::string_view(desc->media_filter) == "*.chd;*.iso;*.bin");
        assert(desc->edition_count == 3);
        assert(desc->installer_icon_png && desc->installer_icon_png_size > 0);
        assert(desc->game_icon_png && desc->game_icon_png_size > 0);
        assert(desc->title_banner_png && desc->title_banner_png_size > 0);
        assert(desc->validate_media && desc->extract_media && desc->launch_game);
        assert(desc->first_run_dir && fs::path(desc->first_run_dir) == gui_expected_root);

        ShimmyWizardState state{};
        shimmy_wizard_init(&state, desc);
        assert(state.in_place && fs::path(state.install_dir) == gui_expected_root);
        shimmy_wizard_destroy(&state);

        // Invalid media must fail validation cleanly.
        char key[64]{}, label[128]{}, err[256]{};
        assert(!desc->validate_media("/nonexistent/disc.chd", key, sizeof key, label, sizeof label,
                                     err, sizeof err, desc->userdata));
        assert(err[0] != '\0');
        saw_descriptor = true;
        return 0;
    };

    char prog[] = "timesplitters";
    int cancel_rc = standalone_launch(prog, [](const dfs::Launch &) { return 99; }, opts);
    assert(saw_descriptor);
    assert(cancel_rc == 0);

    // 2) Setup succeeds without copying system binary -> boots immediately.
    auto saved_cwd = fs::current_path();
    opts.gui_runner = [](const ShimmyGameDescriptor *desc) -> int {
        fs::path edition_dir = gui_expected_root / "packs" / "eu";
        fs::create_directories(edition_dir);
        std::ofstream(edition_dir / "disc.bin") << "extracted-disc";
        std::ofstream(edition_dir / "SLES_500.78") << "extracted-elf";
        dfs::write_pack(edition_dir, "eu", "d");
        char err[256]{};
        assert(desc->launch_game(desc, gui_expected_root.c_str(), "", err, sizeof err,
                                 desc->userdata));
        return 0;
    };

    int boot_rc = standalone_launch(
        prog,
        [](const dfs::Launch &args) {
            assert(fs::current_path() == gui_expected_root / "packs" / "eu");
            assert(std::string_view(args.elf) == "SLES_500.78");
            assert(std::string_view(args.disc) == "disc.bin");
            return 73;
        },
        opts);
    fs::current_path(saved_cwd);
    assert(boot_rc == 73);
    // Verify no system binary was copied into XDG_DATA_HOME/dutyfree2000.
    assert(!fs::exists(gui_expected_root / "dutyfree2000"));
    assert(!fs::exists(gui_expected_root / "timesplitters"));
    assert(!fs::exists(gui_expected_root / "packs" / "eu" / "dutyfree2000"));
    assert(!fs::exists(gui_expected_root / "packs" / "eu" / "timesplitters"));
}

void test_real_binary_no_dialog_exit_3(const fs::path &binary, const fs::path &root) {
    fs::path empty_home = root / "sub-home";
    fs::path empty_xdg = root / "sub-xdg";
    fs::path empty_sys = root / "sub-sys";
    fs::create_directories(empty_home);
    fs::create_directories(empty_xdg);
    fs::create_directories(empty_sys);

    EnvGuard guard_home("HOME");
    EnvGuard guard_xdg("XDG_DATA_HOME");
    EnvGuard guard_dirs("XDG_DATA_DIRS");
    EnvGuard guard_disc("DUTYFREE2000_DISC");
    EnvGuard guard_display("DISPLAY");
    EnvGuard guard_wayland("WAYLAND_DISPLAY");
    guard_home.set(empty_home.string());
    guard_xdg.set(empty_xdg.string());
    guard_dirs.set(empty_sys.string());
    guard_disc.clear();
    guard_display.clear();
    guard_wayland.clear();

    auto r1 = df::run_process({binary.string(), "--no-dialog"}, root);
    assert(r1.exit_code == 3);
    assert(r1.stderr_data.find("DutyFree2000:") != std::string::npos);
    assert(r1.stderr_data.find("usage:") == std::string::npos);
    assert(r1.stderr_data.find("Shimmy") == std::string::npos);
    assert(r1.stderr_data.find("shimmy") == std::string::npos);

    // Zero-arg headless (no DISPLAY/WAYLAND_DISPLAY) also exits 3 without CLI usage text.
    auto r2 = df::run_process({binary.string()}, root);
    assert(r2.exit_code == 3);
    assert(r2.stderr_data.find("DutyFree2000:") != std::string::npos);
    assert(r2.stderr_data.find("usage:") == std::string::npos);
    assert(r2.stderr_data.find("Shimmy") == std::string::npos);
    assert(r2.stderr_data.find("shimmy") == std::string::npos);
}

// The shipped binary boots its engine from config.cfg and mounts a mod through the pack rules.
void test_real_binary_runs_engine(const fs::path &binary, const fs::path &root) {
    const fs::path data = root / "engine-xdg";
    const fs::path user = data / "TimeSplitters/Recomp/user";
    const fs::path mod = user / "mods/alpha";
    fs::create_directories(mod / "pak");
    std::ofstream(user / "config.cfg")
        << "seta diag_headless 1\nseta g_rngSeed 1311768467294899695\n";
    std::ofstream(mod / "mod.json") << R"({"name":"alpha"})";
    std::ofstream(mod / "pak/misc.pak") << "x";
    EnvGuard guard_xdg("XDG_DATA_HOME");
    guard_xdg.set(data.string());
    const std::vector<std::string> launch = {binary.string(), "--mod", "alpha", "absent.elf"};
    const auto booted = df::run_process(launch, root);
    assert(booted.exit_code == 1);
    assert(booted.stderr_data.find("rng seed 1311768467294899695\n") != std::string::npos);
    assert(booted.stderr_data.find("guest rng pinned to ") != std::string::npos);
    assert(booted.stderr_data.find("cannot read absent.elf") != std::string::npos);
    std::ofstream(mod / "pak/BIG.PAK") << "x";
    const auto refused = df::run_process(launch, root);
    assert(refused.exit_code == 1);
    assert(refused.stderr_data.find("alpha/pak/BIG.PAK is not a lowercase pack path") !=
           std::string::npos);
}

} // namespace

int main(int argc, char **argv) {
    assert(argc >= 3);
    fs::path binary = fs::canonical(argv[1]);
    fs::path work_base = fs::canonical(argv[2]);
    std::string tmpl = (work_base / "standalone-launch.XXXXXX").string();
    assert(mkdtemp(tmpl.data()) != nullptr);
    fs::path root(tmpl);

    test_parse_args();
    test_search_order();
    test_readonly_xdg_data_dirs_and_memcards(root);
    test_first_run_gui_wiring(root);
    test_real_binary_no_dialog_exit_3(binary, root);
    test_real_binary_runs_engine(binary, root);

    fs::remove_all(root);
    return 0;
}
