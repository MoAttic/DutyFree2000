// SPDX-License-Identifier: GPL-3.0-or-later
// The binary form of glTF 2.0: a JSON part and one part of bytes. It covers what the open models,
// levels and animations of the pack need, and what an editor writes back for them.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace df::glb {
using Json = nlohmann::json;

/** The component types of an accessor that are read and written. */
enum Component : uint32_t { kByte = 5121, kShort = 5123, kInt = 5125, kFloat = 5126 };

/** A glb file, taken apart into its two parts. */
struct File {
    Json json;
    std::vector<uint8_t> bytes;
};

/** The bytes of a file. */
std::vector<uint8_t> write(const File &file);
/** Reads a file. Throws std::runtime_error when it is broken, keeps its bytes in another file or
 *  needs an extension. */
File read(std::span<const uint8_t> file);

/** A file with one scene that holds nothing. */
File empty();
/** Adds an object to a list of the file, such as nodes, and returns its number. */
size_t add(File &file, const char *list, Json object);
/** An object with a name. */
Json named(const std::string &name);
/** Adds a node and returns its number. It lies in the scene, or in a node that holds it. */
size_t add_node(File &file, Json node, std::optional<size_t> parent = std::nullopt);
/** Adds bytes and returns the number of their view. */
size_t add_view(File &file, std::span<const uint8_t> bytes);

/** What an accessor holds. */
struct Layout {
    Component component = kFloat;
    const char *type = "SCALAR"; /**< SCALAR, VEC2, VEC3 or VEC4. */
    size_t width = 1;            /**< The numbers of one element. */
    bool normalized = false;     /**< The largest number means 1. */
};
/** Adds the numbers of an accessor and returns its number. */
size_t add_accessor(File &file, std::span<const uint8_t> bytes, const Layout &layout);
/** Adds a list of floats and returns the number of its accessor. The accessor names the lowest and
 *  the highest of them, as glTF asks for places and times. */
size_t add_floats(File &file, std::span<const float> values, const Layout &layout);

/** The numbers of an accessor and how many belong to one element. */
struct Numbers {
    std::vector<double> values;
    size_t width = 1;
};
/** Reads an accessor. A normalized one comes back as 0 to 1. */
Numbers numbers(const File &file, size_t accessor);
/** The bytes of a view. */
std::span<const uint8_t> view(const File &file, size_t index);

/** The object of a list. Throws std::runtime_error when the list has no such number. */
const Json &item(const File &file, const char *list, size_t index);
/** A member, or null when the object lacks it. */
const Json *find(const Json &object, const char *name);
/** A member that must be there. */
const Json &member(const Json &object, const char *name);
/** A member that must be there and be a whole number of at least 0. */
size_t count_of(const Json &object, const char *name);
/** A whole number, or another one when the object lacks it. */
size_t count_or(const Json &object, const char *name, size_t other);
/** The nodes of the file. */
size_t node_count(const File &file);
/** A node. */
const Json &node_at(const File &file, size_t index);
/** The name of an object, or an empty text. */
std::string name_of(const Json &object);
/** A member that must be there and be a text. */
std::string text_of(const Json &object, const char *name);

/** The numbers of a column of a matrix, and of the whole of it. */
inline constexpr size_t kColumnNumbers = 4, kMatrixNumbers = kColumnNumbers * kColumnNumbers;
/** Four columns of four numbers. */
using Matrix = std::array<double, kMatrixNumbers>;
/** Where a node lies in the scene. */
struct Placed {
    size_t node = 0;
    Matrix world{};
    bool moved = false; /**< The matrix is another than that of a node that stays in place. */
};
/** Every node of the scene. Throws std::runtime_error when a node is its own parent. */
std::vector<Placed> placed_nodes(const File &file);

/** Bytes as text. */
std::string base64(std::span<const uint8_t> bytes);
/** The bytes of such a text. Throws std::runtime_error when it is none. */
std::vector<uint8_t> from_base64(std::string_view text);

} // namespace df::glb
