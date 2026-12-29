// SPDX-License-Identifier: GPL-3.0-or-later
#include "bytes.h"
#include "png.h"
#include "qpm.h"
#include "shape_glb.h"
#include "texture_png.h"
#include <algorithm>
#include <map>
#include <numeric>
#include <set>
#include <string>
#include <utility>

namespace df::level {
namespace {
using glb::Json;

/** The digits of a texture number in its file name. */
constexpr size_t kNameDigits = 4;

/** Writes the meshes of one file. */
class Writer {
  public:
    Writer(std::span<const uint8_t> disc, std::string_view kind, const Shapes &shapes)
        : disc_(disc), shapes_(shapes) {
        std::set<int32_t> used;
        std::vector<Stream> streams;
        for (const Mesh &mesh : shapes.meshes) {
            streams.insert(streams.end(), mesh.streams.begin(), mesh.streams.end());
            for (const Piece &piece : mesh.pieces) {
                used.insert(piece.slot);
            }
        }
        std::vector<Range> ranges;
        for (const Embedded &texture : shapes.embedded) {
            if (used.contains(texture.slot) && add_picture(texture)) {
                ranges.push_back(texture.range);
            }
        }
        extras_ = keep_bytes(disc, kind, streams, ranges);
        extras_["pictures"] = pictures_;
    }
    /** Writes every mesh and gives the file away. */
    std::vector<uint8_t> file() {
        for (const Mesh &mesh : shapes_.meshes) {
            add_mesh(mesh);
        }
        put_extras(file_, std::move(extras_));
        return glb::write(file_);
    }

  private:
    /** Shows a texture that lies in the file. Returns false when its picture would not give the
     *  same bytes again, so it stays among the bytes that are not shown. */
    bool add_picture(const Embedded &texture) {
        const auto bytes = disc_.subspan(texture.range.at, texture.range.size);
        const qpm::Texture parsed = qpm::parse(bytes);
        const TextureKind kind = kind_of(parsed);
        if (std::max(parsed.width, parsed.height) > png::kMaxSide) {
            return false;
        }
        const png::Picture picture = picture_of(parsed);
        if (!std::ranges::equal(qpm_of(picture, kind), bytes)) {
            return false;
        }
        Json image = glb::named("picture " + std::to_string(texture.slot));
        image["mimeType"] = "image/png";
        image["bufferView"] = glb::add_view(file_, png::encode(picture));
        Json object;
        object["source"] = glb::add(file_, "images", std::move(image));
        textures_[texture.slot] = glb::add(file_, "textures", std::move(object));
        pictures_[std::to_string(texture.slot)] = {{"at", texture.range.at},
                                                   {"size", texture.range.size},
                                                   {"levels", kind.levels},
                                                   {"indexed", kind.indexed}};
        return true;
    }

    /** The material of a texture. */
    size_t material(int32_t slot, bool blend) {
        const auto [at, fresh] = materials_.try_emplace({slot, blend}, size_t{0});
        if (!fresh) {
            return at->second;
        }
        Json object = glb::named(slot == kNoSlot ? "no texture" : texture_name(slot));
        Json &surface = object["pbrMetallicRoughness"];
        surface["metallicFactor"] = 0;
        object["doubleSided"] = true;
        if (blend) {
            object["alphaMode"] = "BLEND";
        }
        object["extras"]["slot"] = slot == kNoSlot ? "none" : std::to_string(slot);
        if (textures_.contains(slot)) {
            surface["baseColorTexture"]["index"] = textures_[slot];
        }
        at->second = glb::add(file_, "materials", std::move(object));
        return at->second;
    }

    /** The name of a texture. One that lies outside the file has the name of its picture, such as
     *  0070 for textures/0070.png. */
    std::string texture_name(int32_t slot) const {
        const bool known = static_cast<size_t>(slot) < shapes_.textures.size();
        const bool inside = std::ranges::any_of(
            shapes_.embedded, [&](const Embedded &texture) { return texture.slot == slot; });
        if (!known || inside) {
            return "slot " + std::to_string(slot);
        }
        const std::string number = std::to_string(shapes_.textures[static_cast<size_t>(slot)]);
        const std::string zeros(kNameDigits - std::min(number.size(), kNameDigits), '0');
        return "texture " + zeros + number;
    }

    /** The triangles of a piece, counted from its own first vertex. */
    size_t add_corners(const Piece &piece) {
        const bool wide = piece.vertices > UINT16_MAX;
        std::vector<uint8_t> bytes;
        for (const ObTriangle &t : piece.triangles) {
            for (const uint32_t corner : t) {
                append(bytes, corner - piece.first, wide ? sizeof(uint32_t) : sizeof(uint16_t));
            }
        }
        return glb::add_accessor(file_, bytes,
                                 {wide ? glb::kInt : glb::kShort, "SCALAR", 1, false});
    }

    /** One piece of a mesh. words holds the words of each stream of the mesh. */
    Json primitive(const Mesh &mesh, const Piece &piece,
                   const std::vector<std::vector<uint32_t>> &words) {
        Json out;
        for (size_t s = 0; s < mesh.streams.size(); ++s) {
            const Meaning meaning = mesh.streams[s].meaning;
            const size_t step = words_of(meaning);
            const auto part = std::span<const uint32_t>(words[s]).subspan(piece.first * step,
                                                                          piece.vertices * step);
            out["attributes"][attribute_of(meaning)] =
                add_numbers(file_, meaning, shown_numbers(meaning, part));
        }
        std::vector<float> numbers(piece.vertices);
        std::iota(numbers.begin(), numbers.end(), static_cast<float>(piece.first));
        out["attributes"]["_INDEX"] = glb::add_floats(file_, numbers, {});
        out["indices"] = add_corners(piece);
        out["material"] = material(piece.slot, mesh.blend);
        return out;
    }

    /** Adds a node to its room, or to the scene. */
    void add_node(const std::string &group, Json node) {
        if (group.empty()) {
            (void)glb::add_node(file_, std::move(node));
            return;
        }
        const auto [at, fresh] = groups_.try_emplace(group, size_t{0});
        if (fresh) {
            at->second = glb::add_node(file_, glb::named(group));
        }
        (void)glb::add_node(file_, std::move(node), at->second);
    }

    /** Adds a mesh and notes what glTF cannot say about it. */
    void add_mesh(const Mesh &mesh) {
        std::vector<std::vector<uint32_t>> words;
        for (const Stream &stream : mesh.streams) {
            words.push_back(read_words(disc_, stream));
            const auto said =
                disc_words(stream.meaning, shown_numbers(stream.meaning, words.back()));
            keep_words(extras_, mesh.name + "/" + attribute_of(stream.meaning), said, words.back());
        }
        Json object = glb::named(mesh.name);
        for (const Piece &piece : mesh.pieces) {
            object["primitives"].push_back(primitive(mesh, piece, words));
        }
        Json node = glb::named(mesh.name);
        node["mesh"] = glb::add(file_, "meshes", std::move(object));
        add_node(mesh.group, std::move(node));
    }

    std::span<const uint8_t> disc_;
    const Shapes &shapes_;
    glb::File file_ = glb::empty();
    Json extras_;
    Json pictures_ = Json::object();
    std::map<int32_t, size_t> textures_;
    std::map<std::pair<int32_t, bool>, size_t> materials_;
    std::map<std::string, size_t> groups_;
};
} // namespace

std::vector<uint8_t> open_shapes(std::span<const uint8_t> disc, std::string_view kind,
                                 ShapeReader reader) {
    const Shapes shapes = reader(disc);
    return Writer(disc, kind, shapes).file();
}

} // namespace df::level
