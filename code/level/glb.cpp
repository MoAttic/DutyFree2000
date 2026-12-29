// SPDX-License-Identifier: GPL-3.0-or-later
#include "glb.h"
#include "bytes.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>

namespace df::glb {
namespace {
constexpr uint32_t kMagic = 0x46546c67, kVersion = 2;
constexpr uint32_t kJsonPart = 0x4e4f534a, kBytesPart = 0x004e4942;
constexpr size_t kAlign = 4;
constexpr size_t kHeaderBytes = 12, kPartHeaderBytes = 8;
/** The numbers of a place and of a quaternion. */
constexpr size_t kPlaceNumbers = 3;
constexpr size_t kTurnNumbers = 4;
/** The lists of the file, and where a view and an accessor lie. */
constexpr const char *kSceneList = "scenes", *kNodeList = "nodes", *kNumberList = "accessors",
                     *kViewList = "bufferViews";
constexpr const char *kStart = "byteOffset", *kLength = "byteLength", *kSource = "bufferView";
constexpr const char *kNameMember = "name", *kScaled = "normalized";
/** A node nobody moved may come back with this much of a rounding error. */
constexpr double kStill = 1e-6;
/** The most elements and the most bytes from one to the next that an accessor is read with. */
constexpr size_t kMostCount = 0x1000000;
constexpr size_t kMostStride = 252;
constexpr std::string_view kDigits =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
constexpr uint32_t kDigitBits = 6, kDigitMask = 63;
constexpr Matrix kIdentity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

/** Fills up to a multiple of four bytes. */
void pad(std::vector<uint8_t> &bytes, uint8_t with) {
    while (bytes.size() % kAlign != 0) {
        bytes.push_back(with);
    }
}

/** Takes a value out of the JSON part. One of another kind is a broken file like any other. */
template <class T> T value_of(const Json &from) {
    try {
        return from.get<T>();
    } catch (const Json::exception &) {
        throw std::runtime_error("The glb file holds a member of the wrong kind");
    }
}

/** The bytes of one number. */
size_t component_bytes(size_t component) {
    switch (component) {
    case kByte:
        return sizeof(uint8_t);
    case kShort:
        return sizeof(uint16_t);
    case kInt:
    case kFloat:
        return sizeof(uint32_t);
    default:
        throw std::runtime_error("The glb file holds numbers of an unknown type");
    }
}

/** The numbers of one element. */
size_t type_width(const std::string &type) {
    constexpr std::array<std::string_view, 4> types{"SCALAR", "VEC2", "VEC3", "VEC4"};
    const auto at = std::ranges::find(types, type);
    if (at == types.end()) {
        throw std::runtime_error("The glb file holds elements of an unknown type");
    }
    return static_cast<size_t>(at - types.begin()) + 1;
}

/** Reads one number. */
double number_at(std::span<const uint8_t> from, size_t component, bool normalized) {
    if (component == kFloat) {
        float value = 0;
        std::memcpy(&value, from.data(), sizeof value);
        return static_cast<double>(value);
    }
    const size_t bytes = from.size();
    const uint32_t value = level::take_number(from, bytes);
    const double most = std::ldexp(1.0, static_cast<int>(bytes * level::kBitsOfByte)) - 1.0;
    return normalized ? value / most : value;
}

/** One matrix after another. */
Matrix times(const Matrix &a, const Matrix &b) {
    Matrix out{};
    for (size_t i = 0; i < out.size(); ++i) {
        for (size_t k = 0; k < kColumnNumbers; ++k) {
            out[i] += a[k * kColumnNumbers + i % kColumnNumbers] *
                      b[i / kColumnNumbers * kColumnNumbers + k];
        }
    }
    return out;
}

/** A list of numbers of a node, or another one when the node lacks it. */
template <size_t N>
std::array<double, N> list_or(const Json &node, const char *name,
                              const std::array<double, N> &other) {
    if (!node.contains(name)) {
        return other;
    }
    const auto list = value_of<std::vector<double>>(node[name]);
    if (list.size() != N) {
        throw std::runtime_error("The glb file places a node with a wrong count of numbers");
    }
    std::array<double, N> out{};
    std::ranges::copy(list, out.begin());
    return out;
}

/** The matrix of a node. */
Matrix local_matrix(const Json &node) {
    if (node.contains("matrix")) {
        return list_or(node, "matrix", kIdentity);
    }
    const auto t = list_or<kPlaceNumbers>(node, "translation", {0, 0, 0});
    const auto [x, y, z, w] = list_or<kTurnNumbers>(node, "rotation", {0, 0, 0, 1});
    const auto s = list_or<kPlaceNumbers>(node, "scale", {1, 1, 1});
    const Matrix turned{1 - 2 * (y * y + z * z),
                        2 * (x * y + z * w),
                        2 * (x * z - y * w),
                        0,
                        2 * (x * y - z * w),
                        1 - 2 * (x * x + z * z),
                        2 * (y * z + x * w),
                        0,
                        2 * (x * z + y * w),
                        2 * (y * z - x * w),
                        1 - 2 * (x * x + y * y),
                        0,
                        t[0],
                        t[1],
                        t[2],
                        1};
    const Matrix scaled{s[0], 0, 0, 0, 0, s[1], 0, 0, 0, 0, s[2], 0, 0, 0, 0, 1};
    return times(turned, scaled);
}

/** Tells whether a matrix moves anything. */
bool moves(const Matrix &matrix) {
    for (size_t i = 0; i < matrix.size(); ++i) {
        if (std::fabs(matrix[i] - kIdentity[i]) > kStill) {
            return true;
        }
    }
    return false;
}

/** Nodes that wait to be placed, with the matrix of their parent. */
using Waiting = std::vector<std::pair<size_t, Matrix>>;

/** Adds the nodes that an object lists, so that the first of them is taken next. */
void push_nodes(Waiting &waiting, const Json &object, const char *name, const Matrix &world) {
    if (!object.contains(name)) {
        return;
    }
    const auto nodes = value_of<std::vector<size_t>>(object[name]);
    for (auto node = nodes.rbegin(); node != nodes.rend(); ++node) {
        waiting.emplace_back(*node, world);
    }
}

/** The value of each character as a digit of base64, or one past the last for any other. */
constexpr auto kValues = [] {
    std::array<uint8_t, size_t{UINT8_MAX} + 1> out{};
    out.fill(static_cast<uint8_t>(kDigits.size()));
    for (size_t i = 0; i < kDigits.size(); ++i) {
        out[static_cast<uint8_t>(kDigits[i])] = static_cast<uint8_t>(i);
    }
    return out;
}();

/** The value of a digit of base64. */
uint32_t digit(char c) {
    const uint32_t value = kValues[static_cast<uint8_t>(c)];
    if (value > kDigitMask) {
        throw std::runtime_error("The extras of the glb file are damaged");
    }
    return value;
}

/** Checks the version, the extensions and that the file has its own bytes. */
void check(const File &file) {
    if (!file.json.is_object() || text_of(member(file.json, "asset"), "version") != "2.0") {
        throw std::runtime_error("The file is no glTF 2.0");
    }
    if (file.json.contains("extensionsRequired") && !file.json["extensionsRequired"].empty()) {
        throw std::runtime_error("The glb file needs an extension, such as a compression");
    }
    const Json *const buffers = find(file.json, "buffers");
    if (buffers == nullptr) {
        return;
    }
    const bool one = buffers->is_array() && buffers->size() == 1;
    const Json &buffer = one ? buffers->front() : *buffers;
    const bool own = one && !buffer.contains("uri");
    if (!own || count_of(buffer, kLength) > file.bytes.size()) {
        throw std::runtime_error("The glb file keeps its bytes elsewhere");
    }
}
} // namespace

const Json *find(const Json &object, const char *name) {
    const bool held = object.is_object() && object.contains(name);
    return held ? &object[name] : nullptr;
}

const Json &member(const Json &object, const char *name) {
    const Json *const held = find(object, name);
    if (held == nullptr) {
        throw std::runtime_error(std::string("The glb file lacks the member ") + name);
    }
    return *held;
}

size_t count_of(const Json &object, const char *name) {
    const Json &value = member(object, name);
    if (!value.is_number_unsigned()) {
        throw std::runtime_error(std::string("The glb file has no whole number as ") + name);
    }
    return value_of<size_t>(value);
}

size_t count_or(const Json &object, const char *name, size_t other) {
    return object.contains(name) ? count_of(object, name) : other;
}

size_t node_count(const File &file) {
    const Json *const nodes = find(file.json, kNodeList);
    return nodes == nullptr ? 0 : nodes->size();
}

const Json &node_at(const File &file, size_t index) {
    return item(file, kNodeList, index);
}

std::string name_of(const Json &object) {
    return object.contains(kNameMember) ? text_of(object, kNameMember) : std::string();
}

std::string text_of(const Json &object, const char *name) {
    return value_of<std::string>(member(object, name));
}

const Json &item(const File &file, const char *list, size_t index) {
    const Json &items = member(file.json, list);
    if (!items.is_array() || index >= items.size() || !items[index].is_object()) {
        throw std::runtime_error(std::string("The glb file names one of its ") + list +
                                 " that is not there");
    }
    return items[index];
}

std::vector<uint8_t> write(const File &file) {
    const std::string text = file.json.dump();
    std::vector<uint8_t> json(text.begin(), text.end());
    pad(json, ' ');
    std::vector<uint8_t> bytes = file.bytes;
    pad(bytes, 0);
    const size_t size = kHeaderBytes + 2 * kPartHeaderBytes + json.size() + bytes.size();
    if (size > std::numeric_limits<uint32_t>::max()) {
        throw std::runtime_error("The glb file is too large");
    }
    std::vector<uint8_t> out;
    out.reserve(size);
    for (const uint32_t word : {kMagic, kVersion, static_cast<uint32_t>(size),
                                static_cast<uint32_t>(json.size()), kJsonPart}) {
        level::append(out, word);
    }
    level::append(out, json);
    level::append(out, static_cast<uint32_t>(bytes.size()));
    level::append(out, kBytesPart);
    level::append(out, bytes);
    return out;
}

File read(std::span<const uint8_t> file) {
    std::span<const uint8_t> rest = file;
    const uint32_t magic = level::take_number(rest);
    const uint32_t version = level::take_number(rest);
    const uint32_t size = level::take_number(rest);
    if (magic != kMagic || version != kVersion || size != file.size()) {
        throw std::runtime_error("The file is no glb file");
    }
    const uint32_t length = level::take_number(rest);
    if (level::take_number(rest) != kJsonPart) {
        throw std::runtime_error("The glb file does not start with its JSON part");
    }
    const auto json = level::take_bytes(rest, length);
    File out{Json::parse(json.begin(), json.end(), nullptr, false), {}};
    if (!rest.empty()) {
        const uint32_t count = level::take_number(rest);
        if (level::take_number(rest) != kBytesPart) {
            throw std::runtime_error("The glb file holds an unknown part");
        }
        const auto bytes = level::take_bytes(rest, count);
        out.bytes.assign(bytes.begin(), bytes.end());
    }
    check(out);
    return out;
}

File empty() {
    File out;
    out.json["asset"] = {{"version", "2.0"}, {"generator", "DutyFree2000"}};
    out.json["scene"] = size_t{0};
    out.json[kSceneList][0][kNodeList] = Json::array();
    return out;
}

size_t add(File &file, const char *list, Json object) {
    Json &items = file.json[list];
    items.push_back(std::move(object));
    return items.size() - 1;
}

Json named(const std::string &name) {
    Json out;
    out[kNameMember] = name;
    return out;
}

size_t add_node(File &file, Json node, std::optional<size_t> parent) {
    const size_t index = add(file, kNodeList, std::move(node));
    if (parent) {
        file.json[kNodeList][*parent]["children"].push_back(index);
    } else {
        file.json[kSceneList][0][kNodeList].push_back(index);
    }
    return index;
}

size_t add_view(File &file, std::span<const uint8_t> bytes) {
    pad(file.bytes, 0);
    const size_t start = file.bytes.size();
    level::append(file.bytes, bytes);
    file.json["buffers"][0][kLength] = file.bytes.size();
    Json object;
    object["buffer"] = size_t{0};
    object[kStart] = start;
    object[kLength] = bytes.size();
    return add(file, kViewList, std::move(object));
}

size_t add_accessor(File &file, std::span<const uint8_t> bytes, const Layout &layout) {
    Json object;
    object[kSource] = add_view(file, bytes);
    object["componentType"] = static_cast<uint32_t>(layout.component);
    object["count"] = bytes.size() / (layout.width * component_bytes(layout.component));
    object["type"] = layout.type;
    if (layout.normalized) {
        object[kScaled] = true;
    }
    return add(file, kNumberList, std::move(object));
}

size_t add_floats(File &file, std::span<const float> values, const Layout &layout) {
    std::vector<uint8_t> bytes(values.size_bytes());
    if (!values.empty()) {
        std::memcpy(bytes.data(), values.data(), bytes.size());
    }
    const size_t index = add_accessor(file, bytes, layout);
    std::vector<float> low(layout.width, std::numeric_limits<float>::max());
    std::vector<float> high(layout.width, std::numeric_limits<float>::lowest());
    for (size_t i = 0; i < values.size(); ++i) {
        const size_t axis = i % layout.width;
        low[axis] = std::min(low[axis], values[i]);
        high[axis] = std::max(high[axis], values[i]);
    }
    file.json[kNumberList][index]["min"] = low;
    file.json[kNumberList][index]["max"] = high;
    return index;
}

std::span<const uint8_t> view(const File &file, size_t index) {
    const Json &from = item(file, kViewList, index);
    const size_t start = count_or(from, kStart, 0), length = count_of(from, kLength);
    if (start > file.bytes.size() || length > file.bytes.size() - start) {
        throw std::runtime_error("The glb file names bytes past its end");
    }
    return std::span<const uint8_t>(file.bytes).subspan(start, length);
}

Numbers numbers(const File &file, size_t accessor) {
    const Json &from = item(file, kNumberList, accessor);
    if (from.contains("sparse")) {
        throw std::runtime_error("The glb file holds a sparse accessor, which is not read");
    }
    const size_t count = count_of(from, "count"), index = count_of(from, kSource);
    const size_t component = count_of(from, "componentType");
    const size_t start = count_or(from, kStart, 0);
    const bool normalized = from.contains(kScaled) && value_of<bool>(member(from, kScaled));
    Numbers out;
    out.width = type_width(text_of(from, "type"));
    const size_t bytes = component_bytes(component), element = bytes * out.width;
    const size_t stride = count_or(item(file, kViewList, index), "byteStride", element);
    const auto held = view(file, index);
    const bool sane = count <= kMostCount && stride <= kMostStride && start <= held.size();
    const size_t needed = sane && count > 0 ? (count - 1) * stride + element : 0;
    if (!sane || needed > held.size() - start) {
        throw std::runtime_error("The glb file names numbers past their end");
    }
    out.values.reserve(count * out.width);
    for (size_t i = 0; i < count * out.width; ++i) {
        const size_t at = start + i / out.width * stride + i % out.width * bytes;
        out.values.push_back(number_at(held.subspan(at, bytes), component, normalized));
    }
    return out;
}

std::vector<Placed> placed_nodes(const File &file) {
    std::vector<Placed> out;
    Waiting waiting;
    const Json &scene = item(file, kSceneList, count_or(file.json, "scene", 0));
    push_nodes(waiting, scene, kNodeList, kIdentity);
    const size_t most = node_count(file);
    while (!waiting.empty()) {
        const auto [index, parent] = waiting.back();
        waiting.pop_back();
        const Json &node = node_at(file, index);
        if (out.size() == most) {
            throw std::runtime_error("The glb file holds a node twice");
        }
        const Matrix world = times(parent, local_matrix(node));
        out.push_back({index, world, moves(world)});
        push_nodes(waiting, node, "children", world);
    }
    return out;
}

std::string base64(std::span<const uint8_t> bytes) {
    std::string out;
    uint32_t held = 0, bits = 0;
    for (const uint8_t byte : bytes) {
        held = (held << level::kBitsOfByte) | byte;
        bits += level::kBitsOfByte;
        while (bits >= kDigitBits) {
            bits -= kDigitBits;
            out += kDigits[(held >> bits) & kDigitMask];
        }
    }
    if (bits > 0) {
        out += kDigits[(held << (kDigitBits - bits)) & kDigitMask];
    }
    return out;
}

std::vector<uint8_t> from_base64(std::string_view text) {
    std::vector<uint8_t> out;
    uint32_t held = 0, bits = 0;
    for (const char c : text) {
        held = (held << kDigitBits) | digit(c);
        bits += kDigitBits;
        if (bits >= level::kBitsOfByte) {
            bits -= level::kBitsOfByte;
            out.push_back(static_cast<uint8_t>(held >> bits));
        }
    }
    return out;
}

} // namespace df::glb
