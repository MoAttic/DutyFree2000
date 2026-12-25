// SPDX-License-Identifier: GPL-3.0-or-later
#include "boot/standalone.h"
#include "chd_fixture.h"
#include "disc_run.h"
#include "install.h"
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <cstring>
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

void put_u32(std::vector<uint8_t> &b, size_t off, uint32_t v) {
    for (int i = 0; i < 4; ++i)
        b[off + i] = static_cast<uint8_t>((v >> (i * 8)) & 0xFFu);
}

std::vector<uint8_t> make_disc_image(const std::string &boot, const std::string &program,
                                     int mode) {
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

    auto pk = entry("MISC.PAK;1", 20, 2050);
    std::memcpy(blocks[18].data(), pk.data(), pk.size());
    std::memcpy(blocks[19].data(), program.data(), program.size());
    std::memset(blocks[20].data(), 'a', 2048);
    blocks[21][0] = 'b';
    blocks[21][1] = 'c';

    std::vector<uint8_t> out;
    if (mode > 0) {
        size_t off = (mode == 1) ? 16 : 24;
        for (const auto &b : blocks) {
            std::vector<uint8_t> raw(2352, 0);
            raw[0] = 0;
            std::memset(&raw[1], 0xff, 10);
            raw[15] = static_cast<uint8_t>(mode);
            std::memcpy(&raw[off], b.data(), 2048);
            out.insert(out.end(), raw.begin(), raw.end());
        }
    } else {
        for (const auto &b : blocks)
            out.insert(out.end(), b.begin(), b.end());
    }
    return out;
}

