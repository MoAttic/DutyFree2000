// SPDX-License-Identifier: GPL-3.0-or-later
// Writes the light scene of every level of an extracted disc, in the binary and the JSON form, as
// levels/levelN.light_scene.bin and .json, and the textures of its surfaces as
// levels/levelN.albedo.bin (level_texture.h), with the light painted on its vertices as
// levels/levelN.painted_light.bin (level_light.h). They are built on the player's machine from the
// open files and are never part of a release or a repository.
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace df::level {

/** The levels that were written and why each other level, or a whole pack, was refused. */
struct ExportReport {
    uint32_t levels = 0;
    std::vector<std::string> refused;
};

/**
 * Builds the light scenes and albedo files from the open levels and textures under root. First it
 * removes every lighting file of an earlier export, with the bakes made from it. A level that does
 * not decode, or names a texture that is not there or that does not decode, gets no file and is
 * named in the report. A failed read, write or removal throws std::ios_base::failure, and the
 * folder then does not count as current.
 */
ExportReport export_lighting(const std::filesystem::path &root);

/** Tells whether the lighting data of a data folder is a whole export of this program. */
bool lighting_is_current(const std::filesystem::path &root);

} // namespace df::level
