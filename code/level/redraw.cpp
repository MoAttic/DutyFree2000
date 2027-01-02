// SPDX-License-Identifier: GPL-3.0-or-later
#include "redraw.h"
#include "bytes.h"
#include "strips.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_set>

namespace df::level {
namespace {
/** The strips and the vertices of one chunk that fit into the memory of the vector unit, by the
 *  format of the chunk. They follow from the ucode_load tables of the decompilation. */
struct Limit {
    uint32_t strips, vertices;
};
constexpr uint32_t kPlainStrips = 24;
constexpr uint32_t kPlainVertices = 64;
constexpr uint32_t kLitVertices = 48;
constexpr uint32_t kBoundStrips = 16;
constexpr uint32_t kBoundVertices = 48;
constexpr uint32_t kLitBoundStrips = 32;
constexpr uint32_t kLitBoundVertices = 36;
constexpr std::array kLimits{
    Limit{kPlainStrips, kPlainVertices},       Limit{kBoundStrips, kBoundVertices},
    Limit{kPlainStrips, kPlainVertices},       Limit{kPlainStrips, kLitVertices},
    Limit{kLitBoundStrips, kLitBoundVertices}, Limit{kPlainStrips, kLitVertices}};
/** The game sends the vertices of a chunk in groups of four, from an address of 16 bytes. */
constexpr uint32_t kGroup = 4, kAlign = 16;
constexpr uint32_t kWord = sizeof(uint32_t);
/** The words of the header of a strip. */
constexpr size_t kPacketWords = kObPacketBytes / kWord;

/** The next multiple of a number. */
constexpr uint64_t rounded(uint64_t value, uint64_t to) {
    return (value + to - 1) / to * to;
}

/** Where a geometry record names a stream. */
uint32_t field_of(Meaning meaning) {
    switch (meaning) {
    case Meaning::place:
        return offsetof(ObGeometry, places);
    case Meaning::coord:
        return offsetof(ObGeometry, coords);
    case Meaning::color:
        return offsetof(ObGeometry, tints);
    case Meaning::bind:
        return offsetof(ObGeometry, binds);
    case Meaning::normal:
        return offsetof(ObGeometry, normals);
    case Meaning::turn:
    case Meaning::bare_coord:
        break;
    }
    throw std::runtime_error("A part with strips has a stream that no part has");
}

/** The start of a stream. */
uint32_t start_of(const ObGeometry &geometry, Meaning meaning) {
    uint32_t out = 0;
    const auto bytes = std::as_bytes(std::span(&geometry, 1));
    std::memcpy(&out, bytes.subspan(field_of(meaning), sizeof out).data(), sizeof out);
    return out;
}

/** Bytes that go into the file, and the place of the word that names them. */
struct Block {
    std::vector<uint8_t> bytes;
    uint32_t named_at = 0;
};

/** The bytes of a file that may be written. */
class Space {
  public:
    explicit Space(size_t size) : old_(size), other_(size) {}

