// SPDX-License-Identifier: GPL-3.0-or-later
#include "../native/disc.h"
#include <shimmy/android_jni.h>

namespace fs = std::filesystem;
namespace {

/** Copies a whole name into a fixed buffer and answers false, copying nothing, when it does not
 *  fit. */
template <size_t N> [[nodiscard]] bool copy_text(char (&out)[N], std::string_view text) {
    if (text.size() >= N) {
        return false;
    }
    out[text.copy(out, text.size())] = '\0';
    return true;
}

/** Copies a line that a person reads, and ends it in three dots when it does not fit. */
template <size_t N> void copy_message(char (&out)[N], std::string_view text) {
    constexpr std::string_view cut = "...";
    static_assert(N > cut.size());
    if (copy_text(out, text)) {
        return;
    }
    const size_t kept = text.copy(out, N - 1 - cut.size());
    out[kept + cut.copy(out + kept, cut.size())] = '\0';
}

int validate(const char *path, ShimmyAndroidValidation *out) {
    try {
        chd::Image image(path);
        auto disc =
            image.prepare() ? installer::Disc(image).identify() : installer::Disc(path).identify();
        if (!copy_text(out->edition_key, disc.version.key) ||
            !copy_text(out->edition_label, disc.version.name)) {
            throw std::runtime_error("The edition name is too long");
        }
        return 1;
    } catch (const std::exception &e) {
        copy_message(out->error, e.what());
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
        copy_message(job->error, e.what());
        return 0;
    }
}
} // namespace

SHIMMY_ANDROID_EXTRACTOR(validate, extract)
