// SPDX-License-Identifier: GPL-3.0-or-later
#include "intake.h"
#include "install.h"
#include "sys/sys_report.h"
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

/** The folder inside an edition that a repair extracts into. */
constexpr const char *kRepairFolder = ".repair";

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

/**
 * Copies into the new edition all that the installed one holds and the new one lacks: saves,
 * settings, mods, the files of other releases and whatever the player put there, disc images too.
 */
void carry_additions(const fs::path &from, const fs::path &into) {
    if (!df::host::is_dir(from)) {
        return;
    }
    for (const auto &entry : df::host::list(from)) {
        const fs::path target = into / entry.filename();
        if (!df::host::exists(target)) {
            df::host::copy_tree(entry, target);
        } else if (df::host::is_dir(entry) && df::host::is_dir(target)) {
            carry_additions(entry, target);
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
    if (request.display && !begin_screen(disc, edition, nullptr)) {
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
        carry_additions(folders.target, folders.stage);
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
        result.disc = disc;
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

/** Tells whether a file is a disc image of an edition. An empty edition takes any supported one. */
bool is_disc(const fs::path &path, const std::string &edition) {
    try {
        const std::string found = installer::validate_disc(path);
        return edition.empty() || found == edition;
    } catch (const std::exception &) {
        return false;
    }
}

/** The first disc image of an edition directly inside a folder, in name order. */
std::optional<fs::path> first_disc_in(const fs::path &folder, const std::string &edition) {
    if (!df::host::is_dir(folder)) {
        return std::nullopt;
    }
    auto entries = df::host::list(folder);
    std::sort(entries.begin(), entries.end());
    for (const auto &entry : entries) {
        if (!entry.filename().string().starts_with('.') && df::host::is_file(entry) &&
            is_disc(entry, edition)) {
            return entry;
        }
    }
    return std::nullopt;
}

/** Searches the data folder and then the other folders for a disc image. */
std::optional<fs::path> scan(const Request &request, const std::string &edition) {
    if (auto found = first_disc_in(request.root, edition)) {
        return found;
    }
    for (const auto &folder : request.scan_dirs) {
        if (auto found = first_disc_in(folder, edition)) {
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
        // A phone has no other place to say why no disc could be picked.
        show_error(e.what());
        return {Status::NoMedia, {}, e.what(), {}};
    }
    return {Status::Cancelled, {}, {}, {}};
}

/** Moves every file of a staged tree over the installed one that is missing or not sound. */
void restore(const fs::path &staged, const fs::path &folder, const fs::path &below,
             const Sound &sound) {
    const fs::path folder_of_stage = below.empty() ? staged : staged / below;
    for (const auto &entry : df::host::list(folder_of_stage)) {
        const fs::path path = below / entry.filename();
        if (df::host::is_dir(entry)) {
            df::host::make_dirs(folder / path);
            restore(staged, folder, path, sound);
        } else if (!df::host::is_file(folder / path)) {
            df::host::rename(entry, folder / path);
        } else if (!sound(path)) {
            df::host::copy_file(entry, folder / path);
        }
    }
}

/** Extracts a disc beside the files of an edition and restores the lost ones from it. */
void extract_lost(const Request &request, const fs::path &disc, const fs::path &folder,
                  const Sound &sound, const Failure &lost) {
    const std::string edition = installer::validate_disc(disc);
    if (request.display && !begin_screen(disc, edition, &lost)) {
        throw CancelledByPlayer{};
    }
    const auto started = std::chrono::steady_clock::now();
    const fs::path stage = folder / kRepairFolder;
    df::host::remove_all(stage);
    df::host::make_dirs(stage);
    installer::Extracted made;
    try {
        made = installer::extract(
            disc, stage,
            [&](const installer::Report &report) {
                if (request.display && !show_progress(report)) {
                    throw CancelledByPlayer{};
                }
            },
            edition);
        restore(stage, folder, {}, sound);
    } catch (...) {
        df::host::remove_all(stage);
        throw;
    }
    df::host::remove_all(stage);
    const std::chrono::duration<double> spent = std::chrono::steady_clock::now() - started;
    if (request.display && !finish_screen(made, spent.count())) {
        throw CancelledByPlayer{};
    }
}
} // namespace

/** The named disc, the remembered one or a scanned one of an edition, without asking. */
std::optional<fs::path> find_disc(const Request &request, const std::string &edition) {
    for (const auto &named : {request.disc, request.remembered}) {
        if (!named.empty() && is_disc(named, edition)) {
            return named;
        }
    }
    if (request.root.empty()) {
        return std::nullopt;
    }
    return scan(request, edition);
}

/** Reads a disc again for the lost files of an installed edition. */
Result repair(const Request &request, const fs::path &disc, const fs::path &folder,
              const Sound &sound, const Failure &lost) {
    Result result;
    try {
        extract_lost(request, disc, folder, sound, lost);
        result = {Status::Extracted, folder, {}, disc};
    } catch (const CancelledByPlayer &) {
        result.status = Status::Cancelled;
    } catch (const std::exception &e) {
        result.status = Status::Failed;
        result.error = e.what();
    }
    if (request.display) {
        close_progress();
    }
    return result;
}

/** The lines that tell what a failed pack lacks. */
std::vector<std::string> describe(const Failure &failure) {
    const MoTechPackResult &result = failure.result;
    std::string fault;
    if (result.whole) {
        fault = result.status == MOTECH_ERR_NOT_FOUND ? "pack missing" : "pack corrupt";
    } else {
        fault = std::to_string(result.missing) + " files missing, " +
                std::to_string(result.corrupt) + " files corrupt";
    }
    std::vector<std::string> lines{"Failed " + failure.pack + ": " + fault};
    for (size_t i = 0; i < result.item_count; ++i) {
        lines.emplace_back(result.items[i]);
    }
    if (failure.essential && !result.rom_found) {
        lines.emplace_back("No disc found: TimeSplitters disc image");
    }
    return lines;
}

/** Extracts the named disc, else the first disc found, else the disc the player picks. */
Result run(const Request &request) {
    if (request.root.empty()) {
        return {};
    }
    try {
        if (!request.disc.empty()) {
            return extract_disc(request, request.disc);
        }
        if (const auto found = scan(request, {})) {
            const Result result = extract_disc(request, *found);
            if (result.status != Status::Failed || !request.pick_after_failure) {
                return result;
            }
        }
    } catch (const std::exception &e) {
        return {Status::Failed, {}, e.what(), {}};
    }
    return request.display ? ask(request) : Result{};
}

} // namespace dfs::intake