    /** Marks the bytes of a set, which are free when the set is drawn anew. */
    void add(const ObSet &set, const std::vector<Stream> &streams, bool redrawn) {
        std::vector<bool> &mask = redrawn ? old_ : other_;
        mark(mask, set.list, (set.chunks.size() + 1) * sizeof(ObChunk));
        for (size_t i = 0; i < set.chunks.size(); ++i) {
            const ObChunk &chunk = set.chunks[i];
            mark(mask, set.from.packets + uint64_t{chunk.first_packet} * kObPacketBytes,
                 uint64_t{chunk.packets} * kObPacketBytes);
            const uint32_t vertices = held_vertices(set, i);
            for (const Stream &stream : streams) {
                const uint64_t bytes = words_of(stream.meaning) * kWord;
                mark(mask, start_of(set.from, stream.meaning) + chunk.first_vertex * bytes,
                     vertices * bytes);
            }
        }
    }
    /** Marks bytes that must stay. */
    void keep(uint64_t at, uint64_t size) {
        mark(other_, at, size);
    }
    /** Clears the free bytes, with the few up to the next address when no word names those. */
    void clear(std::vector<uint8_t> &file) {
        std::unordered_set<uint32_t> named;
        for (size_t at = 0; at + kWord <= file.size(); at += kWord) {
            named.insert(ob_record<uint32_t>(file, at));
        }
        for (size_t i = 0; i < old_.size(); ++i) {
            const bool gap = i % kAlign != 0 && !old_[i] && old_[i - 1];
            if (gap && !named.contains(static_cast<uint32_t>(i / kWord * kWord))) {
                old_[i] = true;
            }
        }
        for (size_t i = 0; i < old_.size(); ++i) {
            old_[i] = old_[i] && !other_[i];
            file[i] = old_[i] ? 0 : file[i];
        }
        find_runs();
    }
    /** Takes the start of the smallest free run that holds this many bytes. */
    std::optional<uint32_t> take(size_t size) {
        Range *best = nullptr;
        for (Range &run : runs_) {
            const bool smaller = best == nullptr || run.size < best->size;
            if (run.size >= size && smaller) {
                best = &run;
            }
        }
        if (best == nullptr) {
            return std::nullopt;
        }
        const uint32_t at = best->at;
        const auto used =
            static_cast<uint32_t>(std::min<uint64_t>(rounded(size, kAlign), best->size));
        best->at += used;
        best->size -= used;
        return at;
    }
    /** The count of free bytes. */
    size_t left() const {
        size_t out = 0;
        for (const Range &run : runs_) {
            out += run.size;
        }
        return out;
    }

  private:
    /** The vertices of a chunk with the unused ones before the next chunk. */
    static uint32_t held_vertices(const ObSet &set, size_t index) {
        const ObChunk &chunk = set.chunks[index];
        const uint64_t end = uint64_t{chunk.first_vertex} + chunk.vertices;
        const bool last = index + 1 == set.chunks.size();
        const bool follows = !last && set.chunks[index + 1].first_vertex == rounded(end, kGroup);
        return follows ? static_cast<uint32_t>(rounded(end, kGroup)) - chunk.first_vertex
                       : chunk.vertices;
    }
    /** Finds the free runs. Each starts at an address the game can send from. */
    void find_runs() {
        for (size_t at = 0; at < old_.size(); at += kAlign) {
            size_t end = at;
            while (end < old_.size() && old_[end]) {
                ++end;
            }
            if (end > at) {
                runs_.push_back({static_cast<uint32_t>(at), static_cast<uint32_t>(end - at)});
            }
            at = end / kAlign * kAlign;
        }
    }
    /** Marks bytes. What lies past the end was refused when the file was read. */
    static void mark(std::vector<bool> &mask, uint64_t at, uint64_t size) {
        for (uint64_t i = at; i < std::min<uint64_t>(at + size, mask.size()); ++i) {
            mask[static_cast<size_t>(i)] = true;
        }
    }

