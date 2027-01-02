// SPDX-License-Identifier: GPL-3.0-or-later
#include "png.h"
#include "redraw.h"
#include "shape_glb.h"
#include "texture_png.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

namespace df::level {
namespace {
using glb::Json;

/** The mode of a primitive that lists triangles. */
constexpr size_t kTriangles = 4;
constexpr size_t kAxes = 3;
constexpr size_t kColumn = glb::kColumnNumbers;
/** The largest vertex number a float holds exactly. */
constexpr double kMostIndex = 1u << 24;

/** The words of every vertex, stream by stream. */
using Words = std::vector<std::vector<uint32_t>>;

/** A mesh of the glb file. */
struct Given {
    Words words;
    std::vector<uint32_t> index; /**< The number that each vertex had. */
    std::vector<Textured> triangles;
};

/** The whole number of a text. */
std::optional<int32_t> number_of(const std::string &text) {
    int32_t out = 0;
    const char *const end = text.data() + text.size();
    const auto read = std::from_chars(text.data(), end, out);
    const bool whole = read.ec == std::errc{} && read.ptr == end && !text.empty();
    return whole ? std::optional(out) : std::nullopt;
}

/** The slot that a material names, or an empty text when it is none of ours. */
std::string slot_text(const Json &material) {
    const Json *const extras = glb::find(material, "extras");
    const Json *const slot = extras == nullptr ? nullptr : glb::find(*extras, "slot");
    return slot != nullptr && slot->is_string() ? slot->get<std::string>() : std::string();
}

/** The part of a matrix that turns normals: its cofactors, and the sign of its determinant. */
struct Turned {
    std::array<double, kAxes * kAxes> cofactors{};
    bool mirrored = false;

    explicit Turned(const glb::Matrix &m) {
        double determinant = 0;
        for (size_t i = 0; i < cofactors.size(); ++i) {
            const size_t column = i / kAxes, row = i % kAxes;
            const size_t c1 = (column + 1) % kAxes * kColumn, c2 = (column + 2) % kAxes * kColumn;
            const size_t r1 = (row + 1) % kAxes, r2 = (row + 2) % kAxes;
            cofactors[i] = m[c1 + r1] * m[c2 + r2] - m[c1 + r2] * m[c2 + r1];
            determinant += column == 0 ? m[row] * cofactors[i] : 0;
        }
        mirrored = determinant < 0;
    }
};

/** Moves places by the matrix of their node. */
void move_places(glb::Numbers &places, const glb::Matrix &m) {
    for (size_t i = 0; i + kAxes <= places.values.size(); i += kAxes) {
        const double x = places.values[i], y = places.values[i + 1], z = places.values[i + 2];
        const std::array<double, kColumn> from{x, y, z, 1};
        for (size_t row = 0; row < kAxes; ++row) {
            double sum = 0;
            for (size_t column = 0; column < from.size(); ++column) {
                sum += m[column * kColumn + row] * from[column];
            }
            places.values[i + row] = sum;
        }
    }
}

/** Turns normals by the matrix of their node. */
void turn_normals(glb::Numbers &normals, const Turned &by) {
    for (size_t i = 0; i + kAxes <= normals.values.size(); i += kAxes) {
        const std::array<double, kAxes> old{normals.values[i], normals.values[i + 1],
                                            normals.values[i + 2]};
        std::array<double, kAxes> out{};
        for (size_t n = 0; n < by.cofactors.size(); ++n) {
            out[n % kAxes] += by.cofactors[n] * old[n / kAxes];
        }
        const double length = std::hypot(out[0], out[1], out[2]) * (by.mirrored ? -1 : 1);
        for (size_t axis = 0; axis < kAxes; ++axis) {
            normals.values[i + axis] = length == 0 ? 0 : out[axis] / length;
        }
    }
}

/** Reads the meshes of a glb file. */
class Reader {
  public:
    explicit Reader(const glb::File &file) : file_(file) {
        for (const glb::Placed &placed : glb::placed_nodes(file)) {
            const Json &node = glb::item(file, "nodes", placed.node);
            if (!node.contains("mesh")) {
                continue;
            }
            const std::string name = glb::text_of(node, "name");
            if (!nodes_.emplace(name, placed).second) {
                throw std::runtime_error("The glb file has two meshes with the name " + name);
            }
        }
    }
    /** Takes the mesh that belongs to one of the disc. One that was deleted has no triangle. */
    Given take(const Mesh &mesh) {
        Given out;
        out.words.resize(mesh.streams.size());
        const auto at = nodes_.find(mesh.name);
        if (at == nodes_.end()) {
            return out;
        }
        const Json &node = glb::item(file_, "nodes", at->second.node);
        const Json &object = glb::item(file_, "meshes", glb::count_of(node, "mesh"));
        for (const Json &primitive : glb::member(object, "primitives")) {
            add(mesh, primitive, at->second, out);
        }
        nodes_.erase(at);
        return out;
    }
    /** Throws when a mesh is left that no part of the disc has. */
    void finish() const {
        if (!nodes_.empty()) {
            throw std::runtime_error("The disc file has no place for the mesh " +
                                     nodes_.begin()->first + ". Join it to one that it has");
        }
    }

