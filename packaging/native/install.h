// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace df::level {
struct DiscMusic;
}

namespace installer {
namespace fs = std::filesystem;

/** What the extraction is doing. */
enum class Activity { Unpacking, Writing };

/**
 * One report of a running extraction. Unpacking names what it unpacks and how far of how much it
 * is, Writing names the file and its rate in MB a second and has no count.
 */
struct Report {
    Activity activity = Activity::Unpacking;
    std::string file;
    uint32_t done = 0, total = 0;
    double rate = 0;
    /** The part of the whole extraction that is done, 0 to 1. */
    float fraction = 0;
};
using Progress = std::function<void(const Report &)>;

/** What a finished extraction made. */
struct Extracted {
    std::string version;
    /** The files of the disc that became open files. */
    uint32_t assets = 0;
    /** The bytes of the packs of the disc. */
    uint64_t bytes = 0;
};

Extracted extract(const fs::path &source, const fs::path &stage, const Progress &progress,
                  const std::string &expected);
/** Writes the packs of an ISO or a raw BIN into a folder as the disc has them. */
void extract_packs(const fs::path &image, const fs::path &folder);
/** The music tracks of an ISO or a raw BIN, which is read while they are. Throws
 *  std::runtime_error when the image is no disc of an edition. */
df::level::DiscMusic disc_music(const fs::path &image);
std::string validate_disc(const fs::path &path);
void install_runtime(const fs::path &root);
void write_runtime(const fs::path &binary, const char *first, const char *last);
void write_bundled_files(const fs::path &root);

inline std::unique_ptr<std::ostream> output(const fs::path &path) {
    return df::host::create(path);
}

} // namespace installer
