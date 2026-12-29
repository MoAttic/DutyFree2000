// SPDX-License-Identifier: GPL-3.0-or-later
// The meshes of a disc file with geometry, each number named by its place in the file. An object
// file has the parts of one model. A level has the parts of every room, the floors, walls and glass
// panes of the rooms and the portals between them. A tile of the map maker is a small level.
#pragma once
#include "kept_bytes.h"
#include "ob_model.h"
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace df::level {

/** The texture of a mesh that has none. */
inline constexpr int32_t kNoSlot = -1;

/** Vertices that follow one another and share a texture. */
struct Piece {
    int32_t slot = kNoSlot; /**< The entry of the texture list. */
    uint32_t first = 0;     /**< The first of its vertices in the mesh. */
    uint32_t vertices = 0;
    std::vector<ObTriangle> triangles; /**< The corners count from the first vertex of the mesh. */
};

/** One mesh of a disc file, with the places of all its numbers. */
struct Mesh {
    std::string name;
    std::string group; /**< The room it belongs to, or empty. */
    bool blend = false;
    uint32_t vertices = 0;
    std::vector<Stream> streams; /**< The places come first. */
    std::vector<Piece> pieces;
    /** The strips that draw it. A mesh without them keeps its triangles, and only its corners may
     *  move. */
    std::optional<ObSet> strips{};
    uint32_t room = 0;               /**< The record of its room, or 0. */
    std::vector<uint32_t> portals{}; /**< The records of the portals it shows. */
};

/** A texture that lies in the file itself. */
struct Embedded {
    int32_t slot = 0;
    Range range;
};

/** The whole file. */
struct Shapes {
    std::vector<Mesh> meshes;
    std::vector<int32_t> textures; /**< The number of each texture, or its place when embedded. */
    std::vector<Embedded> embedded;
};

/** Reads the meshes of an object file. It never looks at the numbers of a stream. Throws
 *  std::runtime_error for a record outside the file. */
Shapes model_shapes(std::span<const uint8_t> file);
/** Reads the meshes of a level or of a tile in the same way. */
Shapes level_shapes(std::span<const uint8_t> file);
/** Tells a tile from an object file. */
bool holds_level(std::span<const uint8_t> file);

/** Widens a room so that it holds these places, three words each. */
void widen_room(std::vector<uint8_t> &file, uint32_t room, std::span<const uint32_t> places);
/** Gives a portal the normal of its corners, on the side where it was. */
void turn_portal(std::vector<uint8_t> &file, uint32_t portal);

} // namespace df::level
