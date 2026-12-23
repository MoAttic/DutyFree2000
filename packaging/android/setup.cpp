// SPDX-License-Identifier: GPL-3.0-or-later
#include "../native/disc.h"
#include <shimmy/android_jni.h>

namespace fs = std::filesystem;
namespace {

int validate(const char *path, ShimmyAndroidValidation *out) {
    try {
        chd::Image image(path);
        auto disc =
            image.prepare() ? installer::Disc(image).identify() : installer::Disc(path).identify();
        (void)std::snprintf(out->edition_key, sizeof out->edition_key, "%s", disc.version.key);
        (void)std::snprintf(out->edition_label, sizeof out->edition_label, "%s", disc.version.name);
        return 1;
    } catch (const std::exception &e) {
        (void)std::snprintf(out->error, sizeof out->error, "%s", e.what());
        return 0;
    }
}

int extract(ShimmyAndroidExtractJob *job) {
    try {
        if (job->media_count != 1) {
            throw std::runtime_error("Select one disc image.");
        }
        fs::path source(job->media_paths[0]);
        // The setup publishes stage_dir as filesDir/edition, so the files go straight into it.
        fs::path stage(job->stage_dir);
        fs::create_directories(stage);
        auto image = stage / "disc.bin";
        if (!chd::Image(source).expand(image)) {
            fs::copy_file(source, image);
        }
        auto version = installer::Disc(image).extract(
            stage, [&](const std::string &name, unsigned, unsigned, uint64_t done, uint64_t total) {
                if (!shimmy_android_progress(job->progress, total ? int(100 * done / total) : 0,
                                             name.c_str())) {
                    throw std::runtime_error("Extraction cancelled.");
                }
            });
        if (!job->expected_edition || version != job->expected_edition) {
            throw std::runtime_error("Disc edition changed. Select the disc again.");
        }
        // The game reads PAK sectors from disc.bin.
        fs::remove_all(stage / "PAK");
        return 1;
    } catch (const std::exception &e) {
        (void)std::snprintf(job->error, sizeof job->error, "%s", e.what());
        return 0;
    }
}
} // namespace

SHIMMY_ANDROID_EXTRACTOR(validate, extract)
