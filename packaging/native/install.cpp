// SPDX-License-Identifier: GPL-3.0-or-later
#include "install.h"
#include "disc.h"
#include "level/cursor_files.h"
#include "level/level_export.h"
#include "level/open_export.h"
#include "qcommon/com_pack.h"
#include <iostream>

namespace installer {

/** The disk space of an extracted pack with its disc image as a plain ISO: the v2.00 pack measured
 *  1156 MiB. Raise it when a release makes extract write more. */
static constexpr uint64_t kPackBytes = uint64_t{1156} * 1024 * 1024;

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

/** Copies a disc image that needs no expansion, reporting the share copied. */
static void copy_image(const fs::path &source, const fs::path &image, const Progress &progress) {
    require(df::host::is_file(source));
    auto bytes = df::host::size(source);
    auto in = df::host::open_read(source);
    auto out = output(image);
    std::vector<char> block(size_t{1024} * 1024);
    for (uint64_t pos = 0; pos < bytes;) {
        auto n = std::min<uint64_t>(block.size(), bytes - pos);
        in->read(block.data(), static_cast<std::streamsize>(n));
        out->write(block.data(), static_cast<std::streamsize>(n));
        pos += n;
        if (progress) {
            progress(int(60 * pos / bytes), "Copying disc image");
        }
    }
    out->flush();
}

std::string extract(const fs::path &source, const fs::path &stage, const Progress &progress,
                    const std::string &expected) {
    require_space(source, stage);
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
    dfs::write_pack(
        stage, version, digest, [](const fs::path &dir) { df::host::make_dirs(dir); },
        [](const fs::path &file) { return df::host::create(file); });
    if (progress) {
        progress(88, "Converting textures and sounds");
    }
    for (const auto &reason : df::level::export_open_files(stage).refused) {
        std::cerr << "DutyFree2000: not converted: " << reason << '\n';
    }
    if (progress) {
        progress(88, "Building lighting data");
    }
    // Nothing reads the lighting data to play, so a level that is refused does not stop the setup.
    for (const auto &reason : df::level::export_lighting(stage).refused) {
        std::cerr << "DutyFree2000: no lighting data for " << reason << '\n';
    }
    // The launch refuses a pack without these and says so.
    for (const auto &reason : df::level::export_cursors(stage)) {
        std::cerr << "DutyFree2000: no mouse cursor from " << reason << '\n';
    }
    return version;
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
