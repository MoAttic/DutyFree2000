// SPDX-License-Identifier: GPL-3.0-or-later
// The open files of the two mouse cursors in an editable pack: a mesh as OBJ and its textures as
// PNG. They are written on the player's machine from the player's disc and are never part of a
// release or a repository.
#pragma once
#include <array>
#include <filesystem>
#include <string>
#include <vector>

namespace df::level {

/** The files of one cursor, as pack paths. */
struct CursorFiles {
    const char *model;
    std::array<const char *, 2> textures; /**< The second is null for a cursor with one texture. */
};
inline constexpr CursorFiles kCrystalFiles{"models/cursor_crystal.obj",
                                           {"textures/cursor_crystal.png", nullptr}};
inline constexpr CursorFiles kBrickFiles{
    "models/cursor_brick.obj",
    {"textures/cursor_brick_clay.png", "textures/cursor_brick_hollow.png"}};

/** Every file that a pack must hold for its cursors. */
inline std::vector<std::string> cursor_files() {
    std::vector<std::string> out;
    for (const CursorFiles &files : {kCrystalFiles, kBrickFiles}) {
        out.emplace_back(files.model);
        for (const char *texture : files.textures) {
            if (texture != nullptr) {
                out.emplace_back(texture);
            }
        }
    }
    return out;
}

/**
 * Writes the cursor files that a pack lacks, from its open models and from the textures of the disc
 * under root/PAK. A file that is there stays as it is, so an edit of the player is kept. Returns
 * why a cursor has no files. A failed write throws std::ios_base::failure.
 */
std::vector<std::string> export_cursors(const std::filesystem::path &root);

} // namespace df::level
