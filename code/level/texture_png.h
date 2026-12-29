// SPDX-License-Identifier: GPL-3.0-or-later
// Turns the QPM textures of the disc into PNG pictures that a paint program opens, and back into
// the texture the game reads. A picture nobody changed gives the colors of the disc again, in every
// mip level. The picture shows the largest level, and its alpha is that of the GS, where 128 is
// opaque, scaled to 255.
#pragma once
#include "png.h"
#include "qpm.h"
#include <cstdint>
#include <span>
#include <vector>

namespace df::level {

/** How the game stores a texture. A paint program cannot say, so the pack keeps it. */
struct TextureKind {
    bool indexed = false; /**< Has 256 colors, else each pixel has its own. */
    uint32_t levels = 1;  /**< The mip levels. Only an indexed texture has more than 1. */
};

/** The kind of a texture. */
TextureKind kind_of(const qpm::Texture &texture);

/** The picture of a texture. */
png::Picture picture_of(const qpm::Texture &texture);

/**
 * The QPM file of a picture. A changed picture gets new mip levels and, when it is indexed and has
 * more colors than fit, the nearest of 256. Throws std::runtime_error when the picture is too small
 * for its levels or its hidden bytes are damaged.
 */
std::vector<uint8_t> qpm_of(const png::Picture &picture, TextureKind kind);

} // namespace df::level
