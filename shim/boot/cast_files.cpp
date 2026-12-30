// SPDX-License-Identifier: GPL-3.0-or-later
#include "boot/cast_files.h"
#include "level/png.h"
#include "level/texture_png.h"
#include <algorithm>
#include <bit>
#include <cstdio>
#include <set>
#include <span>
#include <stdexcept>
#include <utility>

namespace dfs::cast {
namespace {
using df::level::BodyMesh;
using df::level::BodyTexture;
using df::png::Picture;

/** The sides that a texture of a character may have. The game loads each side as a power of two. */
constexpr uint32_t kLeastSide = 8, kMostSide = 256;
/** The bytes of a pixel. */
constexpr size_t kPixelBytes = 4;
/** The digits that a file name has for a row and for a texture. */
constexpr int kRowDigits = 2, kTextureDigits = 4;

/** A number in the two digits or four that a file name has. */
std::string digits(uint32_t number, int width) {
    std::string out = std::to_string(number);
    out.insert(0, static_cast<size_t>(std::max<int>(0, width - static_cast<int>(out.size()))), '0');
    return out;
}

/** The name of a model file. The files count from 1 and the rows from 0. */
std::string model_name(const char *folder, uint32_t row) {
    return folder + digits(row + 1, kRowDigits) + ".raw";
}

/** One white pixel block, the picture of a material that has a color alone. */
Picture plain(const float (&color)[MOTECH_VEC4_FLOATS]) {
    constexpr float kFull = 255.0f;
    Picture out{kLeastSide, kLeastSide, {}};
    for (size_t i = 0; i < size_t{kLeastSide} * kLeastSide; ++i) {
        for (const float channel : color) {
            out.rgba.push_back(static_cast<uint8_t>(std::clamp(channel, 0.0f, 1.0f) * kFull));
        }
    }
    return out;
}

/** Puts the mirror image of a picture beside or below it, so that a texture which repeats shows
 *  what one that mirrors would. */
Picture unfolded(const Picture &from, bool across, bool down) {
    const uint32_t wide = across ? 2 : 1;
    const uint32_t high = down ? 2 : 1;
    Picture out{from.width * wide, from.height * high, {}};
    out.rgba.resize(size_t{out.width} * out.height * kPixelBytes);
    for (uint32_t y = 0; y < out.height; ++y) {
        const uint32_t row = y < from.height ? y : out.height - 1 - y;
        for (uint32_t x = 0; x < out.width; ++x) {
            const uint32_t column = x < from.width ? x : out.width - 1 - x;
            const auto pixel =
                from.rgba.begin() +
                static_cast<std::ptrdiff_t>((size_t{row} * from.width + column) * kPixelBytes);
            std::copy_n(pixel, kPixelBytes,
                        out.rgba.begin() +
                            static_cast<std::ptrdiff_t>((size_t{y} * out.width + x) * kPixelBytes));
        }
    }
    return out;
}

/** The picture of a material, as large as the game takes one. */
Picture picture_of(const CastMember &member, const MoTechModelMaterial &material) {
    Picture picture;
    if (material.picture[0] == 0) {
        picture = plain(material.color);
    } else {
        const std::string &file = member.files.at(material.picture);
        const auto *bytes = reinterpret_cast<const uint8_t *>(file.data());
        picture = df::png::decode({bytes, file.size()});
        picture.hidden.clear();
    }
    const bool across = material.wrap_u == MOTECH_WRAP_MIRROR,
               down = material.wrap_v == MOTECH_WRAP_MIRROR;
    if (across || down) {
        picture = unfolded(picture, across, down);
    }
    for (const uint32_t side : {picture.width, picture.height}) {
        if (!std::has_single_bit(side) || side < kLeastSide || side > kMostSide) {
            throw std::runtime_error(std::string(material.picture) + ": a side of " +
                                     std::to_string(side) +
                                     " pixels, and the game takes 8, 16, 32, 64, 128 or 256");
        }
    }
    return picture;
}

/** The pages of the memory for textures that one model has, their sides in bytes and the palettes
 *  that share one. Every texture has a byte for each pixel and a palette. */
constexpr size_t kModelPages = 16, kPalettesInPage = 8;
constexpr uint32_t kPageWide = 128, kPageHigh = 64;

/** The pages that a picture takes. */
size_t pages_of(const Picture &picture) {
    return size_t{std::max(picture.width / kPageWide, 1u)} *
           std::max(picture.height / kPageHigh, 1u);
}

/** A picture of half the size, each pixel the mean of the four that it stands for. */
Picture halved(const Picture &from) {
    Picture out{from.width / 2, from.height / 2, {}};
    for (uint32_t y = 0; y < out.height; ++y) {
        for (uint32_t x = 0; x < out.width; ++x) {
            const size_t first = (size_t{2} * y * from.width + size_t{2} * x) * kPixelBytes;
            const size_t below = first + size_t{from.width} * kPixelBytes;
            for (size_t c = 0; c < kPixelBytes; ++c) {
                const uint32_t sum = uint32_t{from.rgba[first + c]} +
                                     from.rgba[first + kPixelBytes + c] + from.rgba[below + c] +
                                     from.rgba[below + kPixelBytes + c];
                out.rgba.push_back(static_cast<uint8_t>((sum + 2) / kPixelBytes));
            }
        }
    }
    return out;
}

/** Halves the picture places of every corner whose picture was unfolded. */
void unfold_places(BodyMesh &mesh, const MoTechModel &model) {
    std::set<uint32_t> done;
    for (const auto &[corners, slot] : mesh.triangles) {
        const MoTechModelMaterial &material = model.materials[slot];
        for (const uint32_t corner : corners) {
            if (!done.insert(corner).second) {
                continue;
            }
            mesh.corners[corner].u /= material.wrap_u == MOTECH_WRAP_MIRROR ? 2 : 1;
            mesh.corners[corner].v /= material.wrap_v == MOTECH_WRAP_MIRROR ? 2 : 1;
        }
    }
}

/** Counts the slots anew, so that only the materials a triangle has get a texture. */
std::vector<size_t> pack_slots(BodyMesh &mesh) {
    std::vector<size_t> used;
    for (auto &[corners, slot] : mesh.triangles) {
        const auto material = static_cast<size_t>(slot);
        const auto at = std::ranges::find(used, material);
        slot = static_cast<int32_t>(at - used.begin());
        if (at == used.end()) {
            used.push_back(material);
        }
    }
    return used;
}
} // namespace

void fit_pictures(std::vector<Picture> &pictures) {
    const size_t palettes = (pictures.size() + kPalettesInPage - 1) / kPalettesInPage;
    for (;;) {
        size_t pages = palettes;
        for (const Picture &picture : pictures) {
            pages += pages_of(picture);
        }
        const auto largest = std::ranges::max_element(pictures, {}, pages_of);
        if (pages <= kModelPages || largest == pictures.end() || pages_of(*largest) == 1) {
            return;
        }
        *largest = halved(*largest);
    }
}

std::string match_model(uint32_t row) {
    return model_name("ob/chrs/chr", row);
}

std::string select_model(uint32_t row) {
    return model_name("front/data/fe_chrs/chr", row);
}

void FileMaker::add(const CastMember &member, uint32_t row) {
    BodyMesh mesh = df::level::fit_body(*member.rig, member.doll, *member.model, rest_);
    unfold_places(mesh, *member.model);
    const std::vector<size_t> materials = pack_slots(mesh);
    if (materials.size() > kLastTexture + 1 - next_texture_) {
        throw std::runtime_error("the game has no texture numbers left");
    }
    Files made;
    std::vector<BodyTexture> numbered, inside;
    std::vector<Picture> pictures;
    for (const size_t material : materials) {
        pictures.push_back(picture_of(member, member.model->materials[material]));
    }
    fit_pictures(pictures);
    uint32_t number = next_texture_;
    for (const Picture &picture : pictures) {
        std::vector<uint8_t> texture = df::level::qpm_of(picture, {true, 1});
        inside.push_back({0, texture});
        numbered.push_back({number, {}});
        made["textures/" + digits(number, kTextureDigits) + ".qpm"] = std::move(texture);
        ++number;
    }
    made[match_model(row)] = df::level::write_body(mesh, numbered);
    made[select_model(row)] = df::level::write_body(mesh, inside);
    files_.merge(made);
    next_texture_ = number;
}
} // namespace dfs::cast