std::string read_str(const fs::path &p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void write_bytes(const fs::path &p, const std::vector<uint8_t> &bytes) {
    std::ofstream out(p, std::ios::binary);
    out.write(reinterpret_cast<const char *>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    assert(out.good());
}

void assert_no_staging_leftovers(const fs::path &dir) {
    for (const auto &ent : fs::directory_iterator(dir)) {
        auto name = ent.path().filename().string();
        assert(name.rfind(".shimmy-stage", 0) != 0);
        assert(name.rfind(".shimmy-previous", 0) != 0);
    }
}

} // namespace

int main(int argc, char **argv) {
    assert(argc >= 2);
    fs::path work_base = fs::canonical(argv[1]);
    std::string tmpl = (work_base / "standalone-extract.XXXXXX").string();
    assert(mkdtemp(tmpl.data()) != nullptr);
    fs::path root(tmpl);
    fs::path empty_exe = root / "empty-exe";
    fs::path empty_sys = root / "empty-sys";
    fs::create_directories(empty_exe);
    fs::create_directories(empty_sys);

    // Create synthetic CHD (us-2.0) and ISO (eu) fixtures.
    fs::path chd_path = root / "TimeSplitters (USA) (v2.00).chd";
    fs::path iso_path = root / "TimeSplitters (Europe).iso";
    auto raw_us20 = make_disc_image("SLUS_200.90", "us-2.0", 1);
    auto iso_us20 = make_disc_image("SLUS_200.90", "us-2.0", 0);
    auto chd_bytes = fixture::image(raw_us20, fixture::Format::Cdzl, root);
    write_bytes(chd_path, chd_bytes);
    auto iso_eu = make_disc_image("SLES_500.78", "eu", 0);
    write_bytes(iso_path, iso_eu);

    auto saved_cwd = fs::current_path();
    char prog[] = "timesplitters";

    // 1) --disc PATH with CHD extracts atomically into XDG_DATA_HOME/dutyfree2000/us-2.0 and boots.
    {
        fs::path xdg = root / "case-cli-disc";
        fs::create_directories(xdg);
        static fs::path expected_dir;
        expected_dir = xdg / "dutyfree2000" / "packs" / "us-2.0";

        StandaloneOptions opts{};
        opts.disc_path = chd_path;
        opts.exe_dir = empty_exe;
        opts.xdg_data_home = xdg.string();
        opts.xdg_data_dirs = empty_sys.string();
        opts.no_dialog = true;

        int rc = standalone_launch(
            prog,
            [](const dfs::Launch &args) {
                assert(fs::current_path() == expected_dir);
                assert(std::string_view(args.elf) == "SLUS_200.90");
                assert(std::string_view(args.disc) == "disc.bin");
                return 11;
            },
            opts);
        fs::current_path(saved_cwd);
        assert(rc == 11);
        assert(read_str(expected_dir / "SLUS_200.90") == "us-2.0");
        assert(read_str(expected_dir / "disc.bin") ==
               std::string(reinterpret_cast<const char *>(iso_us20.data()), iso_us20.size()));
        assert(read_str(expected_dir / "PAK" / "asset-MISC.PAK") == std::string(2048, 'a') + "bc");
        assert_no_staging_leftovers(xdg / "dutyfree2000");

        // The pack is recorded in install-manifest.json at the schema the build ships.
        fs::path data_root = xdg / "dutyfree2000";
        std::string manifest = read_str(data_root / "install-manifest.json");
        assert(manifest.find("\"pack_schema_version\": 1") != std::string::npos);
        assert(manifest.find("\"edition_key\": \"us-2.0\"") != std::string::npos);

        // Re-extracting (a repeat reinstall) keeps saves, user/, settings and mods, and writes
        // the same manifest bytes.
        fs::create_directories(data_root / "memcards");
        std::ofstream(data_root / "memcards" / "keep.ps2") << "savedata";
        fs::create_directories(data_root / "user");
        std::ofstream(data_root / "user" / "profile.sav") << "profile";
        int rc2 = standalone_launch(prog, [](const dfs::Launch &) { return 12; }, opts);
        fs::current_path(saved_cwd);
        assert(rc2 == 12);
        assert(read_str(data_root / "memcards" / "keep.ps2") == "savedata");
        assert(read_str(data_root / "user" / "profile.sav") == "profile");
        assert(read_str(data_root / "install-manifest.json") == manifest);

        // Settings and mods live only in user/, and a repeat extract leaves them there and never
        // writes them into the pack folder.
        fs::create_directories(data_root / "user" / "mods" / "m");
        std::ofstream(data_root / "user" / "mods" / "m" / "a.txt") << "mod";
        std::ofstream(data_root / "user" / "config.cfg") << "unbindall\n";
        int rc4 = standalone_launch(prog, [](const dfs::Launch &) { return 14; }, opts);
        fs::current_path(saved_cwd);
        assert(rc4 == 14);
        assert(read_str(data_root / "user" / "mods" / "m" / "a.txt") == "mod");
        assert(read_str(data_root / "user" / "config.cfg") == "unbindall\n");
        assert(!fs::exists(expected_dir / "mods") && !fs::exists(expected_dir / "config.cfg"));
        assert(read_str(data_root / "memcards" / "keep.ps2") == "savedata");
        assert(read_str(data_root / "user" / "profile.sav") == "profile");
        assert_no_staging_leftovers(data_root);

        // A pack in the bare edition folder, without packs/<edition_key>, is not found.
        fs::path bare = xdg / "bare" / "dutyfree2000";
        fs::create_directories(bare / "us-2.0");
        fs::copy(expected_dir, bare / "us-2.0", fs::copy_options::recursive);
        StandaloneOptions bare_opts = opts;
        bare_opts.disc_path.clear();
        bare_opts.xdg_data_home = (xdg / "bare").string();
        int rc3 = standalone_launch(prog, [](const dfs::Launch &) { return 13; }, bare_opts);
        fs::current_path(saved_cwd);
        assert(rc3 != 13);
    }

    // 2) DUTYFREE2000_DISC env extracts ISO into XDG_DATA_HOME/dutyfree2000/eu and boots.
    {
        fs::path xdg = root / "case-env-disc";
        fs::create_directories(xdg);
        static fs::path expected_dir;
        expected_dir = xdg / "dutyfree2000" / "packs" / "eu";

        StandaloneOptions opts{};
        opts.exe_dir = empty_exe;
        opts.xdg_data_home = xdg.string();
        opts.xdg_data_dirs = empty_sys.string();
        opts.disc_env = iso_path.string();
        opts.no_dialog = true;

        int rc = standalone_launch(
            prog,
            [](const dfs::Launch &args) {
                assert(fs::current_path() == expected_dir);
                assert(std::string_view(args.elf) == "SLES_500.78");
                assert(std::string_view(args.disc) == "disc.bin");
                return 22;
            },
            opts);
        fs::current_path(saved_cwd);
        assert(rc == 22);
        assert(read_str(expected_dir / "SLES_500.78") == "eu");
        assert_no_staging_leftovers(xdg / "dutyfree2000");
    }

    // 3) Valid CHD placed in XDG_DATA_HOME/dutyfree2000 (alongside an invalid .bin) auto-extracts
    // and boots.
    {
        fs::path xdg = root / "case-auto-xdg";
        fs::path data_root = xdg / "dutyfree2000";
        fs::create_directories(data_root);
        std::ofstream(data_root / "00-not-a-disc.bin") << "decoy";
        fs::copy_file(chd_path, data_root / "TimeSplitters.chd");
        static fs::path expected_dir;
        expected_dir = data_root / "packs" / "us-2.0";

        StandaloneOptions opts{};
        opts.exe_dir = empty_exe;
        opts.xdg_data_home = xdg.string();
        opts.xdg_data_dirs = empty_sys.string();
        opts.disc_env = "";
        opts.no_dialog = true;

        int rc = standalone_launch(
            prog,
            [](const dfs::Launch &args) {
                assert(fs::current_path() == expected_dir);
                assert(std::string_view(args.elf) == "SLUS_200.90");
                assert(std::string_view(args.disc) == "disc.bin");
                return 33;
            },
            opts);
        fs::current_path(saved_cwd);
        assert(rc == 33);
        assert(read_str(expected_dir / "SLUS_200.90") == "us-2.0");
        assert(fs::is_regular_file(data_root / "TimeSplitters.chd"));
        assert_no_staging_leftovers(data_root);
    }

    // 4) Full Shimmy wizard first-run setup extracts CHD into XDG_DATA_HOME/dutyfree2000/us-2.0
    // without binary copy and boots.
    {
        fs::path xdg = root / "case-wizard";
        fs::create_directories(xdg);
        EnvGuard guard_xdg("XDG_DATA_HOME");
        guard_xdg.set(xdg.string());

        static fs::path wizard_chd;
        static fs::path expected_root;
        wizard_chd = chd_path;
        expected_root = xdg / "dutyfree2000";

        StandaloneOptions opts{};
        opts.exe_dir = empty_exe;
        opts.xdg_data_home = xdg.string();
        opts.xdg_data_dirs = empty_sys.string();
        opts.disc_env = "";
        opts.has_display = true;
        opts.gui_runner = [](const ShimmyGameDescriptor *desc) -> int {
            ShimmyWizardState state{};
            shimmy_wizard_init(&state, desc);
            assert(fs::path(state.install_dir) == expected_root);
            assert(shimmy_wizard_set_media(&state, wizard_chd.c_str()));
            assert(std::string_view(state.edition_key) == "us-2.0");
            assert(shimmy_wizard_go_next(&state));
            assert(shimmy_wizard_parse_run(&state, nullptr, nullptr));
            assert(shimmy_wizard_go_next(&state));
            bool ok = shimmy_wizard_execute_install(&state, nullptr, nullptr);
            assert(ok && state.install_succeeded);
            assert(shimmy_wizard_launch_installed_game(&state));
            shimmy_wizard_destroy(&state);
            return 0;
        };

        int rc = standalone_launch(
            prog,
            [](const dfs::Launch &args) {
                assert(fs::current_path() == expected_root / "packs" / "us-2.0");
                assert(std::string_view(args.elf) == "SLUS_200.90");
                assert(std::string_view(args.disc) == "disc.bin");
                return 44;
            },
            opts);
        fs::current_path(saved_cwd);
        assert(rc == 44);
        assert(read_str(expected_root / "packs" / "us-2.0" / "SLUS_200.90") == "us-2.0");
        assert(fs::is_regular_file(expected_root / "install-manifest.json"));
        assert(!fs::exists(expected_root / "dutyfree2000"));
        assert(!fs::exists(expected_root / "packs" / "us-2.0" / "dutyfree2000"));
    }

    // 5) portable.txt beside the binary makes the executable folder the root. A disc dropped there
    // extracts beside the binary and the per-user data folder stays untouched.
    {
        fs::path xdg = root / "case-portable-xdg";
        fs::path exe = root / "case-portable-exe";
        fs::create_directories(xdg);
        fs::create_directories(exe);
        std::ofstream(exe / "portable.txt") << "portable\n";
        fs::copy_file(iso_path, exe / "TimeSplitters.iso");
        static fs::path expected_dir;
        expected_dir = exe / "packs" / "eu";

        StandaloneOptions opts{};
        opts.exe_dir = exe;
        opts.xdg_data_home = xdg.string();
        opts.xdg_data_dirs = empty_sys.string();
        opts.disc_env = "";
        opts.no_dialog = true;

        int rc = standalone_launch(
            prog,
            [](const dfs::Launch &args) {
                assert(fs::current_path() == expected_dir);
                assert(std::string_view(args.elf) == "SLES_500.78");
                return 55;
            },
            opts);
        fs::current_path(saved_cwd);
        assert(rc == 55);
        assert(read_str(expected_dir / "SLES_500.78") == "eu");
        assert(fs::is_regular_file(exe / "TimeSplitters.iso"));
        assert(!fs::exists(xdg / "dutyfree2000"));
        assert_no_staging_leftovers(exe);
    }

    // 6) A first run wizard in a portable folder runs in place: the target is the folder holding
    // portable.txt and the wizard skips the install options. A closed window exits 0.
    {
        fs::path xdg = root / "case-portable-wizard-xdg";
        fs::path exe = root / "case-portable-wizard-exe";
        fs::create_directories(xdg);
        fs::create_directories(exe);
        std::ofstream(exe / "portable.txt") << "portable\n";
        static fs::path wizard_exe;
        wizard_exe = exe;

        StandaloneOptions opts{};
        opts.exe_dir = exe;
        opts.xdg_data_home = xdg.string();
        opts.xdg_data_dirs = empty_sys.string();
        opts.disc_env = "";
        opts.has_display = true;
        opts.gui_runner = [](const ShimmyGameDescriptor *desc) -> int {
            assert(fs::path(desc->first_run_dir) == wizard_exe);
            ShimmyWizardState state{};
            shimmy_wizard_init(&state, desc);
            assert(state.in_place && state.portable_mode);
            assert(fs::path(state.install_dir) == wizard_exe);
            shimmy_wizard_destroy(&state);
            return 0;
        };
        int rc = standalone_launch(prog, [](const dfs::Launch &) { return 66; }, opts);
        assert(rc == 0);
        assert(!fs::exists(xdg / "dutyfree2000"));
    }

    // 7) The disc runners of the harness tests: the disc is extracted once into a shared read only
    // data folder, and the game boots it from XDG_DATA_DIRS. No disc or pack reaches the run
    // folder.
    {
        const auto extract = [&](const fs::path &pack) {
            installer::extract(iso_path, pack, {}, "eu");
        };
        const fs::path data = dfs::test::shared_disc_data(root / "case-shared-data", "eu",
                                                          DF_PACK_SCHEMA_VERSION, extract);
        static fs::path expected_dir;
        expected_dir = data / "dutyfree2000" / "packs" / "eu";
        const dfs::test::RunDir run(root / "case-shared-runs", "disc");

        StandaloneOptions opts{};
        opts.exe_dir = empty_exe;
        opts.xdg_data_home = (run.path() / "xdg").string();
        opts.xdg_data_dirs = data.string();
        opts.disc_env = "";
        opts.no_dialog = true;

        int rc = standalone_launch(
            prog,
            [](const dfs::Launch &args) {
                assert(fs::current_path() == expected_dir);
                assert(std::string_view(args.elf) == "SLES_500.78");
                return 77;
            },
            opts);
        fs::current_path(saved_cwd);
        assert(rc == 77);
        assert(!dfs::test::holds_disc_data(run.path()));
        run.pass();
        dfs::test::set_read_only(data, false);
    }

    fs::remove_all(root);
    return 0;
}
