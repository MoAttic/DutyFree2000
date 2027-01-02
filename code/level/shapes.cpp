// SPDX-License-Identifier: GPL-3.0-or-later
// The layouts of a level are those of the TimeSplitters decompilation: BgRoom, BgFloorList, BgWall,
// BgSmashPane and BgPortal.
#include "shapes.h"
#include "bytes.h"
#include "qpm.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <map>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace df::level {
namespace {
/** Where a file names its texture list, the header of its model or its rooms, and its portals. */
constexpr uint32_t kTextures = 0, kHeader = 4, kRooms = 4, kPortals = 8;
/** A room and where it keeps its lists and its bounds. */
constexpr uint32_t kRoomBytes = 44, kRoomFloors = 8, kRoomWalls = 12, kRoomGlass = 16,
                   kRoomLow = 20, kRoomHigh = 32;
/** A floor: the count of its corners, then the corners. */
constexpr uint32_t kFloorPlaces = 8;
/** A wall: two ends of three numbers, each with the height of the top above it. */
constexpr uint32_t kWallStart = 4, kWallStartTop = 16, kWallEnd = 20, kWallEndTop = 32,
                   kWallCorners = 4;
/** A glass pane: its texture, the count of its corners, then the corners. */
constexpr uint32_t kGlassTexture = 4, kGlassCount = 12, kGlassPlaces = 16, kGlassCornerBytes = 40;
/** A portal: its normal, the count of its corners, then the corners. */
constexpr uint32_t kPortalNormal = 8, kPortalCount = 20, kPortalPlaces = 24;
/** The most rooms, records of a list, corners of a polygon and textures that are read. */
constexpr uint32_t kMaxRooms = 4096, kMaxRecords = 65536, kMaxCorners = 256, kMaxTextures = 4096;
/** The flag of a texture that lies in the file. */
constexpr uint32_t kEmbedded = 0x10000000u;
constexpr uint32_t kWord = sizeof(uint32_t);
constexpr size_t kAxes = 3;
/** Two normals whose cosine is above this are one. */
constexpr float kSameSide = 0.99999f;
/** The three text lines of a texture end within this many bytes. */
constexpr size_t kTextureHead = 64;
constexpr size_t kTextureLines = 3;
/** A texture has no more levels than a side has bits. */
constexpr uint32_t kMaxLevels = 31;

using File = std::span<const uint8_t>;
using Vector = std::array<float, kAxes>;

/** The bytes of a texture inside a file, or 0 when it is of a kind that has no picture. */
uint32_t texture_bytes(File file, uint32_t at) {
    if (at >= file.size()) {
        throw std::runtime_error("A model of the disc names a texture past its end");
    }
    const File head = file.subspan(at, std::min<size_t>(kTextureHead, file.size() - at));
    std::istringstream text(std::string(head.begin(), head.end()));
    std::array<std::string, kTextureLines> lines;
    for (std::string &line : lines) {
        std::getline(text, line);
    }
    std::string flag;
    uint32_t width = 0, height = 0, most = 0, colors = 0, levels = 1;
    std::istringstream(lines[1]) >> width >> height;
    std::istringstream(lines[2]) >> most >> flag >> colors >> levels;
    levels = std::max(levels, 1u);
    uint64_t size = lines[0].size() + lines[1].size() + lines[2].size() + lines.size();
    for (uint32_t i = 0; i < std::min(levels, kMaxLevels); ++i) {
        const uint64_t pixels = uint64_t{width >> i} * (height >> i);
        size += colors != 0 ? pixels : pixels * qpm::kColorBytes;
    }
    size += uint64_t{colors} * qpm::kColorBytes;
    if (size > file.size() - at) {
        return 0;
    }
    try {
        (void)qpm::parse(file.subspan(at, static_cast<size_t>(size)));
    } catch (const std::runtime_error &) {
        return 0;
    }
    return static_cast<uint32_t>(size);
}

/** An entry of the texture list: a number, or a place in the file, and how it is drawn. */
struct TextureEntry {
    int32_t texture, clamp_s, clamp_t;
    uint32_t flags;
};

/** Reads the texture list. */
void read_textures(File file, Shapes &out) {
    uint64_t at = ob_record<uint32_t>(file, kTextures);
    for (auto entry = ob_record<TextureEntry>(file, at); entry.texture >= 0;
         entry = ob_record<TextureEntry>(file, at)) {
        if (out.textures.size() == kMaxTextures) {
            throw std::runtime_error("A texture list of the disc has no end");
        }
        const auto slot = static_cast<int32_t>(out.textures.size());
        const auto start = static_cast<uint32_t>(entry.texture);
        const uint32_t size = (entry.flags & kEmbedded) != 0 ? texture_bytes(file, start) : 0;
        out.textures.push_back(entry.texture);
        if (size > 0) {
            out.embedded.push_back({slot, {start, size}});
        }
        at += sizeof entry;
    }
}

/** The streams that a geometry record has. */
std::vector<std::pair<Meaning, std::pair<uint32_t, uint32_t>>> streams_of(const ObGeometry &from) {
    std::vector<std::pair<Meaning, std::pair<uint32_t, uint32_t>>> out;
    const auto add = [&](Meaning meaning, uint32_t at, uint32_t bytes) {
        if (at != 0) {
            out.push_back({meaning, {at, bytes}});
        }
    };
    add(Meaning::place, from.places, kObPlaceBytes);
    add(Meaning::normal, from.normals, kObPlaceBytes);
    add(Meaning::coord, from.coords, kObCoordBytes);
    add(Meaning::color, from.tints, kObTintBytes);
    add(Meaning::bind, from.binds, kObTintBytes);
    return out;
}

/** Adds a mesh that shows anything. */
void add_shown(Shapes &out, Mesh mesh) {
    if (mesh.vertices > 0) {
        out.meshes.push_back(std::move(mesh));
    }
}

/** Adds a chunk to a mesh. A vertex that no triangle uses is not shown, since an editor drops it.
 */
void add_chunk(File file, const ObChunk &chunk, Mesh &mesh) {
    const ObGeometry &from = mesh.strips->from;
    std::vector<ObTriangle> triangles;
    std::map<uint32_t, uint32_t> used;
    visit_triangles(file, from, chunk, [&](const ObTriangle &t) {
        triangles.push_back(t);
        for (const uint32_t corner : t) {
            used.emplace(corner, 0);
        }
    });
    if (triangles.empty()) {
        return;
    }
    const auto streams = streams_of(from);
    Piece piece{chunk.texture, mesh.vertices, 0, std::move(triangles)};
    for (auto &[corner, number] : used) {
        number = mesh.vertices++;
        for (size_t s = 0; s < streams.size(); ++s) {
            const auto [start, bytes] = streams[s].second;
            add_element(mesh.streams[s], start + (uint64_t{chunk.first_vertex} + corner) * bytes);
        }
    }
    piece.vertices = mesh.vertices - piece.first;
    for (ObTriangle &t : piece.triangles) {
        std::ranges::transform(t, t.begin(), [&](uint32_t corner) { return used.at(corner); });
    }
    mesh.pieces.push_back(std::move(piece));
}

/** Adds the parts of the model whose header lies at an offset. */
void add_model(File file, uint32_t header, const std::string &room, uint32_t record, Shapes &out) {
    for (ObSet &set : read_sets(file, header)) {
        if (set.chunks.empty()) {
            continue;
        }
        Mesh mesh;
        mesh.group = room;
        mesh.name = room + (room.empty() ? "" : " ") + "part " + std::to_string(set.part);
        mesh.blend = set.set != 0;
        mesh.name += mesh.blend ? " blend" : "";
        mesh.room = record;
        for (const auto &stream : streams_of(set.from)) {
            mesh.streams.push_back({stream.first, {}});
        }
        mesh.strips = std::move(set);
        if (mesh.strips->from.places == 0) {
            throw std::runtime_error("A part of the disc has strips and no places");
        }
        for (const ObChunk &chunk : mesh.strips->chunks) {
            add_chunk(file, chunk, mesh);
        }
        add_shown(out, std::move(mesh));
    }
}

/** The records that a list names. A 0 ends it. */
std::vector<uint32_t> records_of(File file, uint64_t list) {
    std::vector<uint32_t> out;
    for (auto at = ob_record<uint32_t>(file, list); at != 0; at = ob_record<uint32_t>(file, list)) {
        if (out.size() == kMaxRecords) {
            throw std::runtime_error("A list of the level has no end");
        }
        out.push_back(at);
        list += kWord;
    }
    return out;
}

/** The records of a list that a room names, or none. */
std::vector<uint32_t> room_records(File file, uint32_t room, uint32_t field) {
    const auto list = ob_record<uint32_t>(file, uint64_t{room} + field);
    return list == 0 ? std::vector<uint32_t>{} : records_of(file, list);
}

/** A mesh whose triangles stay as they are. */
Mesh fixed_mesh(const std::string &room, const std::string &name, uint32_t record) {
    Mesh out;
    out.group = room;
    out.name = room + (room.empty() ? "" : " ") + name;
    out.room = record;
    out.streams.push_back({Meaning::place, {}});
    return out;
}

/** Adds the triangles of a flat polygon, which fan out from its first corner. Returns false, and
 *  adds nothing, for one without an area. */
bool add_fan(Mesh &mesh, int32_t slot, uint32_t corners) {
    if (corners > kMaxCorners) {
        throw std::runtime_error("A polygon of the level has too many corners");
    }
    if (corners < kTriangleCorners) {
        return false;
    }
    if (mesh.pieces.empty() || mesh.pieces.back().slot != slot) {
        mesh.pieces.push_back({slot, mesh.vertices, 0, {}});
    }
    Piece &piece = mesh.pieces.back();
    for (uint32_t i = 2; i < corners; ++i) {
        piece.triangles.push_back({mesh.vertices, mesh.vertices + i - 1, mesh.vertices + i});
    }
    piece.vertices += corners;
    mesh.vertices += corners;
    return true;
}

/** The floors of a room. */
Mesh floors_of(File file, const std::string &name, uint32_t room) {
    Mesh out = fixed_mesh(name, "floors", room);
    for (const uint32_t at : room_records(file, room, kRoomFloors)) {
        const auto count = ob_record<uint32_t>(file, at);
        const bool shown = add_fan(out, kNoSlot, count);
        for (uint64_t i = 0; shown && i < count; ++i) {
            add_element(out.streams[0], at + kFloorPlaces + i * kObPlaceBytes);
        }
    }
    return out;
}

/** The walls of a room. The top of an end stands right above it, so both have one x and one z. */
Mesh walls_of(File file, const std::string &name, uint32_t room) {
    Mesh out = fixed_mesh(name, "walls", room);
    for (const uint32_t at : room_records(file, room, kRoomWalls)) {
        (void)ob_record<std::array<uint32_t, kWallEndTop / kWord + 1>>(file, at);
        const uint32_t start = at + kWallStart, end = at + kWallEnd;
        (void)add_fan(out, kNoSlot, kWallCorners);
        for (const uint32_t word :
             {start, start + kWord, start + 2 * kWord, end, end + kWord, end + 2 * kWord, end,
              at + kWallEndTop, end + 2 * kWord, start, at + kWallStartTop, start + 2 * kWord}) {
            out.streams[0].at.push_back(word);
        }
    }
    return out;
}

/** The glass panes of a room. */
Mesh glass_of(File file, const std::string &name, uint32_t room) {
    Mesh out = fixed_mesh(name, "glass", room);
    out.blend = true;
    out.streams.push_back({Meaning::bare_coord, {}});
    for (const uint32_t at : room_records(file, room, kRoomGlass)) {
        const auto count = ob_record<uint32_t>(file, uint64_t{at} + kGlassCount);
        const auto slot = ob_record<int32_t>(file, uint64_t{at} + kGlassTexture);
        const bool shown = add_fan(out, std::max(slot, kNoSlot), count);
        for (uint64_t i = 0; shown && i < count; ++i) {
            const uint64_t corner = at + kGlassPlaces + i * kGlassCornerBytes;
            add_element(out.streams[0], corner);
            add_element(out.streams[1], corner + kObPlaceBytes);
        }
    }
    return out;
}

/** The portals of the level. The first entry of their list is not used. */
Mesh portals_of(File file) {
    Mesh out = fixed_mesh("", "portals", 0);
    for (const uint32_t at :
         records_of(file, uint64_t{ob_record<uint32_t>(file, kPortals)} + kWord)) {
        const uint32_t count = ob_record<uint16_t>(file, uint64_t{at} + kPortalCount);
        const bool shown = add_fan(out, kNoSlot, count);
        if (shown) {
            out.portals.push_back(at);
        }
        for (uint64_t i = 0; shown && i < count; ++i) {
            add_element(out.streams[0], at + kPortalPlaces + i * kObPlaceBytes);
        }
    }
    return out;
}

/** The record of a room. The rooms count from 1. */
uint32_t room_at(File file, uint32_t number) {
    return static_cast<uint32_t>(std::min<uint64_t>(
        ob_record<uint32_t>(file, kRooms) + uint64_t{number} * kRoomBytes, UINT32_MAX));
}

/** Checks that every number that is shown lies in the file. */
Shapes checked(File file, Shapes shapes) {
    for (const Mesh &mesh : shapes.meshes) {
        for (const Stream &stream : mesh.streams) {
            (void)read_words(file, stream);
        }
    }
    return shapes;
}

/** Reads three floats. */
Vector vector_at(File file, uint64_t at) {
    return ob_record<Vector>(file, at);
}

/** Writes three floats of a record that was read before. */
void put_vector(std::vector<uint8_t> &file, uint32_t at, const Vector &value) {
    (void)vector_at(file, at);
    std::memcpy(file.data() + at, value.data(), sizeof value);
}
} // namespace

