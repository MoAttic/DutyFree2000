// SPDX-License-Identifier: GPL-3.0-or-later
// The record layouts are those of the TimeSplitters decompilation: ObModel, ObPart, ObGeometry and
// ObVifChunk.
#include "cursor_models.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <stdexcept>
#include <utility>

namespace df::level {
namespace {
/** The most parts, strips and triangles a model of the disc is taken with. */
constexpr uint32_t kMaxParts = 256, kMaxStrips = 4096;
constexpr size_t kMaxTriangles = 16384;
/** The two geometry sets of a part. The second is drawn blended. */
constexpr uint32_t kGeometrySets = 2;
constexpr uint32_t kStripCountMask = 0x7fffu, kStripEnd = 0x8000u, kStripFlipShift = 16;
/** The console vertex colors are of 128 for full. */
constexpr float kFullTint = 128.0f;
/** Corners that agree to one part in this many of a unit are one. */
constexpr float kWeld = 1000.0f;
/** A triangle whose doubled area is below this only turns a strip. */
constexpr float kNoArea = 1e-9f;

/** The geometry record of a part: the offsets of its streams. */
struct Geometry {
    uint32_t packets, places, coords, tints, unused, normals;
};
/** One run of strips that share a texture. A format below zero ends the list. */
struct Chunk {
    int32_t texture;
    uint32_t first_packet, packets, first_vertex, vertices;
    int32_t format;
};
/** The place of the fields of a part, the bytes of one part and of the other records. */
constexpr uint32_t kPartBytes = 80, kPartChunks = 8, kPartGeometry = 20;
constexpr uint32_t kPacketBytes = 16, kPlaceBytes = 12, kCoordBytes = 16, kTintBytes = 4;
constexpr uint32_t kHeaderOffset = 4;

/** Reads a record at an offset. Throws when it lies outside the file. */
template <class T> T record(std::span<const uint8_t> file, uint64_t at) {
    T out;
    if (at > file.size() || sizeof out > file.size() - at) {
        throw std::runtime_error("A cursor model holds a record past its end");
    }
    std::memcpy(&out, file.data() + at, sizeof out);
    return out;
}

/** A coordinate the host can draw. The console has no infinity, so a few hold its largest one. */
float finite(float value) {
    return std::isfinite(value) ? value : 0.0f;
}

/** Reads one vertex. */
ModelCorner read_corner(std::span<const uint8_t> file, const Geometry &from, uint64_t vertex) {
    ModelCorner out;
    out.place = record<std::array<float, kModelAxes>>(file, from.places + vertex * kPlaceBytes);
    std::transform(out.place.begin(), out.place.end(), out.place.begin(), finite);
    out.uv = record<std::array<float, 2>>(file, from.coords + vertex * kCoordBytes);
    out.uv = {finite(out.uv[0]), 1.0f - finite(out.uv[1])};
    out.tint.fill(1.0f);
    if (from.tints != 0) {
        const auto color =
            record<std::array<uint8_t, kTintBytes>>(file, from.tints + vertex * kTintBytes);
        for (size_t c = 0; c < out.tint.size(); ++c) {
            out.tint[c] = std::min(static_cast<float>(color[c]) / kFullTint, 1.0f);
        }
    }
    return out;
}

/** The triangles read so far and the part they are read from. */
struct Gathered {
    std::vector<ModelTriangle> triangles;
    uint32_t part = 0;
};

/** Adds the triangles of the strips of one chunk. */
void add_chunk(std::span<const uint8_t> file, const Geometry &from, const Chunk &chunk,
               Gathered &out) {
    if (chunk.packets > kMaxStrips) {
        throw std::runtime_error("A cursor model holds too many strips");
    }
    uint64_t vertex = chunk.first_vertex;
    for (uint32_t strip = 0; strip < chunk.packets; ++strip) {
        const auto head = record<uint32_t>(
            file, from.packets + (uint64_t{chunk.first_packet} + strip) * kPacketBytes);
        const uint32_t count = head & kStripCountMask;
        uint32_t flip = (head >> kStripFlipShift) & 1u;
        for (uint32_t i = 0; i + 2 < count; ++i, flip ^= 1u) {
            const ModelTriangle made{{read_corner(file, from, vertex + i),
                                      read_corner(file, from, vertex + i + 1 + flip),
                                      read_corner(file, from, vertex + i + 2 - flip)},
                                     out.part};
            if (has_area(made)) {
                out.triangles.push_back(made);
            }
        }
        if (out.triangles.size() > kMaxTriangles) {
            throw std::runtime_error("A cursor model holds too many triangles");
        }
        vertex += count;
        if ((head & kStripEnd) != 0) {
            return;
        }
    }
}

/** Adds one geometry set of the part at an offset. */
void add_set(std::span<const uint8_t> file, uint32_t part, uint32_t set, Gathered &out) {
    uint64_t at = record<uint32_t>(file, uint64_t{part} + kPartChunks + set * sizeof(uint32_t));
    if (at == 0) {
        return;
    }
    const auto from = record<Geometry>(file, part + kPartGeometry + set * sizeof(Geometry));
    for (auto chunk = record<Chunk>(file, at); chunk.format >= 0; chunk = record<Chunk>(file, at)) {
        add_chunk(file, from, chunk, out);
        at += sizeof(Chunk);
    }
}

/** A corner on the grid that welds corners. */
using Weld = std::array<int64_t, kModelAxes>;

/** The corners of a triangle on the grid. */
std::array<Weld, kTriangleCorners> welded(const ModelTriangle &t) {
    std::array<Weld, kTriangleCorners> out{};
    for (size_t c = 0; c < out.size(); ++c) {
        for (size_t axis = 0; axis < out[c].size(); ++axis) {
            out[c][axis] = std::lround(t.corners[c].place[axis] * kWeld);
        }
    }
    return out;
}

/** Sorts triangles into pieces that share no corner. */
class Pieces {
  public:
    /** Adds a triangle to the piece it touches. It joins the pieces it touches into the oldest. */
    void add(const ModelTriangle &t) {
        const auto corners = welded(t);
        size_t home = pieces_.size();
        for (const Weld &corner : corners) {
            const auto known = piece_of_.find(corner);
            home = known == piece_of_.end() ? home : std::min(home, known->second);
        }
        if (home == pieces_.size()) {
            pieces_.emplace_back();
        }
        for (const Weld &corner : corners) {
            const size_t other = piece_of_.try_emplace(corner, home).first->second;
            if (other != home) {
                join(home, other);
            }
        }
        pieces_[home].push_back(t);
    }
    /** Gives the pieces away, the one with the most triangles first. */
    std::vector<std::vector<ModelTriangle>> take() {
        std::erase_if(pieces_, [](const auto &piece) { return piece.empty(); });
        std::stable_sort(pieces_.begin(), pieces_.end(),
                         [](const auto &a, const auto &b) { return a.size() > b.size(); });
        return std::move(pieces_);
    }

