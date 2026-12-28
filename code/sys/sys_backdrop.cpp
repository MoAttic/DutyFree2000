// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_backdrop.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <string>

namespace dfs::sys {
namespace {
/** The mesh cells along the shorter side of the output. The mist is soft, so this is fine enough. */
constexpr int kCellsAcross = 32;
/** How many mist features lie along the shorter side. */
constexpr float kFeatures = 2.6f;
/** Lattice steps the mist takes through time each second. */
constexpr float kDriftPerSecond = 0.125f;
constexpr int kOctaves = 3;
/** The noise lattice repeats after this many steps, which also closes the time loop. */
constexpr int kLatticeMask = 255;
/** How far the noise bends its own coordinates, which makes the swirl. */
constexpr float kSwirl = 1.7f;
/** The share of the menu picture that fades out at each edge, so it leaves no border. */
constexpr float kFeather = 0.035f;
/** A widescreen picture a hair wider than 4 by 3, from whole pixels, is the same shape. */
constexpr float kSameShape = 1.005f;
constexpr size_t kCellVertices = 6;
constexpr uint32_t kAllChannels = 0xFu;
constexpr float kMsPerSecond = 1000.0f;

struct Color {
    float r, g, b;
};
constexpr Color kDeep{0.030f, 0.018f, 0.075f};
constexpr Color kPurple{0.255f, 0.085f, 0.430f};
constexpr Color kTeal{0.015f, 0.300f, 0.345f};

/** A fixed value from 0 to 1 for one lattice point. */
float lattice(int x, int y, int z) {
    uint32_t h = static_cast<uint32_t>(x & kLatticeMask) * 0x8da6b343u ^
                 static_cast<uint32_t>(y & kLatticeMask) * 0xd8163841u ^
                 static_cast<uint32_t>(z & kLatticeMask) * 0xcb1ab31fu;
    h = (h ^ (h >> 13u)) * 0x5bd1e995u;
    return static_cast<float>((h ^ (h >> 15u)) & 0xFFFFu) / 65535.0f;
}

float mix(float a, float b, float t) {
    return a + (b - a) * t;
}

float smooth(float t) {
    return t * t * (3.0f - 2.0f * t);
}

/** Smooth noise between the lattice points. */
float noise(float x, float y, float z) {
    const float fx = std::floor(x), fy = std::floor(y), fz = std::floor(z);
    const int ix = static_cast<int>(fx), iy = static_cast<int>(fy), iz = static_cast<int>(fz);
    const float u = smooth(x - fx), v = smooth(y - fy), w = smooth(z - fz);
    const auto plane = [&](int k) {
        return mix(mix(lattice(ix, iy, k), lattice(ix + 1, iy, k), u),
                   mix(lattice(ix, iy + 1, k), lattice(ix + 1, iy + 1, k), u), v);
    };
    return mix(plane(iz), plane(iz + 1), w);
}

/** Noise of several sizes, from 0 to 1. */
float fbm(float x, float y, float z) {
    float sum = 0.0f, weight = 0.5f, total = 0.0f;
    for (int octave = 0; octave < kOctaves; ++octave) {
        const auto grow = static_cast<float>(1 << octave);
        sum += weight * noise(x * grow, y * grow, z * grow);
        total += weight;
        weight *= 0.5f;
    }
    return sum / total;
}

/** How far value stands from low to high, eased, 0 to 1. */
float ramp(float low, float high, float value) {
    return smooth(std::clamp((value - low) / (high - low), 0.0f, 1.0f));
}

Color blend(Color a, Color b, float t) {
    return {mix(a.r, b.r, t), mix(a.g, b.g, t), mix(a.b, b.b, t)};
}

/** The color of the mist at a place, in feature units, and a time in lattice steps. */
Color mist_at(float x, float y, float z) {
    const float qx = fbm(x, y, z) - 0.5f;
    const float qy = fbm(x + 5.2f, y + 1.3f, z) - 0.5f;
    const float body = fbm(x + kSwirl * qx * 2.0f, y + kSwirl * qy * 2.0f, z);
    const float vein = fbm(x - kSwirl * qy * 2.0f + 8.3f, y + kSwirl * qx * 2.0f + 2.8f, z);
    const Color purple = blend(kDeep, kPurple, ramp(0.36f, 0.70f, body));
    return blend(purple, kTeal, 0.85f * ramp(0.48f, 0.76f, vein));
}

/** A corner in target space. */
MoTechGpuVertex corner(float x, float y, Color c) {
    MoTechGpuVertex v{};
    v.x = x;
    v.y = y;
    v.w = v.q = v.a = 1.0f;
    v.r = c.r;
    v.g = c.g;
    v.b = c.b;
    return v;
}

/** The two triangles of a cell given its corners row by row. */
void add_cell(std::vector<MoTechGpuVertex> &out, const std::array<MoTechGpuVertex, 4> &c) {
    out.insert(out.end(), {c[0], c[1], c[2], c[1], c[3], c[2]});
}

/** The pipeline of an untextured, unblended draw over the whole target. */
MoTechGpuPipeline solid() {
    MoTechGpuPipeline p{};
    p.space = MOTECH_GPU_SPACE_TARGET;
    p.one = 1.0f;
    p.color_mask = kAllChannels;
    p.force_alpha = 1;
    return p;
}

/** Adds the texture to what lies below, so black leaves the mist as it is. */
MoTechGpuPipeline added(uint32_t texture, bool linear) {
    MoTechGpuPipeline p = solid();
    p.blend = {1, MOTECH_GPU_BLEND_ADD, MOTECH_GPU_FACTOR_ONE, MOTECH_GPU_FACTOR_ONE, 0.0f, 1.0f};
    p.textured = 1;
    p.sampler.texture = texture;
    p.sampler.linear = linear ? 1 : 0;
    p.sampler.wrap_u = p.sampler.wrap_v = MOTECH_GPU_WRAP_CLAMP;
    p.sampler.function = MOTECH_GPU_TEX_MODULATE;
    p.sampler.uv_scale = 1.0f;
    return p;
}

/** How bright the picture is at a share across one side, fading at both edges. */
float edge_fade(float share) {
    return std::clamp(std::min(share, 1.0f - share) / kFeather, 0.0f, 1.0f);
}

/** The shares along a side where its mesh breaks: the fades, and every row of a woven picture. */
std::vector<float> breaks(int rows) {
    std::vector<float> at{0.0f, kFeather, 1.0f - kFeather, 1.0f};
    for (int row = 1; row < rows; ++row) {
        at.push_back(static_cast<float>(row) / static_cast<float>(rows));
    }
    std::sort(at.begin(), at.end());
    at.erase(std::unique(at.begin(), at.end()), at.end());
    return at;
}

/** How the rows of a woven picture pick their field. No rows means the picture is not woven. */
struct Weave {
    int rows = 0, first_row = 0, parity = 0;
};

/** The menu picture as triangles. A woven picture takes every row from the texture of its field,
 *  the first list for the rows of the parity and the second for the others. */
std::array<std::vector<MoTechGpuVertex>, 2> picture(Rect dest, Weave weave) {
    std::array<std::vector<MoTechGpuVertex>, 2> out;
    const std::vector<float> down = breaks(weave.rows);
    const std::vector<float> across = breaks(0);
    for (size_t j = 0; j + 1 < down.size(); ++j) {
        const float top = down[j], bottom = down[j + 1];
        const bool woven = weave.rows > 0;
        const int row =
            woven ? std::min(static_cast<int>((top + bottom) * 0.5f * static_cast<float>(weave.rows)),
                             weave.rows - 1)
                  : 0;
        const size_t field = woven && ((weave.first_row + row) & 1) != weave.parity ? 1 : 0;
        const float held =
            woven ? (static_cast<float>(row) + 0.5f) / static_cast<float>(weave.rows) : 0.0f;
        for (size_t i = 0; i + 1 < across.size(); ++i) {
            const auto at = [&](float u, float v) {
                const float level = edge_fade(u) * edge_fade(v);
                auto c = corner(static_cast<float>(dest.x) + u * static_cast<float>(dest.w),
                                static_cast<float>(dest.y) + v * static_cast<float>(dest.h),
                                {level, level, level});
                c.s = u;
                c.t = woven ? held : v;
                return c;
            };
            add_cell(out[field], {at(across[i], top), at(across[i + 1], top), at(across[i], bottom),
                                  at(across[i + 1], bottom)});
        }
    }
    return out;
}
} // namespace

std::vector<MoTechGpuVertex> mist_mesh(Size size, uint32_t ms) {
    std::vector<MoTechGpuVertex> out;
    if (size.w < 1 || size.h < 1) {
        return out;
    }
    const int shorter = std::min(size.w, size.h);
    const int cell = std::max(1, (shorter + kCellsAcross - 1) / kCellsAcross);
    const int columns = (size.w + cell - 1) / cell, rows = (size.h + cell - 1) / cell;
    const float z = static_cast<float>(ms % kMistLoopMs) / kMsPerSecond * kDriftPerSecond;
    const float unit = kFeatures / static_cast<float>(shorter);
    std::vector<MoTechGpuVertex> points;
    points.reserve(static_cast<size_t>(columns + 1) * static_cast<size_t>(rows + 1));
    for (int j = 0; j <= rows; ++j) {
        for (int i = 0; i <= columns; ++i) {
            const auto x = static_cast<float>(std::min(i * cell, size.w));
            const auto y = static_cast<float>(std::min(j * cell, size.h));
            points.push_back(corner(x, y, mist_at(x * unit, y * unit, z)));
        }
    }
    out.reserve(static_cast<size_t>(columns) * static_cast<size_t>(rows) * kCellVertices);
    const auto stride = static_cast<size_t>(columns) + 1;
    for (int j = 0; j < rows; ++j) {
        for (int i = 0; i < columns; ++i) {
            const size_t top = static_cast<size_t>(j) * stride + static_cast<size_t>(i);
            const size_t bottom = top + stride;
            add_cell(out, {points[top], points[top + 1], points[bottom], points[bottom + 1]});
        }
    }
    return out;
}

Rect menu_part(Rect source, Size placed) {
    if (placed.w < 1 || placed.h < 1) {
        return source;
    }
    const float wider = static_cast<float>(placed.w) / static_cast<float>(placed.h) / kBaseAspect;
    if (wider <= kSameShape) {
        return source;
    }
    const int width =
        std::max(1, static_cast<int>(std::lround(static_cast<float>(source.w) / wider)));
    return {source.x + (source.w - width) / 2, source.y, width, source.h};
}

Size compose_backdrop(const MoTechGpuApi &device, BackdropCache &cache, const GpuDisplay &display,
                      Rect source, Size output, Presentation placement) {
    const Scale scale = fit_scale({}, output, gpu_surface_side());
    const Size size{static_cast<int>(scale.edge(output.w)), static_cast<int>(scale.edge(output.h))};
    GpuList list;
    if (cache.target.w == 0) {
        list.create_target(kBackdropTarget, size, false);
    } else if (cache.target.w != size.w || cache.target.h != size.h) {
        list.resize_target(kBackdropTarget, size);
    }
    const std::vector<MoTechGpuVertex> mist = mist_mesh(size, placement.backdrop_ms);
    std::vector<MoTechGpuDraw> draws{
        {solid(), list.add_vertices(mist), static_cast<uint32_t>(mist.size())}};
    const bool behind = placement.backdrop == Backdrop::Behind &&
                        display.target != MOTECH_GPU_NO_NAME && source.w > 0 && source.h > 0;
    const bool woven = behind && display.other_field != MOTECH_GPU_NO_NAME;
    if (behind) {
        const Rect placed = fit_output(output, placement.widescreen);
        const Rect part = menu_part(source, {placed.w, placed.h});
        list.create_texture(kBackdropField, {part.w, part.h}, 1);
        list.copy_target(display.target, kBackdropField, part);
        if (woven) {
            list.create_texture(kBackdropOtherField, {part.w, part.h}, 1);
            list.copy_target(display.other_field, kBackdropOtherField, part);
        }
        const Weave weave{woven ? part.h : 0, part.y, display.parity & 1};
        const auto halves = picture(fit_output(size, false), weave);
        const std::array textures{kBackdropField, kBackdropOtherField};
        for (size_t i = 0; i < halves.size(); ++i) {
            if (!halves[i].empty()) {
                draws.push_back({added(textures[i], placement.linear),
                                 list.add_vertices(halves[i]),
                                 static_cast<uint32_t>(halves[i].size())});
            }
        }
    }
    MoTechGpuPassCommand pass{};
    pass.color = kBackdropTarget;
    list.pass(pass, draws);
    if (behind) {
        list.destroy_texture(kBackdropField);
        if (woven) {
            list.destroy_texture(kBackdropOtherField);
        }
    }
    const MoTechGpuList table = list.table();
    if (device.replay(device.self, &table) != MOTECH_OK) {
        throw std::runtime_error(std::string("The GPU could not compose the backdrop: ") +
                                 device.error(device.self));
    }
    cache.target = size;
    return size;
}

OverlayFrame on_output(const OverlayFrame &overlay, Rect placed, Size output) {
    OverlayFrame out = overlay;
    if (overlay.design.w < 1 || overlay.design.h < 1) {
        return out;
    }
    const float sx = static_cast<float>(placed.w) / static_cast<float>(overlay.design.w);
    const float sy = static_cast<float>(placed.h) / static_cast<float>(overlay.design.h);
    for (OverlayRun &run : out.runs) {
        for (auto &q : run.quads) {
            q.x = static_cast<float>(placed.x) + q.x * sx;
            q.y = static_cast<float>(placed.y) + q.y * sy;
            q.width *= sx;
            q.height *= sy;
        }
        for (auto &v : run.vertices) {
            v.x = static_cast<float>(placed.x) + v.x * sx;
            v.y = static_cast<float>(placed.y) + v.y * sy;
        }
    }
    out.design = output;
    return out;
}
} // namespace dfs::sys