  private:
    /** The texture of a primitive. */
    int32_t slot_of(const Json &primitive) const {
        const Json &material = glb::item(file_, "materials", glb::count_of(primitive, "material"));
        const std::string slot = slot_text(material);
        const std::optional<int32_t> number = number_of(slot);
        if (slot == "none") {
            return kNoSlot;
        }
        if (!number || *number < 0) {
            throw std::runtime_error("The glb file has a material that is none of the disc file");
        }
        return *number;
    }
    /** The words of an attribute, which must be there. Only a color may lack, and is white. */
    std::vector<uint32_t> attribute(const Json &attributes, Meaning meaning, size_t vertices,
                                    const glb::Placed &placed) const {
        const char *const name = attribute_of(meaning);
        if (meaning == Meaning::color && !attributes.contains(name)) {
            return disc_words(meaning, {std::vector<double>(vertices * kColumn, 1.0), kColumn});
        }
        glb::Numbers numbers = glb::numbers(file_, glb::count_of(attributes, name));
        if (placed.moved && meaning == Meaning::place) {
            move_places(numbers, placed.world);
        }
        if (placed.moved && meaning == Meaning::normal) {
            turn_normals(numbers, Turned(placed.world));
        }
        auto words = disc_words(meaning, numbers);
        if (words.size() != vertices * words_of(meaning)) {
            throw std::runtime_error("The glb file has corners without all of their numbers");
        }
        return words;
    }
    /** The corners of a primitive, counted from its first vertex. */
    std::vector<double> corners_of(const Json &primitive, size_t vertices) const {
        if (primitive.contains("mode") && glb::count_of(primitive, "mode") != kTriangles) {
            throw std::runtime_error("The glb file has a mesh that is not made of triangles");
        }
        std::vector<double> out(vertices);
        std::iota(out.begin(), out.end(), 0.0);
        if (primitive.contains("indices")) {
            out = glb::numbers(file_, glb::count_of(primitive, "indices")).values;
        }
        const bool inside =
            std::ranges::all_of(out, [&](double corner) { return corner < double(vertices); });
        if (!inside || out.size() % kTriangleCorners != 0) {
            throw std::runtime_error("The glb file has a triangle without all of its corners");
        }
        return out;
    }
    /** Adds the numbers that the vertices had. A file without them has them in order. */
    void add_index(const Json &attributes, size_t vertices, Given &out) const {
        const auto first = static_cast<uint32_t>(out.index.size());
        out.index.resize(first + vertices);
        std::iota(out.index.begin() + static_cast<std::ptrdiff_t>(first), out.index.end(), first);
        if (!attributes.contains("_INDEX")) {
            return;
        }
        const glb::Numbers held = glb::numbers(file_, glb::count_of(attributes, "_INDEX"));
        for (size_t i = 0; i < std::min(held.values.size(), vertices); ++i) {
            const double number = std::round(held.values[i]);
            const bool known = number >= 0 && number < kMostIndex;
            out.index[first + i] = known ? static_cast<uint32_t>(number) : UINT32_MAX;
        }
    }
    /** Adds a primitive to a mesh. */
    void add(const Mesh &mesh, const Json &primitive, const glb::Placed &placed, Given &out) const {
        const Json &attributes = glb::member(primitive, "attributes");
        const auto first = static_cast<uint32_t>(out.index.size());
        const glb::Numbers places =
            glb::numbers(file_, glb::count_of(attributes, attribute_of(Meaning::place)));
        const size_t vertices = places.values.size() / places.width;
        for (size_t s = 0; s < mesh.streams.size(); ++s) {
            const auto words = attribute(attributes, mesh.streams[s].meaning, vertices, placed);
            out.words[s].insert(out.words[s].end(), words.begin(), words.end());
        }
        add_index(attributes, vertices, out);
        const int32_t slot = slot_of(primitive);
        const auto corners = corners_of(primitive, vertices);
        const bool mirrored = placed.moved && Turned(placed.world).mirrored;
        for (size_t i = 0; i < corners.size(); i += kTriangleCorners) {
            ObTriangle t{};
            for (size_t c = 0; c < t.size(); ++c) {
                t[c] = first + static_cast<uint32_t>(corners[i + c]);
            }
            if (mirrored) {
                std::swap(t[1], t[2]);
            }
            out.triangles.emplace_back(slot, t);
        }
    }