  private:
    /** Moves one piece into another. */
    void join(size_t home, size_t other) {
        pieces_[home].insert(pieces_[home].end(), pieces_[other].begin(), pieces_[other].end());
        pieces_[other].clear();
        for (auto &[corner, piece] : piece_of_) {
            piece = piece == other ? home : piece;
        }
    }

    std::map<Weld, size_t> piece_of_;
    std::vector<std::vector<ModelTriangle>> pieces_;
};
} // namespace

bool has_area(const ModelTriangle &t) {
    const auto &[a, b, c] = t.corners;
    std::array<float, kModelAxes> u{}, v{};
    for (size_t i = 0; i < u.size(); ++i) {
        u[i] = b.place[i] - a.place[i];
        v[i] = c.place[i] - a.place[i];
    }
    const float x = u[1] * v[2] - u[2] * v[1], y = u[2] * v[0] - u[0] * v[2];
    const float z = u[0] * v[1] - u[1] * v[0];
    return std::hypot(x, y, z) >= kNoArea;
}

std::vector<ModelTriangle> read_model(std::span<const uint8_t> file) {
    const auto header = record<uint32_t>(file, kHeaderOffset);
    const auto parts = record<uint32_t>(file, header);
    if (parts > kMaxParts || parts * kPartBytes > header) {
        throw std::runtime_error("A cursor model holds too many parts");
    }
    Gathered out;
    for (; out.part < parts; ++out.part) {
        const uint32_t part = header - (parts - out.part) * kPartBytes;
        for (uint32_t set = 0; set < kGeometrySets; ++set) {
            add_set(file, part, set, out);
        }
    }
    return std::move(out.triangles);
}

std::vector<ModelTriangle> second_piece(const std::vector<ModelTriangle> &model, uint32_t part) {
    Pieces sorted;
    for (const ModelTriangle &t : model) {
        if (t.part == part) {
            sorted.add(t);
        }
    }
    auto pieces = sorted.take();
    if (pieces.size() < 2) {
        throw std::runtime_error("The crystals of the disc hold no single shard");
    }
    return std::move(pieces[1]);
}

} // namespace df::level
