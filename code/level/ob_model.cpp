// SPDX-License-Identifier: GPL-3.0-or-later
#include "ob_model.h"
#include <utility>

namespace df::level {
namespace {
/** The most parts of a model, chunks of a set, strips of a chunk and vertices of a chunk. */
constexpr uint32_t kMaxParts = 1024, kMaxChunks = 4096, kMaxStrips = 4096;
constexpr uint32_t kMaxVertices = 1u << 16;

/** Reads the list of chunks at an offset. */
std::vector<ObChunk> read_chunks(std::span<const uint8_t> file, uint64_t at) {
    std::vector<ObChunk> out;
    for (auto chunk = ob_record<ObChunk>(file, at); chunk.format >= 0;
         chunk = ob_record<ObChunk>(file, at)) {
        if (out.size() == kMaxChunks || chunk.vertices > kMaxVertices) {
            throw std::runtime_error("A model of the disc holds too many chunks or vertices");
        }
        out.push_back(chunk);
        at += sizeof chunk;
    }
    return out;
}
} // namespace

std::vector<ObSet> read_sets(std::span<const uint8_t> file, uint32_t header) {
    const auto parts = ob_record<uint32_t>(file, header);
    if (parts > kMaxParts || parts * kObPartBytes > header) {
        throw std::runtime_error("A model of the disc holds too many parts");
    }
    std::vector<ObSet> out;
    for (uint32_t i = 0; i < parts * kObGeometrySets; ++i) {
        ObSet next;
        next.part = i / kObGeometrySets;
        next.set = i % kObGeometrySets;
        next.record = header - (parts - next.part) * kObPartBytes;
        next.list = ob_record<uint32_t>(file, uint64_t{next.record} + kObPartChunks +
                                                  next.set * sizeof(uint32_t));
        if (next.list == 0) {
            continue;
        }
        next.from = ob_record<ObGeometry>(file, uint64_t{next.record} + kObPartGeometry +
                                                    next.set * sizeof(ObGeometry));
        next.chunks = read_chunks(file, next.list);
        out.push_back(std::move(next));
    }
    return out;
}

uint32_t visit_triangles(std::span<const uint8_t> file, const ObGeometry &from,
                         const ObChunk &chunk,
                         const std::function<void(const ObTriangle &)> &each) {
    if (chunk.packets > kMaxStrips) {
        throw std::runtime_error("A model of the disc holds too many strips");
    }
    uint32_t vertex = 0;
    for (uint32_t strip = 0; strip < chunk.packets; ++strip) {
        const auto head = ob_record<uint32_t>(
            file, from.packets + (uint64_t{chunk.first_packet} + strip) * kObPacketBytes);
        const uint32_t count = head & kObStripCount;
        uint32_t flip = (head & kObStripFlip) != 0 ? 1 : 0;
        if (vertex + count > kMaxVertices) {
            throw std::runtime_error("A model of the disc holds too long strips");
        }
        for (uint32_t i = 0; i + 2 < count; ++i, flip ^= 1u) {
            each({vertex + i, vertex + i + 1 + flip, vertex + i + 2 - flip});
        }
        vertex += count;
        if ((head & kObStripEnd) != 0) {
            break;
        }
    }
    return vertex;
}

} // namespace df::level
