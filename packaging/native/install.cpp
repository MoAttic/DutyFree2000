// SPDX-License-Identifier: GPL-3.0-or-later
#include "install.h"
#include "disc.h"
#include "level/cursor_files.h"
#include "level/level_export.h"
#include "level/music_ogg.h"
#include "level/open_export.h"
#include "level/open_pack.h"
#include "qcommon/com_pack.h"
#include "ui_strings.h"
#include <array>
#include <iostream>
#include <memory>

namespace installer {

/** The disk space that the setup needs: the v2.00 pack measured 1156 MiB with an ISO of 597 MiB,
 *  which it no longer has, and its two hours of music take about 200 MiB as Ogg files. Raise it
 * when a release makes extract write more. */
static constexpr uint64_t kPackBytes = uint64_t{1156 - 597 + 200} * 1024 * 1024;

/** Refuses, before anything is written, a disk that cannot hold a pack. */
static void require_space(const fs::path &stage) {
    const uint64_t available = df::host::free_space(stage);
    if (available < kPackBytes) {
        throw std::runtime_error("Not enough free disk space to extract the game. Required: " +
                                 std::to_string(kPackBytes) +
                                 " bytes. Available: " + std::to_string(available) +
                                 " bytes. Free some space and try again.");
    }
}

/** The part of the whole extraction that the packs of the disc take. */
static constexpr float kPackShare = 0.44f;
/** The steps that build files from them, and the part of the whole that is done when each starts.
 */
static constexpr uint32_t kBuildSteps = 3;
static constexpr std::array<float, kBuildSteps> kBuildStarts = {kPackShare, 0.88f, 0.94f};
/** Where the music starts in the first of them, which ends with it. */
static constexpr float kMusicStart = 0.56f;
static constexpr uint64_t kMiB = uint64_t{1024} * 1024;

/** The whole mebibytes that hold a number of bytes. */
static uint32_t mebibytes(uint64_t bytes) {
    return static_cast<uint32_t>((bytes + kMiB - 1) / kMiB);
}

/** Reports one of the steps that build files from the packs. */
static void report_build(const Progress &progress, const char *what, uint32_t step) {
    if (progress) {
        progress({what, step, kBuildSteps, kBuildStarts.at(step - 1)});
    }
}

Extracted extract(const fs::path &source, const fs::path &stage, const Progress &progress,
                  const std::string &expected) {
    DiscImage image(source);
    require_space(stage);
    Extracted made;
    const auto version =
        image.disc.extract(stage, [&](const std::string &pack, unsigned at, unsigned size,
                                      uint64_t done, uint64_t total) {
            made.bytes = total;
            if (progress) {
                const float part = static_cast<float>(done) / static_cast<float>(total);
                progress({"PAK/" + pack, mebibytes(at), mebibytes(size), kPackShare * part});
            }
        });
    if (!expected.empty() && expected != version) {
        throw std::runtime_error("Disc edition changed. Restart setup with the selected disc.");
    }
    std::string digest, program;
    for (const auto &known : versions) {
        if (version == known.key) {
            digest = known.digest;
            program = known.boot;
        }
    }
    dfs::write_pack(
        stage, version, digest, [](const fs::path &dir) { df::host::make_dirs(dir); },
        [](const fs::path &file) { return df::host::create(file); });
    write_ui_strings(stage, version, program);
    report_build(progress, "textures, models and sounds", 1);
    df::level::DiscMusic music = disc_music(source);
    music.done = [&progress, all = music.tracks.size()](const std::string &track, size_t done) {
        if (progress) {
            const float part = static_cast<float>(done) / static_cast<float>(all);
            progress({"MUSIC/" + track, static_cast<uint32_t>(done), static_cast<uint32_t>(all),
                      kMusicStart + (kBuildStarts[1] - kMusicStart) * part});
        }
    };
    const auto open = df::level::export_open_files(stage, music);
    made.assets = open.converted;
    for (const auto &reason : open.refused) {
        std::cerr << "DutyFree2000: not converted: " << reason << '\n';
    }
    // The game builds these packs from the open files, so the edition keeps no copy of them.
    for (const auto &pack : df::level::kOpenPacks) {
        df::host::remove_all(stage / "PAK" / ("asset-" + std::string(pack.name)));
    }
    report_build(progress, "lighting data", 2);
    // Nothing reads the lighting data to play, so a level that is refused does not stop the setup.
    for (const auto &reason : df::level::export_lighting(stage).refused) {
        std::cerr << "DutyFree2000: no lighting data for " << reason << '\n';
    }
    report_build(progress, "mouse cursors", 3);
    // The launch refuses a pack without these and says so.
    for (const auto &reason : df::level::export_cursors(stage)) {
        std::cerr << "DutyFree2000: no mouse cursor from " << reason << '\n';
    }
    made.version = version;
    return made;
}

void extract_packs(const fs::path &image, const fs::path &folder) {
    DiscImage(image).disc.extract(
        folder, [](const std::string &, unsigned, unsigned, uint64_t, uint64_t) {});
}

df::level::DiscMusic disc_music(const fs::path &image) {
    auto source = std::make_shared<DiscImage>(image);
    const Directory files = source->disc.identify().music;
    df::level::DiscMusic music;
    for (const auto &[name, entry] : files) {
        music.tracks.push_back(name);
    }
    music.read = [source, files](const std::string &track) {
        const Entry entry = files.at(track);
        const std::string bytes = source->disc.range(entry, 0, entry.size);
        return std::vector<uint8_t>(bytes.begin(), bytes.end());
    };
    return music;
}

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
    require((ext == ".iso" || ext == ".bin" || ext == ".chd") && df::host::is_file(path));
    try {
        return DiscImage(path).disc.identify().version.key;
    } catch (const std::ios_base::failure &) {
        throw std::runtime_error("Cannot read disc image. Choose a complete and readable file.");
    }
}

} // namespace installer