    const glb::File &file_;
    std::map<std::string, glb::Placed> nodes_;
};

/** Triangles in one order, each with its lowest corner first. */
std::vector<Textured> sorted(std::vector<Textured> triangles) {
    for (auto &[slot, t] : triangles) {
        std::ranges::rotate(t, std::ranges::min_element(t));
    }
    std::ranges::sort(triangles);
    return triangles;
}

/** The triangles of a mesh of the disc. */
std::vector<Textured> triangles_of(const Mesh &mesh) {
    std::vector<Textured> out;
    for (const Piece &piece : mesh.pieces) {
        for (const ObTriangle &t : piece.triangles) {
            out.emplace_back(piece.slot, t);
        }
    }
    return out;
}

/** The words of a mesh in the order of the disc, or nothing when it has other triangles, or when
 *  what was one vertex has two looks now. */
std::optional<Words> in_order(const Mesh &mesh, const Given &given) {
    Words out(mesh.streams.size());
    for (size_t s = 0; s < out.size(); ++s) {
        out[s].resize(mesh.streams[s].at.size());
    }
    std::vector<bool> seen(mesh.vertices);
    for (size_t v = 0; v < given.index.size(); ++v) {
        const uint32_t to = given.index[v];
        if (to >= mesh.vertices) {
            return std::nullopt;
        }
        for (size_t s = 0; s < out.size(); ++s) {
            const size_t step = words_of(mesh.streams[s].meaning);
            const auto from = std::span(given.words[s]).subspan(v * step, step);
            const auto into = std::span(out[s]).subspan(to * step, step);
            if (seen[to] && !std::ranges::equal(from, into)) {
                return std::nullopt;
            }
            std::ranges::copy(from, into.begin());
        }
        seen[to] = true;
    }
    std::vector<Textured> named = given.triangles;
    for (auto &[slot, t] : named) {
        std::ranges::transform(t, t.begin(), [&](uint32_t corner) { return given.index[corner]; });
    }
    const bool whole = std::ranges::find(seen, false) == seen.end();
    if (!whole || sorted(std::move(named)) != sorted(triangles_of(mesh))) {
        return std::nullopt;
    }
    return out;
}

/** Builds the disc file. */
class Closer {
  public:
    Closer(const glb::File &file, std::string_view kind, ShapeReader reader)
        : file_(file), extras_(extras_of(file, kind)), out_(kept_bytes(extras_)),
          shapes_(reader(out_)) {}

    /** The whole file. */
    std::vector<uint8_t> bytes() {
        Reader reader(file_);
        std::vector<Redrawn> parts;
        std::vector<std::pair<const Mesh *, Words>> same;
        for (const Mesh &mesh : shapes_.meshes) {
            Given given = reader.take(mesh);
            if (auto words = in_order(mesh, given)) {
                same.emplace_back(&mesh, std::move(*words));
                continue;
            }
            if (!mesh.strips) {
                throw std::runtime_error("The corners of " + mesh.name +
                                         " may move, but none may come or go");
            }
            check_slots(mesh, given);
            widen(mesh, given.words[0]);
            parts.push_back({&mesh, std::move(given.words), std::move(given.triangles)});
        }
        reader.finish();
        redraw(out_, shapes_, pictures(), parts);
        for (auto &[mesh, words] : same) {
            put(*mesh, words);
        }
        put_pictures();
        for (const auto &[mesh, words] : same) {
            check(*mesh, words);
        }
        return std::move(out_);
    }

