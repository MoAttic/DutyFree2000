// SPDX-License-Identifier: GPL-3.0-or-later
#include "intake.h"
#include "install.h"
#include "sys/sys_report.h"
#include "uninstall.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <exception>
#include <stdexcept>

namespace dfs::intake {
namespace {
namespace fs = std::filesystem;

/** Thrown when the player closes the progress window. */
struct CancelledByPlayer : std::exception {};

/** The folder of the data folder that holds the editions. */
constexpr const char *kPacksFolder = "packs";

/** The folders of one edition: the installed one, the one being built and the one set aside. */
struct EditionFolders {
    fs::path target, stage, previous;

    EditionFolders(const fs::path &root, const std::string &edition)
        : target(root / kPacksFolder / edition), stage(root / kPacksFolder / (edition + ".stage")),
          previous(root / kPacksFolder / (edition + ".previous")) {}
};

/** Clears what an interrupted intake left. A folder set aside with nothing in its place returns. */
void recover(const EditionFolders &folders) {
    if (df::host::exists(folders.previous) && !df::host::exists(folders.target)) {
        df::host::rename(folders.previous, folders.target);
    }
    df::host::remove_all(folders.previous);
    df::host::remove_all(folders.stage);
    if (df::host::exists(folders.target) && !df::host::is_dir(folders.target)) {
        throw std::runtime_error("Invalid edition folder. Move " + folders.target.string() + ".");
    }
}

/** Copies the saves and settings of the installed edition into the new one. */
void carry_saves(const EditionFolders &folders) {
    for (const char *name : installer::saves) {
        if (df::host::exists(folders.target / name)) {
            df::host::copy_tree(folders.target / name, folders.stage / name);
        }
    }
}

/** Puts the new edition folder in place. The installed one returns when that fails. */
void swap_in(const EditionFolders &folders) {
    if (df::host::exists(folders.target)) {
        df::host::rename(folders.target, folders.previous);
    }
    try {
        df::host::rename(folders.stage, folders.target);
    } catch (const std::exception &) {
        df::host::rename_back(folders.previous, folders.target);
        throw;
    }
    df::host::remove_all(folders.previous);
}

/** Extracts a disc image beside the installed edition and then swaps it in. */
fs::path publish(const Request &request, const fs::path &disc) {
    const std::string edition = installer::validate_disc(disc);
    const EditionFolders folders(request.root, edition);
    recover(folders);
    if (request.display && !begin_screen(disc, edition)) {
        throw CancelledByPlayer{};
    }
    const auto started = std::chrono::steady_clock::now();
    installer::Extracted made;
    df::host::make_dirs(folders.stage);
    try {
        dfs_write_text(stderr, "DutyFree2000: extracting %s into %s...\n",
                       disc.filename().string().c_str(), folders.target.string().c_str());
        made = installer::extract(
            disc, folders.stage,
            [&](const installer::Report &report) {
                if (request.display && !show_progress(report)) {
                    throw CancelledByPlayer{};
                }
            },
            edition);
        carry_saves(folders);
        swap_in(folders);
    } catch (...) {
        df::host::remove_all(folders.stage);
        throw;
    }
    // The new edition is in place, so a player who closes the screen here keeps it.
    const std::chrono::duration<double> spent = std::chrono::steady_clock::now() - started;
    if (request.display && !finish_screen(made, spent.count())) {
        throw CancelledByPlayer{};
    }
    return folders.target;
}

/** Publishes a disc image and reports how that ended. */
Result extract_disc(const Request &request, const fs::path &disc) {
    Result result;
    try {
        result.folder = publish(request, disc);
        result.status = Status::Extracted;
    } catch (const CancelledByPlayer &) {
        result.status = Status::Cancelled;
    } catch (const std::exception &e) {
        result.status = Status::Failed;
        result.error = e.what();
    }
    if (request.display) {
        close_progress();
        if (result.status == Status::Failed) {
            show_error(result.error);
        }
    }
    return result;
}

/** Tells whether a file is a disc image of a supported edition. */
bool is_disc(const fs::path &path) {
    try {
        installer::validate_disc(path);
        return true;
    } catch (const std::exception &) {
        return false;
    }
}

/** The first disc image directly inside a folder, in name order. */
std::optional<fs::path> first_disc_in(const fs::path &folder) {
    if (!df::host::is_dir(folder)) {
        return std::nullopt;
    }
    auto entries = df::host::list(folder);
    std::sort(entries.begin(), entries.end());
    for (const auto &entry : entries) {
        if (!entry.filename().string().starts_with('.') && df::host::is_file(entry) &&
            is_disc(entry)) {
            return entry;
        }
    }
    return std::nullopt;
}

/** Searches the data folder and then the other folders for a disc image. */
std::optional<fs::path> scan(const Request &request) {
    if (auto found = first_disc_in(request.root)) {
        return found;
    }
    for (const auto &folder : request.scan_dirs) {
        if (auto found = first_disc_in(folder)) {
            return found;
        }
    }
    return std::nullopt;
}

/** Asks the player until they pick a supported disc image or cancel. */
Result ask(const Request &request) {
    try {
        while (const auto picked = pick_disc()) {
            try {
                installer::validate_disc(*picked);
            } catch (const std::exception &e) {
                show_error(e.what());
                continue;
            }
            return extract_disc(request, *picked);
        }
    } catch (const std::exception &e) {
        return {Status::NoMedia, {}, e.what()};
    }
    return {Status::Cancelled, {}, {}};
}
} // namespace

/** Extracts the named disc, else the first disc found, else the disc the player picks. */
Result run(const Request &request) {
    if (request.root.empty()) {
        return {};
    }
    try {
        if (!request.disc.empty()) {
            return extract_disc(request, request.disc);
        }
        if (const auto found = scan(request)) {
            return extract_disc(request, *found);
        }
    } catch (const std::exception &e) {
        return {Status::Failed, {}, e.what()};
    }
    return request.display ? ask(request) : Result{};
}

} // namespace dfs::intake
