// SPDX-License-Identifier: GPL-3.0-or-later
#include "install.h"
#include "disc.h"
#include "level/cursor_files.h"
#include "level/level_export.h"
#include "level/music_ogg.h"
#include "level/open_export.h"
#include "level/open_pack.h"
#include "qcommon/com_pack.h"
#include <array>
#include <chrono>
#include <iostream>
#include <memory>

namespace installer {

/** The disk space of an extracted pack with its disc image as a plain ISO: the v2.00 pack measured
 *  1156 MiB, and its two hours of music take about 200 MiB as Ogg files. Raise it when a release
 *  makes extract write more. */
static constexpr uint64_t kPackBytes = uint64_t{1156 + 200} * 1024 * 1024;

/** Refuses, before anything is written, a disk that cannot hold the pack of a disc image. */
static void require_space(const fs::path &source, const fs::path &stage) {
    // A raw BIN is kept as it is, so it takes its sector headers on top.
    const uint64_t required = kPackBytes + Disc(source).raw_overhead();
    const uint64_t available = df::host::free_space(stage);
    if (available < required) {
        throw std::runtime_error("Not enough free disk space to extract the game. Required: " +
                                 std::to_string(required) +
                                 " bytes. Available: " + std::to_string(available) +
                                 " bytes. Free some space and try again.");
    }
}

/** The shares of the whole extraction that the image and the packs of the disc take. */
static constexpr float kImageShare = 0.50f, kPackShare = 0.22f;
/** The steps that build files from those, and the part of the whole that is done when each starts.
 */
static constexpr uint32_t kBuildSteps = 3;
static constexpr std::array<float, kBuildSteps> kBuildStarts = {kImageShare + kPackShare, 0.94f,
                                                                0.97f};
/** Where the music starts in the first of them, which ends with it. */
static constexpr float kMusicStart = 0.78f;
static constexpr uint64_t kMiB = 1024 * 1024;

/** A file name in printable ASCII, which the line under the bar holds. */
static std::string plain_name(const fs::path &path) {
    std::string out = path.filename().string();
    for (char &c : out) {
        if (c < ' ' || c > '~') {
            c = '?';
        }
    }
    return out;
}

/** The whole mebibytes that hold a number of bytes. */
static uint32_t mebibytes(uint64_t bytes) {
    return static_cast<uint32_t>((bytes + kMiB - 1) / kMiB);
}

/** Reports one of the steps that build files from the packs. */
static void report_build(const Progress &progress, const char *what, uint32_t step) {
    if (progress) {
        progress({Activity::Unpacking, what, step, kBuildSteps, 0, kBuildStarts.at(step - 1)});
    }
}

/** Copies a disc image that needs no expansion, reporting the rate of the copy. */
static void copy_image(const fs::path &source, const fs::path &image, const Progress &progress) {
    require(df::host::is_file(source));
    auto bytes = df::host::size(source);
    auto in = df::host::open_read(source);
    auto out = output(image);
    std::vector<char> block(size_t{1024} * 1024);
    const auto started = std::chrono::steady_clock::now();
    for (uint64_t pos = 0; pos < bytes;) {
        auto n = std::min<uint64_t>(block.size(), bytes - pos);
        in->read(block.data(), static_cast<std::streamsize>(n));
        out->write(block.data(), static_cast<std::streamsize>(n));
        pos += n;
        if (progress) {
            const std::chrono::duration<double> spent = std::chrono::steady_clock::now() - started;
            const double rate =
                spent.count() > 0 ? static_cast<double>(pos) / kMiB / spent.count() : 0;
            progress({Activity::Writing, "disc.bin", 0, 0, rate,
                      kImageShare * static_cast<float>(pos) / static_cast<float>(bytes)});
        }
    }
    out->flush();
}

Extracted extract(const fs::path &source, const fs::path &stage, const Progress &progress,
                  const std::string &expected) {
    require_space(source, stage);
    auto image = stage / "disc.bin";
    const std::string name = plain_name(source);
    int percent = -1;
    auto update = [&](uint64_t done, uint64_t total) {
        const int value = int(100 * done / total);
        if (progress && value != percent) {
            percent = value;
            progress({Activity::Unpacking, name, static_cast<uint32_t>(done),
                      static_cast<uint32_t>(total), 0,
                      kImageShare * static_cast<float>(done) / static_cast<float>(total)});
        }
    };
    if (!chd::Image(source).expand(image, update)) {
        copy_image(source, image, progress);
    }
    Extracted made;
    const auto version =
        Disc(image).extract(stage, [&](const std::string &pack, unsigned at, unsigned size,
                                       uint64_t done, uint64_t total) {
            made.bytes = total;
            if (progress) {
                const float part = static_cast<float>(done) / static_cast<float>(total);
                progress({Activity::Unpacking, "PAK/" + pack, mebibytes(at), mebibytes(size), 0,
                          kImageShare + kPackShare * part});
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
    dfs::write_pack(
        stage, version, digest, [](const fs::path &dir) { df::host::make_dirs(dir); },
        [](const fs::path &file) { return df::host::create(file); });
    report_build(progress, "textures, models and sounds", 1);
    df::level::DiscMusic music = disc_music(image);
    music.done = [&progress, all = music.tracks.size()](const std::string &track, size_t done) {
        if (progress) {
            const float part = static_cast<float>(done) / static_cast<float>(all);
            progress({Activity::Unpacking, "MUSIC/" + track, static_cast<uint32_t>(done),
                      static_cast<uint32_t>(all), 0,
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
    Disc(image).extract(folder, [](const std::string &, unsigned, unsigned, uint64_t, uint64_t) {});
}

df::level::DiscMusic disc_music(const fs::path &image) {
    auto disc = std::make_shared<Disc>(image);
    const Directory files = disc->identify().music;
    df::level::DiscMusic music;
    for (const auto &[name, entry] : files) {
        music.tracks.push_back(name);
    }
    music.read = [disc, files](const std::string &track) {
        const Entry entry = files.at(track);
        const std::string bytes = disc->range(entry, 0, entry.size);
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
        chd::Image image(path);
        return image.prepare() ? Disc(image).identify().version.key
                               : Disc(path).identify().version.key;
    } catch (const std::ios_base::failure &) {
        throw std::runtime_error("Cannot read disc image. Choose a complete and readable file.");
    }
}

} // namespace installer
