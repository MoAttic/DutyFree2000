// SPDX-License-Identifier: GPL-3.0-or-later
#include "level_light.h"
#include "level_shade.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <optional>
#include <stdexcept>

namespace df::level {
namespace {

constexpr std::array<uint8_t, 4> kMagic{'D', 'F', 'P', 'L'};
constexpr uint32_t kVersion = 2;
constexpr uint32_t kByteBits = 8, kWordBytes = 4;
/** The vertex color byte that shows a texture as it is, and the largest byte. */
constexpr float kShownByte = 128.0f, kLargestByte = 255.0f;
/** One vertex in this many of a room is darker than the level its lamps add to. */
constexpr size_t kFloorParts = 4;
/** A vertex colour shows a texture at most twice as bright, and no lamp is brighter than that. */
constexpr float kMaxIntensity = 2.0f;
/** Red, green and blue. */
constexpr size_t kColorChannels = 3;
/** The place of the alpha in one vertex of a painted light file, after its color, and the bytes of
 *  the vertex. */
constexpr size_t kAlphaAt = kColorChannels;
constexpr size_t kPaintedChannels = kAlphaAt + 1;
constexpr size_t kCorners = 3;

constexpr float kGoldenAngle = 2.39996322972865332f, kFullTurn = 6.28318530717958648f;
/** The most corners that the sun is fitted to, and the fewest under the open sky. */
constexpr size_t kMaxSamples = 6000, kLeastSamples = 48;
/** A corner is outdoors when more than one in kOpenParts of these rays to the sky ahead is free. */
constexpr uint32_t kSkyRays = 16, kOpenParts = 4;
/** The directions of the sky that are tried first, then those around the best one, a turn away that
 *  is halved each round. */
constexpr uint32_t kSkyWays = 128, kTurns = 8;
constexpr float kFirstTurn = 0.16f, kLastTurn = 0.01f;
/** A sun stands at least this high, as the sine of its angle over the horizon. */
constexpr float kLeastHeight = 0.2f;
/** A sun explains this share of the vertex colors outdoors or more, and is this bright or more. */
constexpr double kLeastShare = 0.2;
constexpr float kLeastStrength = 0.25f;
/** This share of the sunlit corners asks for less light than the sun has, being painted darker.
 * With it, 1935 Tomb is as bright as in Authentic. */
constexpr double kCleanShare = 0.72;
/** With a smaller spread of how the corners face the sun, nothing tells it from ambient light. */
constexpr double kLeastSpread = 1e-3;
/** A direction with a longer part than this upward needs another axis beside it. */
constexpr float kSteep = 0.9f;
/** The tangent of half the angle across the sun. The edges of Authentic's shadows are sharp. */
constexpr float kSunRadius = 0.02f;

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

/** What is left of the vertex colors of a scene, one list for each surface. */
using Colors = std::vector<std::vector<MoTechVec3>>;

/** What a light of a color and strength takes from a vertex color. It may fall below zero. */
void take(MoTechVec3 &color, const MoTechVec3 &sent, float strength) {
    color.x -= sent.x * strength;
    color.y -= sent.y * strength;
    color.z -= sent.z * strength;
}

/** The middle of a triangle. */
MoTechVec3 middle_of(const Surface &surface, size_t first) {
    MoTechVec3 sum{};
    for (size_t c = 0; c < kCorners; ++c) {
        const MoTechVec3 &p = surface.vertices[surface.indices[first + c]].position;
        sum = {sum.x + p.x, sum.y + p.y, sum.z + p.z};
    }
    constexpr auto kCount = static_cast<float>(kCorners);
    return {sum.x / kCount, sum.y / kCount, sum.z / kCount};
}

/** Tells whether a surface hides what lies behind it. The others are beams and glass. */
bool is_solid(const Surface &surface) {
    return (surface.flags & MOTECH_SURFACE_CAST_SHADOW) != 0;
}

/** A sum of colors. */
struct Mean {
    std::array<double, kColorChannels> color{};
    double count = 0;