    std::vector<bool> old_, other_;
    std::vector<Range> runs_;
};

/** A chunk that is being filled. */
struct Filling {
    int32_t slot = kNoSlot;
    ObChunk like{};                /**< The old chunk whose format it takes. */
    std::vector<uint32_t> heads;   /**< The first word of each strip. */
    std::vector<uint32_t> corners; /**< The vertices of the strips. */
};

/** The strips of a part. Only a mesh with strips is drawn anew. */
const ObSet &set_of(const Redrawn &part) {
    if (!part.mesh->strips) {
        throw std::logic_error("A part without strips cannot be drawn anew");
    }
    return *part.mesh->strips;
}

/** Builds the bytes of one part. */
class Builder {
  public:
    Builder(std::span<const uint8_t> file, const Redrawn &part)
        : file_(file), part_(part), set_(set_of(part)) {
        std::map<int32_t, std::vector<ObTriangle>> by_slot;
        for (const auto &[slot, t] : part.triangles) {
            by_slot[slot].push_back({welded(t[0]), welded(t[1]), welded(t[2])});
        }
        for (const auto &[slot, triangles] : by_slot) {
            fill(slot, triangles);
        }
    }
    /** The blocks of the part, or none when it draws nothing any more. */
    std::vector<Block> blocks() const {
        std::vector<Block> out;
        if (chunks_.empty()) {
            return out;
        }
        const uint32_t geometry =
            set_.record + kObPartGeometry + set_.set * static_cast<uint32_t>(sizeof(ObGeometry));
        out.push_back({list(), set_.record + kObPartChunks + set_.set * kWord});
        Block packets{{}, geometry};
        for (const Filling &chunk : chunks_) {
            add_packets(packets.bytes, chunk);
        }
        out.push_back(std::move(packets));
        for (size_t s = 0; s < part_.words.size(); ++s) {
            Block stream{{}, geometry + field_of(part_.mesh->streams[s].meaning)};
            for (const Filling &chunk : chunks_) {
                add_vertices(stream.bytes, s, chunk);
            }
            out.push_back(std::move(stream));
        }
        return out;
    }

  private:
    /** The list of the chunks. Each names its first strip and its first vertex. */
    std::vector<uint8_t> list() const {
        std::vector<uint8_t> out;
        uint32_t packets = 0, vertices = 0;
        for (const Filling &chunk : chunks_) {
            const auto strips = static_cast<uint32_t>(chunk.heads.size());
            const auto corners = static_cast<uint32_t>(chunk.corners.size());
            add_record(out, {chunk.slot, packets, strips, vertices, corners, chunk.like.format});
            packets += strips;
            vertices += static_cast<uint32_t>(rounded(corners, kGroup));
        }
        add_record(out, {kNoSlot, 0, 0, 0, 0, -1});
        return out;
    }
    /** The words of a vertex in one stream. */
    std::span<const uint32_t> words(size_t stream, uint32_t vertex) const {
        const size_t step = words_of(part_.mesh->streams[stream].meaning);
        return std::span<const uint32_t>(part_.words[stream]).subspan(vertex * step, step);
    }
    /** The first vertex with the same words. */
    uint32_t welded(uint32_t vertex) {
        std::vector<uint32_t> all;
        for (size_t s = 0; s < part_.words.size(); ++s) {
            const auto held = words(s, vertex);
            all.insert(all.end(), held.begin(), held.end());
        }
        return known_.try_emplace(std::move(all), vertex).first->second;
    }
    /** Adds the triangles of a texture to chunks. */
    void fill(int32_t slot, const std::vector<ObTriangle> &triangles) {
        const auto same = std::ranges::find(set_.chunks, slot, &ObChunk::texture);
        const ObChunk &like = same == set_.chunks.end() ? set_.chunks.front() : *same;
        if (static_cast<size_t>(like.format) >= kLimits.size()) {
            throw std::runtime_error(part_.mesh->name + " has a format that is not known");
        }
        const Limit most = kLimits[static_cast<size_t>(like.format)];
        for (const Strip &strip : strips_of(triangles, most.vertices)) {
            const auto fits = [&](const Filling &chunk) {
                const bool holds = chunk.corners.size() + strip.corners.size() <= most.vertices;
                return chunk.slot == slot && holds && chunk.heads.size() < most.strips;
            };
            auto at = std::ranges::find_if(chunks_, fits);
            if (at == chunks_.end()) {
                chunks_.push_back({slot, like, {}, {}});
                at = chunks_.end() - 1;
            }
            at->heads.push_back(static_cast<uint32_t>(strip.corners.size()) |
                                (strip.flip ? kObStripFlip : 0u));
            at->corners.insert(at->corners.end(), strip.corners.begin(), strip.corners.end());
        }
    }
    /** Adds the record of a chunk. */
    static void add_record(std::vector<uint8_t> &out, const ObChunk &chunk) {
        out.resize(out.size() + sizeof chunk);
        std::memcpy(out.data() + out.size() - sizeof chunk, &chunk, sizeof chunk);
    }
    /** Adds the headers of the strips, which are like the first one of the old chunk. */
    void add_packets(std::vector<uint8_t> &out, const Filling &chunk) const {
        const auto like = ob_record<std::array<uint32_t, kPacketWords>>(
            file_, set_.from.packets + uint64_t{chunk.like.first_packet} * kObPacketBytes);
        const uint32_t rest = like[0] & ~(kObStripCount | kObStripEnd | kObStripFlip);
        for (size_t i = 0; i < chunk.heads.size(); ++i) {
            const uint32_t end = i + 1 == chunk.heads.size() ? kObStripEnd : 0u;
            append(out, chunk.heads[i] | end | rest);
            for (size_t word = 1; word < like.size(); ++word) {
                append(out, like[word]);
            }
        }
    }
    /** Adds the vertices of a chunk to the bytes of a stream. The gap of a group that is not full
     *  goes before the next chunk, so none follows the last one. What the game reads past that one
     *  it does not draw. */
    void add_vertices(std::vector<uint8_t> &out, size_t stream, const Filling &chunk) const {
        const size_t bytes = words_of(part_.mesh->streams[stream].meaning) * kWord;
        out.resize(memory_size(rounded(out.size() / bytes, kGroup) * bytes));
        for (const uint32_t vertex : chunk.corners) {
            for (const uint32_t word : words(stream, vertex)) {
                append(out, word);
            }
        }
    }

