// SPDX-License-Identifier: GPL-3.0-or-later
// How a harness test runs the real binary on a disc. The disc is extracted once into a shared read
// only data folder that the game finds through XDG_DATA_DIRS. Each run has a folder of its own for
// settings and saves, which never holds a copy of the disc or the pack.
#pragma once
#include "qcommon/com_pack.h"
#include <cstdio>
#include <filesystem>
#include <functional>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace dfs::test {
/** The folder below the scratch folder that holds the run folders. */
inline constexpr const char *kRunsFolder = "runs";
/** The folder below the scratch folder that holds the extracted discs every run shares. */
inline constexpr const char *kDiscDataFolder = "disc-data";

/** The folder DF_SCRATCH_DIR names. There is no default. Throws unless it is an absolute path. */
inline std::filesystem::path scratch_root(const char *chosen) {
    const std::filesystem::path root(chosen ? chosen : "");
    if (!root.is_absolute()) {
        throw std::runtime_error("DF_SCRATCH_DIR must be an absolute path");
    }
    return root;
}

/** A new folder with a name no other run has. */
inline std::filesystem::path unique_folder(const std::filesystem::path &parent,
                                           const std::string &name) {
    constexpr int kTries = 100;
    std::filesystem::create_directories(parent);
    std::random_device random;
    for (int i = 0; i < kTries; ++i) {
        auto path = parent / (name + "-" + std::to_string(random()));
        if (std::filesystem::create_directory(path)) {
            return path;
        }
    }
    throw std::runtime_error("No free folder in " + parent.string());
}

/** The folder of one run. A run that passes removes it. A run that fails leaves it behind. */
class RunDir {
  public:
    /** Creates the folder below the parent and prints where it is. */
    RunDir(const std::filesystem::path &parent, const std::string &name)
        : path_(unique_folder(parent, name)) {
        std::printf("run folder %s is kept unless the run passes\n", path_.string().c_str());
    }
    /** Removes the folder of a run that passed. */
    void pass() const {
        std::filesystem::remove_all(path_);
    }
    /** The path of the folder. */
    const std::filesystem::path &path() const {
        return path_;
    }

  private:
    std::filesystem::path path_;
};

/** Tells whether a folder holds a disc image, an extracted disc or a pack at any depth. */
inline bool holds_disc_data(const std::filesystem::path &folder) {
    for (const auto &entry : std::filesystem::recursive_directory_iterator(folder)) {
        const auto name = entry.path().filename();
        const auto ext = entry.path().extension();
        if (name == "disc.bin" || name == pack_manifest_name || name == "packs" || ext == ".chd" ||
            ext == ".iso") {
            return true;
        }
    }
    return false;
}

/** Takes the write permission of a tree away, or gives it back to the owner. */
inline void set_read_only(const std::filesystem::path &root, bool read_only) {
    namespace fs = std::filesystem;
    const auto bits =
        read_only ? fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write
                  : fs::perms::owner_write;
    const auto change = read_only ? fs::perm_options::remove : fs::perm_options::add;
    fs::permissions(root, bits, change);
    for (const auto &entry : fs::recursive_directory_iterator(root)) {
        fs::permissions(entry.path(), bits, change);
    }
}

/** Extracts a disc image into an existing empty pack folder. */
using ExtractDisc = std::function<void(const std::filesystem::path &pack)>;

/** Makes the staging folder of a shared data folder and moves it into place when it is whole. */
inline void publish_disc_data(const std::filesystem::path &data, const std::string &edition,
                              const ExtractDisc &extract) {
    namespace fs = std::filesystem;
    const fs::path stage = unique_folder(data.parent_path(), ".staging");
    try {
        const fs::path pack = stage / pack_game / "packs" / edition;
        fs::create_directories(pack);
        extract(pack);
        set_read_only(stage, true);
        std::error_code error;
        fs::rename(stage, data, error);
        // Another run may have published the same disc first. Its folder serves this run too.
        if (error && !fs::is_directory(data)) {
            throw fs::filesystem_error("Cannot publish the disc data", stage, data, error);
        }
    } catch (...) {
        set_read_only(stage, false);
        fs::remove_all(stage);
        throw;
    }
    if (fs::exists(stage)) {
        set_read_only(stage, false);
        fs::remove_all(stage);
    }
}

/**
 * The shared data folder of one edition at one pack schema, for XDG_DATA_DIRS. The first caller
 * extracts the disc into it and makes it read only. Throws when the folder holds no whole pack.
 */
inline std::filesystem::path shared_disc_data(const std::filesystem::path &root,
                                              const std::string &edition, int schema,
                                              const ExtractDisc &extract) {
    const auto data = root / (edition + "-schema" + std::to_string(schema));
    if (!std::filesystem::exists(data)) {
        std::filesystem::create_directories(root);
        publish_disc_data(data, edition, extract);
    }
    const auto pack = data / pack_game / "packs" / edition;
    if (check_pack(pack).state != PackState::Ready) {
        throw std::runtime_error("The shared disc data is not whole, remove it: " + data.string());
    }
    return data;
}

/** What one run of the real binary on the shared disc data needs. */
struct DiscRun {
    std::filesystem::path run;  // the run folder, which holds xdg and home
    std::filesystem::path data; // the shared read only data folder
    std::string exe;
    std::string environment; // more NAME=value words for the run
    std::string data_dirs;   // the XDG_DATA_DIRS of the host, which the graphics drivers need
    int bound_seconds = 0;   // a hung run is killed after this time
};

/** The shell command of a run. It names no disc, so the game boots the shared data. */
inline std::string disc_run_command(const DiscRun &run) {
    return "env -u DUTYFREE2000_DISC XDG_DATA_HOME=\"" + (run.run / "xdg").string() + "\" HOME=\"" +
           (run.run / "home").string() + "\" XDG_DATA_DIRS=\"" + run.data.string() + ":" +
           run.data_dirs + "\" " + run.environment + " timeout -s KILL " +
           std::to_string(run.bound_seconds) + " \"" + run.exe + "\" --no-dialog 2>&1";
}
} // namespace dfs::test
