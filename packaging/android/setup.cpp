// SPDX-License-Identifier: GPL-3.0-or-later
#include "../native/disc.h"
#include "df_ui_extract.h"
#include <shimmy/android_jni.h>

namespace fs = std::filesystem;
namespace {
using installer::word;

std::vector<uint32_t> game_icon(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    in.exceptions(std::ios::badbit | std::ios::failbit);
    auto read = [&](size_t offset, size_t length) {
        std::vector<uint8_t> bytes(length);
        in.seekg(offset);
        in.read(reinterpret_cast<char *>(bytes.data()), length);
        return bytes;
    };
    // Synthetic test discs have a placeholder instead of a P4CK archive.
    if (fs::file_size(path) < 4 || std::memcmp(read(0, 4).data(), "P4CK", 4)) return {};
    auto textures = df::extract_pack_textures(read, fs::file_size(path));
    for (auto name : {"textures/misc/bag_spaceways.qpm", "textures/misc/bag_icon.qpm"}) {
        for (auto &[key, bytes] : textures) {
            if (key != name) continue;
            auto data = reinterpret_cast<const char *>(bytes.data());
            unsigned w = word(data), h = word(data + 4), colors = word(data + 12);
            std::vector<uint32_t> pixels(2 + w * h);
            pixels[0] = w;
            pixels[1] = h;
            for (unsigned i = 0; i < w * h; ++i) {
                auto index = colors ? bytes[16 + 4 * colors + i] : i;
                auto p = bytes.data() + 16 + index * 4;
                pixels[i + 2] = (unsigned(p[3]) << 24) | (p[0] << 16) | (p[1] << 8) | p[2];
            }
            return pixels;
        }
    }
    return {};
}
// Shimmy asks for the icon on the same worker immediately after extraction.
thread_local std::vector<uint32_t> icon_pixels;

int validate(const char *path, ShimmyAndroidValidation *out) {
    try {
        chd::Image image(path);
        auto disc = image.prepare() ? installer::Disc(image).identify() : installer::Disc(path).identify();
        std::snprintf(out->edition_key, sizeof out->edition_key, "%s", disc.version.key);
        std::snprintf(out->edition_label, sizeof out->edition_label, "%s", disc.version.name);
        return 1;
    } catch (const std::exception &e) {
        std::snprintf(out->error, sizeof out->error, "%s", e.what());
        return 0;
    }
}

int extract(ShimmyAndroidExtractJob *job) {
    try {
        icon_pixels.clear();
        if (job->media_count != 1) throw std::runtime_error("Select one disc image.");
        fs::path source(job->media_paths[0]);
        auto stage = fs::path(job->stage_dir) / "edition";
        fs::create_directory(stage);
        auto image = stage / "disc.bin";
        if (!chd::Image(source).expand(image)) fs::copy_file(source, image);
        auto version = installer::Disc(image).extract(stage, [&](const std::string &name, unsigned,
                                                                unsigned, uint64_t done, uint64_t total) {
            if (!shimmy_android_progress(job->progress, total ? int(100 * done / total) : 0, name.c_str()))
                throw std::runtime_error("Extraction cancelled.");
        });
        if (!job->expected_edition || version != job->expected_edition)
            throw std::runtime_error("Disc edition changed. Select the disc again.");
        icon_pixels = game_icon(stage / "PAK" / "asset-MISC.PAK");
        // The game reads PAK sectors from disc.bin.
        fs::remove_all(stage / "PAK");
        return 1;
    } catch (const std::exception &e) {
        std::snprintf(job->error, sizeof job->error, "%s", e.what());
        return 0;
    }
}

int icon(ShimmyAndroidIcon *out) {
    if (icon_pixels.empty()) return 0;
    auto bytes = (icon_pixels.size() - 2) * sizeof(uint32_t);
    out->argb = static_cast<uint32_t *>(std::malloc(bytes));
    if (!out->argb) return 0;
    out->width = int(icon_pixels[0]);
    out->height = int(icon_pixels[1]);
    std::memcpy(out->argb, icon_pixels.data() + 2, bytes);
    icon_pixels.clear();
    return 1;
}
} // namespace

SHIMMY_ANDROID_EXTRACTOR(validate, extract, icon)