    std::span<const uint8_t> file_;
    const Redrawn &part_;
    const ObSet &set_;
    std::map<std::vector<uint32_t>, uint32_t> known_;
    std::vector<Filling> chunks_;
};

/** Tells whether a mesh is drawn anew. */
bool is_redrawn(const std::vector<Redrawn> &parts, const Mesh &mesh) {
    return std::ranges::any_of(parts, [&](const Redrawn &part) { return part.mesh == &mesh; });
}

/** Writes a word. */
void put_word(std::vector<uint8_t> &file, uint32_t at, uint32_t word) {
    (void)ob_record<uint32_t>(file, at);
    std::memcpy(file.data() + at, &word, sizeof word);
}
} // namespace

void redraw(std::vector<uint8_t> &file, const Shapes &shapes, std::span<const Range> shown,
            const std::vector<Redrawn> &parts) {
    if (parts.empty()) {
        return;
    }
    Space space(file.size());
    for (const Range &range : shown) {
        space.keep(range.at, range.size);
    }
    for (const Mesh &mesh : shapes.meshes) {
        if (mesh.strips) {
            space.add(*mesh.strips, mesh.streams, is_redrawn(parts, mesh));
            continue;
        }
        for (const uint32_t at : mesh.streams[0].at) {
            space.keep(at, kWord);
        }
    }
    std::vector<Block> blocks;
    for (const Redrawn &part : parts) {
        const auto made = Builder(file, part).blocks();
        blocks.insert(blocks.end(), made.begin(), made.end());
    }
    space.clear(file);
    for (const Redrawn &part : parts) {
        const ObSet &set = set_of(part);
        put_word(file, set.record + kObPartChunks + set.set * kWord, 0);
    }
    std::ranges::stable_sort(blocks, std::ranges::greater{},
                             [](const Block &block) { return block.bytes.size(); });
    for (const Block &block : blocks) {
        const std::optional<uint32_t> at = space.take(block.bytes.size());
        if (!at) {
            throw std::runtime_error(
                "The changed parts do not fit into the space of the old ones: " +
                std::to_string(block.bytes.size()) + " bytes in one piece are needed and " +
                std::to_string(space.left()) + " are left in all. Use fewer triangles or seams");
        }
        std::ranges::copy(block.bytes, file.begin() + static_cast<std::ptrdiff_t>(*at));
        put_word(file, block.named_at, *at);
    }
}

} // namespace df::level