  private:
    /** Checks that the texture list has every texture of a mesh. */
    void check_slots(const Mesh &mesh, const Given &given) const {
        for (const auto &[slot, t] : given.triangles) {
            if (slot != kNoSlot && static_cast<size_t>(slot) >= shapes_.textures.size()) {
                throw std::runtime_error(mesh.name + " has a texture that the disc file lacks");
            }
        }
    }
    /** Widens the room of a mesh whose corners moved. */
    void widen(const Mesh &mesh, std::span<const uint32_t> places) {
        if (mesh.room != 0) {
            widen_room(out_, mesh.room, places);
        }
    }
    /** Writes a mesh with the triangles it had. */
    void put(const Mesh &mesh, Words &words) {
        for (size_t s = 0; s < words.size(); ++s) {
            const std::string name = mesh.name + "/" + attribute_of(mesh.streams[s].meaning);
            const bool moved = !mend_words(extras_, name, words[s]) && s == 0;
            write_words(out_, mesh.streams[s], words[s]);
            if (moved) {
                widen(mesh, words[s]);
                std::ranges::for_each(mesh.portals, [&](uint32_t at) { turn_portal(out_, at); });
            }
        }
    }
    /** Checks that no other numbers were written over those of a mesh. */
    void check(const Mesh &mesh, const Words &words) const {
        for (size_t s = 0; s < words.size(); ++s) {
            if (read_words(out_, mesh.streams[s]) != words[s]) {
                throw std::runtime_error(
                    "The corners of " + mesh.name +
                    " do not agree. The top of a wall stands right above its foot, and parts "
                    "that share corners move together");
            }
        }
    }
    /** The bytes of the pictures that the glb file shows. */
    std::vector<Range> pictures() const {
        std::vector<Range> out;
        for (const auto &[slot, picture] : glb::member(extras_, "pictures").items()) {
            const size_t at = glb::count_of(picture, "at"), size = glb::count_of(picture, "size");
            if (at > out_.size() || size > out_.size() - at) {
                throw std::runtime_error("The extras of the glb file are damaged");
            }
            out.push_back({static_cast<uint32_t>(at), static_cast<uint32_t>(size)});
        }
        return out;
    }
    /** The PNG file of a texture. */
    std::span<const uint8_t> picture_file(const std::string &slot) const {
        for (const Json &material : glb::member(file_.json, "materials")) {
            if (slot_text(material) != slot) {
                continue;
            }
            const Json &surface = glb::member(material, "pbrMetallicRoughness");
            const size_t texture = glb::count_of(glb::member(surface, "baseColorTexture"), "index");
            const size_t image = glb::count_of(glb::item(file_, "textures", texture), "source");
            return glb::view(file_, glb::count_of(glb::item(file_, "images", image), "bufferView"));
        }
        throw std::runtime_error("The glb file lost the material of slot " + slot);
    }
    /** Writes the pictures that lie in the file. */
    void put_pictures() {
        for (const auto &[slot, picture] : glb::member(extras_, "pictures").items()) {
            TextureKind kind;
            kind.levels = static_cast<uint32_t>(glb::count_of(picture, "levels"));
            kind.indexed = glb::member(picture, "indexed") == true;
            const auto texture = qpm_of(png::decode(picture_file(slot)), kind);
            if (texture.size() > glb::count_of(picture, "size")) {
                throw std::runtime_error("The picture of slot " + slot +
                                         " has more pixels than the one of the disc");
            }
            std::ranges::copy(
                texture, out_.begin() + static_cast<std::ptrdiff_t>(glb::count_of(picture, "at")));
        }
    }

    const glb::File &file_;
    const Json &extras_;
    std::vector<uint8_t> out_;
    const Shapes shapes_;
};
} // namespace

std::vector<uint8_t> close_shapes(std::span<const uint8_t> open, std::string_view kind,
                                  ShapeReader reader) {
    const glb::File file = glb::read(open);
    return Closer(file, kind, reader).bytes();
}

} // namespace df::level