Shapes model_shapes(std::span<const uint8_t> file) {
    Shapes out;
    read_textures(file, out);
    const auto header = ob_record<uint32_t>(file, kHeader);
    if (ob_record<uint32_t>(file, header) == 0) {
        throw std::runtime_error("The model of the disc has no part");
    }
    add_model(file, header, "", 0, out);
    return checked(file, std::move(out));
}

Shapes level_shapes(std::span<const uint8_t> file) {
    Shapes out;
    read_textures(file, out);
    for (uint32_t number = 1;; ++number) {
        const uint32_t room = room_at(file, number);
        const auto header = ob_record<uint32_t>(file, room);
        if (header == 0) {
            break;
        }
        if (number > kMaxRooms) {
            throw std::runtime_error("The rooms of the level have no end");
        }
        (void)vector_at(file, uint64_t{room} + kRoomHigh);
        const std::string name = "room " + std::to_string(number);
        add_model(file, header, name, room, out);
        add_shown(out, floors_of(file, name, room));
        add_shown(out, walls_of(file, name, room));
        add_shown(out, glass_of(file, name, room));
    }
    add_shown(out, portals_of(file));
    return checked(file, std::move(out));
}

bool holds_level(std::span<const uint8_t> file) {
    try {
        (void)level_shapes(file);
        return ob_record<uint32_t>(file, room_at(file, 1)) != 0;
    } catch (const std::runtime_error &) {
        return false;
    }
}