    void add(const MoTechVec3 &value) {
        color[0] += static_cast<double>(value.x);
        color[1] += static_cast<double>(value.y);
        color[2] += static_cast<double>(value.z);
        ++count;
    }
    MoTechVec3 mean() const {
        const auto channel = [this](size_t c) {
            return static_cast<float>(std::max(color[c] / count, 0.0));
        };
        return {channel(0), channel(1), channel(2)};
    }
};

/** A place under the open sky and the light that Authentic gives it. */
struct Sample {
    MoTechVec3 point, normal, color;
};

/** The dot product. */
float dot(const MoTechVec3 &a, const MoTechVec3 &b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

/** The unit vector along another one. */
MoTechVec3 unit(const MoTechVec3 &v) {
    const float length = std::sqrt(dot(v, v));
    return {v.x / length, v.y / length, v.z / length};
}

/** Direction i of count that are spread evenly over the sky. */
MoTechVec3 sky_way(uint32_t i, uint32_t count) {
    const float y = (static_cast<float>(i) + 0.5f) / static_cast<float>(count);
    const float side = std::sqrt(1.0f - y * y), turn = static_cast<float>(i) * kGoldenAngle;
    return {side * std::cos(turn), y, side * std::sin(turn)};
}

/** Tells whether enough of the sky ahead of a place is open. */
bool sees_sky(const Shade &shade, const MoTechLight &probe, const Sample &sample) {
    uint32_t ahead = 0, open = 0;
    for (uint32_t i = 0; i < kSkyRays; ++i) {
        const MoTechVec3 way = sky_way(i, kSkyRays);
        if (dot(way, sample.normal) <= 0.0f) {
            continue;
        }
        MoTechLight light = probe;
        light.direction = {-way.x, -way.y, -way.z};
        ++ahead;
        open += shade.sun_share(light, sample.point, sample.normal) > 0.0f ? 1u : 0u;
    }
    return open * kOpenParts > ahead;
}

/** The light of a sun of intensity one that lies in a direction. */
MoTechLight sun_toward(const MoTechVec3 &way) {
    MoTechLight sun{};
    sun.type = MOTECH_LIGHT_DIRECTIONAL;
    sun.direction = {-way.x, -way.y, -way.z};
    sun.color = {1, 1, 1};
    sun.intensity = 1;
    return sun;
}

/** Corners of the solid triangles under the open sky, evenly picked from all of them. */
std::vector<Sample> outdoor_samples(const Scene &scene, const Shade &shade) {
    size_t corners = 0;
    for (const Surface &surface : scene.surfaces) {
        corners += is_solid(surface) ? surface.indices.size() : 0;
    }
    const size_t step = corners / kMaxSamples + 1;
    const MoTechLight probe = sun_toward({0, 1, 0});
    std::vector<Sample> samples;
    size_t at = 0;
    for (const Surface &surface : scene.surfaces) {
        for (size_t i = 0; is_solid(surface) && i < surface.indices.size(); ++i, ++at) {
            if (at % step != 0) {
                continue;
            }
            const uint32_t v = surface.indices[i];
            const MoTechLightVertex &vertex = surface.vertices[v];
            const Sample sample{
                inside_corner(vertex.position, middle_of(surface, i - i % kCorners)), vertex.normal,
                surface.colors[v]};
            if (sees_sky(shade, probe, sample)) {
                samples.push_back(sample);
            }
        }
    }
    return samples;
}

/** How well a sun in one direction explains the samples, from 0 to 1, and its color. */
struct SunFit {
    double share = 0;
    MoTechVec3 way{}, color{};
};

/** Fits color = ambient + sun * facing over the samples, facing being 0 in the shadow. */
SunFit fit_way(const std::vector<Sample> &samples, const Shade &shade, const MoTechVec3 &way) {
    const MoTechLight sun = sun_toward(way);
    const auto count = static_cast<double>(samples.size());
    double sum = 0, squares = 0, all = 0;
    std::array<double, kColorChannels> sums{}, products{};
    for (const Sample &sample : samples) {
        const float ahead = dot(way, sample.normal);
        const double facing =
            ahead > 0.0f
                ? static_cast<double>(ahead * shade.sun_share(sun, sample.point, sample.normal))
                : 0.0;
        const std::array<double, kColorChannels> color{static_cast<double>(sample.color.x),
                                                       static_cast<double>(sample.color.y),
                                                       static_cast<double>(sample.color.z)};
        sum += facing;
        squares += facing * facing;
        for (size_t c = 0; c < kColorChannels; ++c) {
            sums[c] += color[c];
            products[c] += color[c] * facing;
            all += color[c] * color[c];
        }
    }
    const double spread = squares - sum * sum / count;
    double explained = 0;
    std::array<float, kColorChannels> slope{};
    for (size_t c = 0; c < kColorChannels; ++c) {
        const double shared = products[c] - sums[c] * sum / count;
        all -= sums[c] * sums[c] / count;
        if (spread > kLeastSpread * count && shared > 0) {
            slope[c] = static_cast<float>(shared / spread);
            explained += shared * shared / spread;
        }
    }
    return {all > 0 ? explained / all : 0.0, way, {slope[0], slope[1], slope[2]}};
}

/** The direction a turn away from another one, at an angle around it. */
MoTechVec3 beside(const MoTechVec3 &way, float turn, float angle) {
    const MoTechVec3 helper = std::fabs(way.y) < kSteep ? MoTechVec3{0, 1, 0} : MoTechVec3{1, 0, 0};
    const MoTechVec3 right =
        unit({helper.y * way.z - helper.z * way.y, helper.z * way.x - helper.x * way.z,
              helper.x * way.y - helper.y * way.x});
    const MoTechVec3 up{way.y * right.z - way.z * right.y, way.z * right.x - way.x * right.z,
                        way.x * right.y - way.y * right.x};
    const float x = turn * std::cos(angle), y = turn * std::sin(angle);
    return unit({way.x + right.x * x + up.x * y, way.y + right.y * x + up.y * y,
                 way.z + right.z * x + up.z * y});
}

/** The mean color of the samples that a sun does not reach, or nothing when it reaches all. */
std::optional<MoTechVec3> shaded_color(const std::vector<Sample> &samples, const Shade &shade,
                                       const MoTechLight &sun) {
    Mean dark;
    for (const Sample &sample : samples) {
        if (-dot(sun.direction, sample.normal) <= 0.0f ||
            shade.sun_share(sun, sample.point, sample.normal) <= 0.0f) {
            dark.add(sample.color);
        }
    }
    return dark.count > 0 ? std::optional(dark.mean()) : std::nullopt;
}

/** The light that one sunlit corner asks of the sun, and how squarely it faces it. */
struct Wish {
    float light, facing;
};

/** The light that a share of the wishes stays below, each counted by its facing. */
float clean_light(std::vector<Wish> &wishes, double all) {
    std::sort(wishes.begin(), wishes.end(),
              [](const Wish &a, const Wish &b) { return a.light < b.light; });
    double sum = 0;
    for (const Wish &wish : wishes) {
        sum += static_cast<double>(wish.facing);
        if (sum >= all * kCleanShare) {
            return std::max(wish.light, 0.0f);
        }
    }
    return 0.0f;
}

/** The color that a sun must have for the sunlit corners of the level to be as bright as they are
 *  over the light in its shadow. Authentic's artists painted dirt and dusk over many of them, which
 *  only darkens them, so the sun is read from the cleaner ones and not from their mean. */
MoTechVec3 sunlit_color(const Scene &scene, const Shade &shade, const MoTechLight &sun,
                        const MoTechVec3 &shaded) {
    std::array<std::vector<Wish>, kColorChannels> wishes;
    double all = 0;
    for (const Surface &surface : scene.surfaces) {
        for (size_t i = 0; is_solid(surface) && i < surface.indices.size(); ++i) {
            const uint32_t v = surface.indices[i];
            const MoTechLightVertex &vertex = surface.vertices[v];
            const float ahead = -dot(sun.direction, vertex.normal);
            if (ahead <= 0.0f) {
                continue;
            }
            const MoTechVec3 at =
                inside_corner(vertex.position, middle_of(surface, i - i % kCorners));
            const float facing = ahead * shade.sun_share(sun, at, vertex.normal);
            if (facing <= 0.0f) {
                continue;
            }
            MoTechVec3 over = surface.colors[v];
            take(over, shaded, 1.0f);
            wishes[0].push_back({over.x / facing, facing});
            wishes[1].push_back({over.y / facing, facing});
            wishes[2].push_back({over.z / facing, facing});
            all += static_cast<double>(facing);
        }
    }
    return {clean_light(wishes[0], all), clean_light(wishes[1], all), clean_light(wishes[2], all)};
}

/** The sun that Authentic was lit with, found by trying the sky and then closing in. Nothing for a
 *  level without an open sky, or whose vertex colors show no sun. */
std::optional<MoTechLight> find_sun(const Scene &scene, const Shade &shade) {
    const std::vector<Sample> samples = outdoor_samples(scene, shade);
    if (samples.size() < kLeastSamples) {
        return std::nullopt;
    }
    SunFit best;
    const auto attempt = [&](const MoTechVec3 &way) {
        const SunFit fit = way.y >= kLeastHeight ? fit_way(samples, shade, way) : SunFit{};
        if (fit.share > best.share) {
            best = fit;
        }
    };
    for (uint32_t i = 0; i < kSkyWays; ++i) {
        attempt(sky_way(i, kSkyWays));
    }
    float turn = kFirstTurn;
    while (turn > kLastTurn) {
        const MoTechVec3 middle = best.way;
        for (uint32_t i = 0; best.share > 0 && i < kTurns; ++i) {
            attempt(beside(middle, turn, static_cast<float>(i) * kFullTurn / float{kTurns}));
        }
        turn /= 2.0f;
    }
    if (best.share < kLeastShare) {
        return std::nullopt;
    }
    MoTechLight sun = sun_toward(best.way);
    const auto shaded = shaded_color(samples, shade, sun);
    const MoTechVec3 color = shaded ? sunlit_color(scene, shade, sun, *shaded) : best.color;
    const float strength = std::max({color.x, color.y, color.z});
    if (strength < kLeastStrength) {
        return std::nullopt;
    }
    sun.color = {color.x / strength, color.y / strength, color.z / strength};
    sun.intensity = std::min(strength, kMaxIntensity);
    sun.source_radius = kSunRadius;
    return sun;
}

/** Takes the light of a sun from the vertex colors. */
void take_sun(const Scene &scene, const Shade &shade, const MoTechLight &sun, Colors &colors) {
    for (size_t s = 0; s < scene.surfaces.size(); ++s) {
        const Surface &surface = scene.surfaces[s];
        std::vector<bool> done(surface.vertices.size());
        for (size_t i = 0; i < surface.indices.size(); ++i) {
            const uint32_t v = surface.indices[i];
            const MoTechLightVertex &vertex = surface.vertices[v];
            if (done[v]) {
                continue;
            }
            done[v] = true;
            const MoTechVec3 sent = unit_light(sun, vertex);
            if (grey(sent) > 0.0f) {
                const MoTechVec3 at =
                    inside_corner(vertex.position, middle_of(surface, i - i % kCorners));
                const float share = shade.sun_share(sun, at, vertex.normal);
                take(colors[s][v], sent, sun.intensity * share);
            }
        }
    }
}

/** The grey color of each room that a quarter of its vertices stay below. */
std::map<uint32_t, float> floors_of(const Scene &scene, const Colors &colors) {
    std::map<uint32_t, std::vector<float>> greys;
    for (size_t s = 0; s < scene.surfaces.size(); ++s) {
        auto &room = greys[scene.surfaces[s].room];
        for (const MoTechVec3 &color : colors[s]) {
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
        fits[i].found += static_cast<double>(sent[i]) * static_cast<double>(excess);
        fits[i].wanted += static_cast<double>(sent[i]) * static_cast<double>(total);
    }
}

/** Sets the intensity of each lamp to the least squares share of the excess it can explain. */
void fit_lamps(Scene &scene, const Colors &colors) {
    const std::map<uint32_t, float> floors = floors_of(scene, colors);
    std::vector<Fit> fits(scene.lights.size());
    std::vector<float> sent(scene.lights.size());
    for (size_t s = 0; s < scene.surfaces.size(); ++s) {
        const Surface &surface = scene.surfaces[s];
        const float floor = floors.at(surface.room);
        for (size_t v = 0; v < surface.vertices.size(); ++v) {
            const float excess = std::max(grey(colors[s][v]) - floor, 0.0f);
            fit_vertex(scene, surface.vertices[v], excess, sent, fits);
        }
    }
    for (size_t i = 0; i < fits.size(); ++i) {
        const double share = fits[i].wanted > 0 ? fits[i].found / fits[i].wanted : 0.0;
        scene.lights[i].light.intensity = std::min(static_cast<float>(share), kMaxIntensity);
    }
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
        throw std::runtime_error("painted light file ends early");
    }
    uint32_t value = 0;
    for (uint32_t i = 0; i < kWordBytes; ++i) {
        value |= uint32_t{rest[i]} << (i * kByteBits);
    }
    rest = rest.subspan(kWordBytes);
    return value;
}

} // namespace

void derive_light(Scene &scene) {
    Colors left;
    for (const Surface &surface : scene.surfaces) {
        left.push_back(surface.colors);
    }
    const Shade shade(surfaces_of(scene));
    const std::optional<MoTechLight> sun = find_sun(scene, shade);
    if (sun) {
        take_sun(scene, shade, *sun, left);
    }
    fit_lamps(scene, left);
    if (sun) {
        scene.lights.push_back({*sun, 0});
    }
}

std::vector<uint8_t> encode_painted_light(std::span<const Painted> colors) {
    std::vector<uint8_t> out(kMagic.begin(), kMagic.end());
    put_u32(out, kVersion);
    put_u32(out, static_cast<uint32_t>(colors.size()));
    for (const auto &[color, alpha] : colors) {
        for (const float channel : {color.x, color.y, color.z, alpha}) {
            const float byte = std::clamp(channel * kShownByte, 0.0f, kLargestByte);
            out.push_back(static_cast<uint8_t>(std::lround(byte)));
        }
    }
    return out;
}

std::vector<Painted> read_painted_light(std::span<const uint8_t> file) {
    std::span<const uint8_t> rest = file;
    if (rest.size() < kMagic.size() || !std::equal(kMagic.begin(), kMagic.end(), rest.begin())) {
        throw std::runtime_error("no painted light file");
    }
    rest = rest.subspan(kMagic.size());
    if (take_u32(rest) != kVersion) {
        throw std::runtime_error("no painted light file of this version");
    }
    const size_t count = take_u32(rest);
    if (rest.size() != count * kPaintedChannels) {
        throw std::runtime_error("painted light file does not hold its count of vertices");
    }
    std::vector<Painted> colors;
    colors.reserve(count);
    for (; !rest.empty(); rest = rest.subspan(kPaintedChannels)) {
        const auto channel = [&rest](size_t c) { return static_cast<float>(rest[c]) / kShownByte; };
        colors.push_back({{channel(0), channel(1), channel(2)}, channel(kAlphaAt)});
    }
    return colors;
}

} // namespace df::level
