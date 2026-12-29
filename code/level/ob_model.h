// SPDX-License-Identifier: GPL-3.0-or-later
// The records of a model of the disc, as an object file and each room of a level hold them. The
// layouts are those of the TimeSplitters decompilation: ObModel, ObPart, ObGeometry and ObVifChunk.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <span>
#include <stdexcept>
#include <vector>

namespace df::level {

/** The corners of a triangle. */
inline constexpr size_t kTriangleCorners = 3;

/** The geometry record of a part: the offsets of its streams, where 0 is none. */
struct ObGeometry {
    uint32_t packets, places, coords, tints, binds, normals;
};
/** One run of strips that share a texture. A format below zero ends the list. */
struct ObChunk {
    int32_t texture;
    uint32_t first_packet, packets, first_vertex, vertices;
    int32_t format;
};

/** The bytes of a part, of the header of a strip and of an entry of the texture list. */
inline constexpr uint32_t kObPartBytes = 80, kObPacketBytes = 16, kObTextureBytes = 16;
/** The bytes that each vertex has in the streams. A normal has those of a place, and a matrix
 *  number those of a color. A texture coordinate has four numbers, of which the first two count. */
inline constexpr uint32_t kObPlaceBytes = 12, kObCoordBytes = 16, kObTintBytes = 4;
/** Where a part keeps the offsets of its chunk lists and its geometry records. */
inline constexpr uint32_t kObPartChunks = 8, kObPartGeometry = 20;
/** The two geometry sets of a part. The second is drawn blended. */
inline constexpr uint32_t kObGeometrySets = 2;
/** The first word of a strip: its corners, whether it is the last one and how it first winds. */
inline constexpr uint32_t kObStripCount = 0x7fffu, kObStripEnd = 0x8000u, kObStripFlip = 0x10000u;

/** Reads a record at an offset. Throws std::runtime_error when it lies outside the file. */
template <class T> T ob_record(std::span<const uint8_t> file, uint64_t at) {
    T out;
    if (at > file.size() || sizeof out > file.size() - at) {
        throw std::runtime_error("A model of the disc holds a record past its end");
    }
    std::memcpy(&out, file.data() + at, sizeof out);
    return out;
}

/** One geometry set of a part that has a list of chunks. */
struct ObSet {
    uint32_t part = 0;   /**< The number of the part, counted from zero. */
    uint32_t set = 0;    /**< 0, or 1 for the blended one. */
    uint32_t record = 0; /**< Where the part lies in the file. */
    uint32_t list = 0;   /**< Where the list of chunks lies. */
    ObGeometry from{};
    std::vector<ObChunk> chunks;
};
/** The geometry sets of the model whose header lies at an offset, in the order of the parts.
 *  Throws std::runtime_error for a record outside the file. */
std::vector<ObSet> read_sets(std::span<const uint8_t> file, uint32_t header);

/** The corners of a triangle, each a vertex counted from the first one of the chunk. */
using ObTriangle = std::array<uint32_t, kTriangleCorners>;
/** Gives every triangle of the strips of a chunk, wound as the game winds it. Returns the vertices
 *  that the strips use. */
uint32_t visit_triangles(std::span<const uint8_t> file, const ObGeometry &from,
                         const ObChunk &chunk, const std::function<void(const ObTriangle &)> &each);

} // namespace df::level
