// SPDX-License-Identifier: GPL-3.0-or-later
#include "install.h"
#include "disc.h"
#include "qcommon/com_pack.h"
#include "uninstall.h"

#ifdef DF_GUI_INSTALLER
#include "assets.inc"
#include <shimmy/paths.h>
#endif

namespace installer {

#ifndef DF_EXTRACTOR_ONLY
void write_runtime(const fs::path &binary, const char *first, const char *last) {
    auto game = output(binary);
    game.write(first, static_cast<std::streamsize>(reinterpret_cast<std::uintptr_t>(last) -
                                                   reinterpret_cast<std::uintptr_t>(first)));
    game.close();
    std::ofstream(binary.parent_path() / "version.txt") << DF_INSTALLER_VERSION << '\n';
}
#endif

/** Copies a disc image that needs no expansion, reporting the share copied. */
static void copy_image(const fs::path &source, const fs::path &image, const Progress &progress) {
    require(fs::is_regular_file(source));
    auto bytes = fs::file_size(source);
    std::ifstream in(source, std::ios::binary);
    in.exceptions(std::ios::badbit | std::ios::failbit);
    auto out = output(image);
    std::vector<char> block(size_t{1024} * 1024);
    for (uint64_t pos = 0; pos < bytes;) {
        auto n = std::min<uint64_t>(block.size(), bytes - pos);
        in.read(block.data(), static_cast<std::streamsize>(n));
        out.write(block.data(), static_cast<std::streamsize>(n));
        pos += n;
        if (progress) {
            progress(int(60 * pos / bytes), "Copying disc image");
        }
    }
    out.close();
}

std::string extract(const fs::path &source, const fs::path &stage, const Progress &progress,
                    const std::string &expected) {
    auto image = stage / "disc.bin";
    int percent = -1;
    auto update = [&](uint64_t done, uint64_t total) {
        int value = int(60 * done / total);
        if (progress && value != percent) {
            percent = value;
            progress(value, "Extracting CHD data");
        }
    };
    if (!chd::Image(source).expand(image, update)) {
        copy_image(source, image, progress);
    }
    auto version = Disc(image).extract(
        stage, [&](const std::string &, unsigned, unsigned, uint64_t done, uint64_t total) {
            if (progress) {
                progress(60 + int(28 * done / total), "Extracting game files");
            }
        });
    if (!expected.empty() && expected != version) {
        throw std::runtime_error("Disc edition changed. Restart setup with the selected disc.");
    }
    std::string digest;
    for (const auto &known : versions) {
        if (version == known.key) {
            digest = known.digest;
        }
    }
    dfs::write_pack(stage, version, digest);
    return version;
}

#ifndef DF_EXTRACTOR_ONLY
/** Throws when an edition folder holds anything that is not a user file. */
static void require_only_saves(const fs::path &destination) {
    for (const auto &entry : fs::directory_iterator(destination)) {
        auto name = entry.path().filename();
        if (std::find(std::begin(installer::saves), std::end(installer::saves), name) ==
            std::end(installer::saves)) {
            throw std::runtime_error("This version already exists. Move its folder to reinstall.");
        }
    }
}

/** Moves an existing edition folder aside and returns where it went, or nothing when none exists.
 */
static fs::path set_aside(const fs::path &root, const fs::path &destination,
                          const std::string &version, bool replace_existing) {
    if (!fs::exists(destination)) {
        return {};
    }
    if (!installer::directory(destination)) {
        throw std::runtime_error("Invalid edition folder. Choose another location.");
    }
    const bool installed = fs::is_regular_file(destination / "version.json") ||
                           fs::is_regular_file(destination / "dutyfree2000") ||
                           fs::is_regular_file(destination / "dutyfree2000.exe");
    if (!replace_existing || !installed) {
        require_only_saves(destination);
    }
    auto backup = root / (".previous-" + version);
    if (fs::exists(backup)) {
        throw std::runtime_error("Previous edition folder exists. Move it before retrying.");
    }
    fs::rename(destination, backup);
    return backup;
}

/** Restores user files left by an earlier uninstall on reinstall. */
static void restore_saves(const fs::path &backup, const fs::path &stage) {
    for (auto name : installer::saves) {
        if (fs::exists(backup / name)) {
            fs::copy(backup / name, stage / name,
                     fs::copy_options::recursive | fs::copy_options::copy_symlinks);
        }
    }
}

std::string install(const fs::path &source, const fs::path &root, bool replace_existing,
                    const Progress &progress, const std::string &expected) {
    fs::create_directories(root);
    auto stage = root / ".extracting";
    if (!fs::create_directory(stage)) {
        throw std::runtime_error(
            "Setup directory busy. Close setup and clear .extracting before retrying.");
    }
    fs::path backup;
    fs::path destination;
    try {
        auto version = extract(source, stage, progress, expected);
        if (progress) {
            progress(89, "Installing DutyFree2000");
        }
        destination = root / version;
        backup = set_aside(root, destination, version, replace_existing);
        install_runtime(stage, destination);
        if (!backup.empty()) {
            restore_saves(backup, stage);
        }
        fs::rename(stage, destination);
        if (!backup.empty()) {
            std::error_code ignored;
            fs::remove_all(backup, ignored);
        }
        return version;
    } catch (...) {
        std::error_code ignored;
        if (!backup.empty() && !fs::exists(destination) && fs::exists(backup)) {
            fs::rename(backup, destination, ignored);
        }
        fs::remove_all(stage, ignored);
        throw;
    }
}
#endif

std::string validate_disc(const fs::path &path) {
    if (path.empty()) {
        throw std::runtime_error("No disc selected. Browse for a TimeSplitters disc image.");
    }
    auto ext = path.extension().string();
    for (auto &c : ext) {
        if (c >= 'A' && c <= 'Z') {
            c += 'a' - 'A';
        }
    }
    require((ext == ".iso" || ext == ".bin" || ext == ".chd") && fs::is_regular_file(path));
    try {
        chd::Image image(path);
        return image.prepare() ? Disc(image).identify().version.key
                               : Disc(path).identify().version.key;
    } catch (const std::ios_base::failure &) {
        throw std::runtime_error("Cannot read disc image. Choose a complete and readable file.");
    }
}

#ifdef DF_GUI_INSTALLER
void write_bundled_files(const fs::path &root) {
#ifdef _WIN32
    auto path = root / "Uninstall.exe";
#else
    auto path = root / "uninstall-dutyfree2000";
#endif
    char self[SHIMMY_PATHS_MAX]{};
    if (!shimmy_paths_binary_path(self, sizeof self)) {
        throw std::runtime_error("Cannot locate setup.");
    }
    fs::copy_file(self, path, fs::copy_options::overwrite_existing);
    std::ofstream(root / "version.txt") << DF_INSTALLER_VERSION << '\n';
    auto r = output(root / "README.txt");
    r.write(reinterpret_cast<const char *>(kReadmeBytes), sizeof kReadmeBytes);
    r.close();
    auto l = output(root / "LICENSE");
    l.write(reinterpret_cast<const char *>(kLicenseBytes), sizeof kLicenseBytes);
    l.close();
    auto n = output(root / "THIRD_PARTY.txt");
    n.write(reinterpret_cast<const char *>(kNoticeBytes), sizeof kNoticeBytes);
    n.close();
}
#endif

} // namespace installer