void widen_room(std::vector<uint8_t> &file, uint32_t room, std::span<const uint32_t> places) {
    Vector low = vector_at(file, uint64_t{room} + kRoomLow);
    Vector high = vector_at(file, uint64_t{room} + kRoomHigh);
    for (size_t i = 0; i < places.size(); ++i) {
        const auto value = std::bit_cast<float>(places[i]);
        low[i % kAxes] = std::min(low[i % kAxes], value);
        high[i % kAxes] = std::max(high[i % kAxes], value);
    }
    put_vector(file, room + kRoomLow, low);
    put_vector(file, room + kRoomHigh, high);
}

void turn_portal(std::vector<uint8_t> &file, uint32_t portal) {
    const uint64_t places = uint64_t{portal} + kPortalPlaces;
    const Vector a = vector_at(file, places), b = vector_at(file, places + kObPlaceBytes);
    const Vector c = vector_at(file, places + 2 * uint64_t{kObPlaceBytes});
    const Vector old = vector_at(file, uint64_t{portal} + kPortalNormal);
    Vector normal{};
    for (size_t i = 0; i < kAxes; ++i) {
        const size_t u = (i + 1) % kAxes, v = (i + 2) % kAxes;
        normal[i] = (b[u] - a[u]) * (c[v] - a[v]) - (b[v] - a[v]) * (c[u] - a[u]);
    }
    const float length = std::hypot(normal[0], normal[1], normal[2]);
    if (!(length > 0)) {
        throw std::runtime_error("A portal of the glb file has no area");
    }
    const float side = normal[0] * old[0] + normal[1] * old[1] + normal[2] * old[2];
    // A portal that did not turn keeps the very numbers of the disc.
    if (std::fabs(side) > kSameSide * length * std::hypot(old[0], old[1], old[2])) {
        return;
    }
    for (float &value : normal) {
        value /= side < 0 ? -length : length;
    }
    put_vector(file, portal + kPortalNormal, normal);
}

} // namespace df::level
