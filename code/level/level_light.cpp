// SPDX-License-Identifier: GPL-3.0-or-later
#include "level_light.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <map>
#include <stdexcept>

namespace df::level {
namespace {

constexpr std::array<uint8_t, 4> kMagic{'D', 'F', 'A', 'M'};
constexpr uint32_t kVersion = 1;
constexpr uint32_t kByteBits = 8, kWordBytes = 4;
/** One vertex in this many of a room is darker than the level its lamps add to. */
constexpr size_t kFloorParts = 4;
/** A vertex colour shows a texture at most twice as bright, and no lamp is brighter than that. */
constexpr float kMaxIntensity = 2.0f;
/** Red, green and blue. */
constexpr size_t kColorChannels = 3;

/** The mean of the channels of a color. */
float grey(const MoTechVec3 &color) {
    return (color.x + color.y + color.z) / static_cast<float>(kColorChannels);
}

/** The light that a lamp of intensity one sends back from a vertex. */
MoTechVec3 unit_light(const MoTechLight &lamp, const MoTechLightVertex &vertex) {
    MoTechLight one = lamp;
    one.intensity = 1.0f;
    MoTechLightSample sample{};
    if (!motech_light_sample(&one, vertex.position, &sample)) {
        return {0, 0, 0};
    }
    const MoTechVec3 n = vertex.normal, to = sample.to_light;
    const float facing = std::max(n.x * to.x + n.y * to.y + n.z * to.z, 0.0f);
    return {sample.radiance.x * facing, sample.radiance.y * facing, sample.radiance.z * facing};
}

/** The grey vertex color of each room that a quarter of its vertices stay below. */
std::map<uint32_t, float> floors_of(const Scene &scene) {
    std::map<uint32_t, std::vector<float>> greys;
    for (const Surface &surface : scene.surfaces) {
        auto &room = greys[surface.room];
        for (const MoTechVec3 &color : surface.colors) {
            room.push_back(grey(color));
        }
    }
    std::map<uint32_t, float> floors;
    for (auto &[room, values] : greys) {
        const auto at = values.begin() + static_cast<std::ptrdiff_t>(values.size() / kFloorParts);
        std::nth_element(values.begin(), at, values.end());
        floors[room] = *at;
    }
    return floors;
}

/** The sums of one lamp over the vertices it reaches. */
struct Fit {
    double found = 0, wanted = 0;
};

/** Adds one vertex to the fit of every lamp. The excess of the vertex over the floor of its room is
 *  shared among the lamps by what each sends there, so equal lamps get their exact intensity. */
void fit_vertex(const Scene &scene, const MoTechLightVertex &vertex, float excess,
                std::vector<float> &sent, std::vector<Fit> &fits) {
    float total = 0;
    for (size_t i = 0; i < fits.size(); ++i) {
        sent[i] = grey(unit_light(scene.lights[i].light, vertex));
        total += sent[i];
    }
    for (size_t i = 0; i < fits.size(); ++i) {
        fits[i].found += double{sent[i]} * double{excess};
        fits[i].wanted += double{sent[i]} * double{total};
    }
}

/** Sets the intensity of each lamp to the least squares share of the excess it can explain. */
void fit_lamps(Scene &scene) {
    const std::map<uint32_t, float> floors = floors_of(scene);
    std::vector<Fit> fits(scene.lights.size());
    std::vector<float> sent(scene.lights.size());
    for (const Surface &surface : scene.surfaces) {
        const float floor = floors.at(surface.room);
        for (size_t v = 0; v < surface.vertices.size(); ++v) {
            const float excess = std::max(grey(surface.colors[v]) - floor, 0.0f);
            fit_vertex(scene, surface.vertices[v], excess, sent, fits);
        }
    }
    for (size_t i = 0; i < fits.size(); ++i) {
        const double share = fits[i].wanted > 0 ? fits[i].found / fits[i].wanted : 0.0;
        scene.lights[i].light.intensity = std::min(static_cast<float>(share), kMaxIntensity);
    }
}

/** What the fitted lamps leave of a vertex color. */
MoTechVec3 left_of(const Scene &scene, const MoTechLightVertex &vertex, MoTechVec3 color) {
    for (const MoTechLightSceneLight &lamp : scene.lights) {
        const MoTechVec3 sent = unit_light(lamp.light, vertex);
        color.x -= sent.x * lamp.light.intensity;
        color.y -= sent.y * lamp.light.intensity;
        color.z -= sent.z * lamp.light.intensity;
    }
    return {std::max(color.x, 0.0f), std::max(color.y, 0.0f), std::max(color.z, 0.0f)};
}

/** The mean of what the lamps leave over the vertices of each room. */
std::vector<RoomAmbient> ambient_of(const Scene &scene) {
    struct Sum {
        std::array<double, kColorChannels> color{};
        size_t count = 0;
    };
    std::map<uint32_t, Sum> sums;
    for (const Surface &surface : scene.surfaces) {
        Sum &sum = sums[surface.room];
        for (size_t v = 0; v < surface.vertices.size(); ++v) {
            const MoTechVec3 left = left_of(scene, surface.vertices[v], surface.colors[v]);
            sum.color[0] += double{left.x};
            sum.color[1] += double{left.y};
            sum.color[2] += double{left.z};
            ++sum.count;
        }
    }
    std::vector<RoomAmbient> rooms;
    for (const auto &[room, sum] : sums) {
        const auto count = static_cast<double>(sum.count);
        rooms.push_back(
            {room,
             {static_cast<float>(sum.color[0] / count), static_cast<float>(sum.color[1] / count),
              static_cast<float>(sum.color[2] / count)}});
    }
    return rooms;
}

/** Appends a little endian 32 bit word. */
void put_u32(std::vector<uint8_t> &out, uint32_t value) {
    for (uint32_t i = 0; i < kWordBytes; ++i) {
        out.push_back(static_cast<uint8_t>(value >> (i * kByteBits)));
    }
}

/** Takes a little endian 32 bit word. */
uint32_t take_u32(std::span<const uint8_t> &rest) {
    if (rest.size() < kWordBytes) {
        throw std::runtime_error("ambient file ends early");
    }
    uint32_t value = 0;
    for (uint32_t i = 0; i < kWordBytes; ++i) {
        value |= uint32_t{rest[i]} << (i * kByteBits);
    }
    rest = rest.subspan(kWordBytes);
    return value;
}

/** Takes one channel of a color, which is a number that is not negative. */
float take_channel(std::span<const uint8_t> &rest) {
    const auto value = std::bit_cast<float>(take_u32(rest));
    if (!std::isfinite(value) || value < 0) {
        throw std::runtime_error("ambient file holds no color");
    }
    return value;
}

} // namespace

void derive_light(Scene &scene) {
    fit_lamps(scene);
    scene.ambient = ambient_of(scene);
}

std::vector<uint8_t> encode_ambient(std::span<const RoomAmbient> rooms) {
    std::vector<uint8_t> out(kMagic.begin(), kMagic.end());
    put_u32(out, kVersion);
    put_u32(out, static_cast<uint32_t>(rooms.size()));
    for (const RoomAmbient &room : rooms) {
        put_u32(out, room.room);
        put_u32(out, std::bit_cast<uint32_t>(room.color.x));
        put_u32(out, std::bit_cast<uint32_t>(room.color.y));
        put_u32(out, std::bit_cast<uint32_t>(room.color.z));
    }
    return out;
}

std::vector<RoomAmbient> read_ambient(std::span<const uint8_t> file) {
    std::span<const uint8_t> rest = file;
    if (rest.size() < kMagic.size() || !std::equal(kMagic.begin(), kMagic.end(), rest.begin())) {
        throw std::runtime_error("no ambient file");
    }
    rest = rest.subspan(kMagic.size());
    if (take_u32(rest) != kVersion) {
        throw std::runtime_error("no ambient file of this version");
    }
    std::vector<RoomAmbient> rooms;
    for (uint32_t left = take_u32(rest); left > 0; --left) {
        RoomAmbient room;
        room.room = take_u32(rest);
        room.color.x = take_channel(rest);
        room.color.y = take_channel(rest);
        room.color.z = take_channel(rest);
        if (!rooms.empty() && room.room <= rooms.back().room) {
            throw std::runtime_error("ambient file holds its rooms out of order");
        }
        rooms.push_back(room);
    }
    if (!rest.empty()) {
        throw std::runtime_error("ambient file holds more than its rooms");
    }
    return rooms;
}

} // namespace df::level
