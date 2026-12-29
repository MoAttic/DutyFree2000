// SPDX-License-Identifier: GPL-3.0-or-later
#include "cursor_models.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>
#include <utility>

namespace df::level {
namespace {
/** The most parts and triangles a model of the disc is taken with. */
constexpr uint32_t kMaxParts = 256;
constexpr size_t kMaxTriangles = 16384;
/** The console vertex colors are of 128 for full. */
constexpr float kFullTint = 128.0f;
/** Corners that agree to one part in this many of a unit are one. */
constexpr float kWeld = 1000.0f;
/** A triangle whose doubled area is below this only turns a strip. */
constexpr float kNoArea = 1e-9f;

/** Where an object file names the header of its model. */
constexpr uint32_t kHeaderOffset = 4;

/** A coordinate the host can draw. The console has no infinity, so a few hold its largest one. */
float finite(float value) {
    return std::isfinite(value) ? value : 0.0f;
}

/** Reads one vertex. */
ModelCorner read_corner(std::span<const uint8_t> file, const ObGeometry &from, uint64_t vertex) {
    ModelCorner out;
    out.place =
        ob_record<std::array<float, kModelAxes>>(file, from.places + vertex * kObPlaceBytes);
    std::transform(out.place.begin(), out.place.end(), out.place.begin(), finite);
    out.uv = ob_record<std::array<float, 2>>(file, from.coords + vertex * kObCoordBytes);
    out.uv = {finite(out.uv[0]), 1.0f - finite(out.uv[1])};
    out.tint.fill(1.0f);
    if (from.tints != 0) {
        const auto color =
            ob_record<std::array<uint8_t, kObTintBytes>>(file, from.tints + vertex * kObTintBytes);
        for (size_t c = 0; c < out.tint.size(); ++c) {
            out.tint[c] = std::min(static_cast<float>(color[c]) / kFullTint, 1.0f);
        }
    }
    return out;
}

/** Adds the triangles of one chunk that cover anything. */
void add_chunk(std::span<const uint8_t> file, const ObSet &set, const ObChunk &chunk,
               std::vector<ModelTriangle> &out) {
    visit_triangles(file, set.from, chunk, [&](const ObTriangle &corners) {
        ModelTriangle made;
        made.part = set.part;
        for (size_t c = 0; c < corners.size(); ++c) {
            made.corners[c] =
                read_corner(file, set.from, uint64_t{chunk.first_vertex} + corners[c]);
        }
        if (has_area(made)) {
            out.push_back(made);
        }
        if (out.size() > kMaxTriangles) {
            throw std::runtime_error("A cursor model holds too many triangles");
        }
    });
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
    const auto header = ob_record<uint32_t>(file, kHeaderOffset);
    if (ob_record<uint32_t>(file, header) > kMaxParts) {
        throw std::runtime_error("A cursor model holds too many parts");
    }
    std::vector<ModelTriangle> out;
    for (const ObSet &set : read_sets(file, header)) {
        for (const ObChunk &chunk : set.chunks) {
            add_chunk(file, set, chunk, out);
        }
    }
    return out;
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
