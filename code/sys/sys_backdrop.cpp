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
constexpr size_t kCellCorners = 4;
/** The multipliers and shifts that scatter the lattice points, and the levels of one value. */
constexpr uint32_t kHashAcross = 0x8da6b343u, kHashDown = 0xd8163841u, kHashThrough = 0xcb1ab31fu;
constexpr uint32_t kHashStir = 0x5bd1e995u;
constexpr uint32_t kHashStirShiftBits = 13u, kHashFoldShiftBits = 15u;
constexpr uint32_t kValueMask = 0xFFFFu;
constexpr float kValueLevels = 65535.0f;
/** The slope of the ease curve 3t^2 - 2t^3. */
constexpr float kEaseSlope = 3.0f;
/** Where the second and third noise fields are read, apart from the first. */
constexpr float kBendShiftAcross = 5.2f, kBendShiftDown = 1.3f;
constexpr float kVeinShiftAcross = 8.3f, kVeinShiftDown = 2.8f;
/** The noise levels between which the purple and the teal come in. */
constexpr float kPurpleLowLevel = 0.36f, kPurpleHighLevel = 0.70f;
constexpr float kTealLowLevel = 0.48f, kTealHighLevel = 0.76f;
constexpr float kTealShare = 0.85f;

/** A color as levels from 0 to 1. */
struct Color {
    float r, g, b;
};
/** The channel levels of the three colors of the mist. */
constexpr float kDeepRedLevel = 0.030f, kDeepGreenLevel = 0.018f, kDeepBlueLevel = 0.075f;
constexpr float kPurpleRedLevel = 0.255f, kPurpleGreenLevel = 0.085f, kPurpleBlueLevel = 0.430f;
constexpr float kTealRedLevel = 0.015f, kTealGreenLevel = 0.300f, kTealBlueLevel = 0.345f;
constexpr Color kDeep{kDeepRedLevel, kDeepGreenLevel, kDeepBlueLevel};
constexpr Color kPurple{kPurpleRedLevel, kPurpleGreenLevel, kPurpleBlueLevel};
constexpr Color kTeal{kTealRedLevel, kTealGreenLevel, kTealBlueLevel};

/** A fixed value from 0 to 1 for one lattice point. */
float lattice(int x, int y, int z) {
    uint32_t h = static_cast<uint32_t>(x & kLatticeMask) * kHashAcross ^
                 static_cast<uint32_t>(y & kLatticeMask) * kHashDown ^
                 static_cast<uint32_t>(z & kLatticeMask) * kHashThrough;
    h = (h ^ (h >> kHashStirShiftBits)) * kHashStir;
    return static_cast<float>((h ^ (h >> kHashFoldShiftBits)) & kValueMask) / kValueLevels;
}

/** The value at a share of the way from a to b. */
float mix(float a, float b, float t) {
    return a + (b - a) * t;
}

/** A share eased at both ends. */
float smooth(float t) {
    return t * t * (kEaseSlope - (kEaseSlope - 1.0f) * t);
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

/** The color at a share of the way from a to b. */
Color blend(Color a, Color b, float t) {
    return {mix(a.r, b.r, t), mix(a.g, b.g, t), mix(a.b, b.b, t)};
}

/** The color of the mist at a place, in feature units, and a time in lattice steps. */
Color mist_at(float x, float y, float z) {
    const float qx = fbm(x, y, z) - 0.5f;
    const float qy = fbm(x + kBendShiftAcross, y + kBendShiftDown, z) - 0.5f;
    const float body = fbm(x + kSwirl * qx * 2.0f, y + kSwirl * qy * 2.0f, z);
    const float vein = fbm(x - kSwirl * qy * 2.0f + kVeinShiftAcross,
                           y + kSwirl * qx * 2.0f + kVeinShiftDown, z);
    const Color purple = blend(kDeep, kPurple, ramp(kPurpleLowLevel, kPurpleHighLevel, body));
    return blend(purple, kTeal, kTealShare * ramp(kTealLowLevel, kTealHighLevel, vein));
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
void add_cell(std::vector<MoTechGpuVertex> &out,
              const std::array<MoTechGpuVertex, kCellCorners> &c) {
    const auto &[top_left, top_right, bottom_left, bottom_right] = c;
    out.insert(out.end(),
               {top_left, top_right, bottom_left, top_right, bottom_right, bottom_left});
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

namespace {
/** What the menu picture of one show is taken from. */
struct Picture {
    const GpuDisplay &display;
    Rect part;   /**< The part of the display target that is shown. */
    bool woven;  /**< Whether the rows come from two fields. */
    bool linear; /**< Whether the picture is filtered. */
};

/** Copies the fields of the picture to textures and adds the draws that lay it on the mist. */
void add_picture(GpuList &list, std::vector<MoTechGpuDraw> &draws, const Picture &from,
                 Size target) {
    const Rect part = from.part;
    list.create_texture(kBackdropField, {part.w, part.h}, 1);
    list.copy_target(from.display.target, kBackdropField, part);
    if (from.woven) {
        list.create_texture(kBackdropOtherField, {part.w, part.h}, 1);
        list.copy_target(from.display.other_field, kBackdropOtherField, part);
    }
    const Weave weave{from.woven ? part.h : 0, part.y, from.display.parity & 1};
    const auto halves = picture(fit_output(target, false), weave);
    const std::array textures{kBackdropField, kBackdropOtherField};
    for (size_t i = 0; i < halves.size(); ++i) {
        if (!halves[i].empty()) {
            draws.push_back({added(textures[i], from.linear), list.add_vertices(halves[i]),
                             static_cast<uint32_t>(halves[i].size())});
        }
    }
}

/** Says whether the display has a picture to lay on the mist. */
bool has_picture(const GpuDisplay &display, Presentation placement) {
    const bool wanted = placement.backdrop == Backdrop::Behind;
    const bool named = display.target != MOTECH_GPU_NO_NAME;
    const bool sized = display.source.w > 0 && display.source.h > 0;
    return wanted && named && sized;
}
} // namespace

Size BackdropCache::compose(const MoTechGpuApi &device, const GpuDisplay &display, Size output,
                            Presentation placement) {
    const Scale scale = fit_scale({}, output, gpu_surface_side());
    const Size size{static_cast<int>(scale.edge(output.w)), static_cast<int>(scale.edge(output.h))};
    GpuList list;
    if (target_.w == 0) {
        list.create_target(kBackdropTarget, size, false);
    } else if (target_.w != size.w || target_.h != size.h) {
        list.resize_target(kBackdropTarget, size);
    }
    const std::vector<MoTechGpuVertex> mist = mist_mesh(size, placement.backdrop_ms);
    std::vector<MoTechGpuDraw> draws{
        {solid(), list.add_vertices(mist), static_cast<uint32_t>(mist.size())}};
    const bool behind = has_picture(display, placement);
    const bool woven = behind && display.other_field != MOTECH_GPU_NO_NAME;
    if (behind) {
        const Rect placed = fit_output(output, placement.widescreen);
        const Rect part = menu_part(display.source, {placed.w, placed.h});
        add_picture(list, draws, {display, part, woven, placement.linear}, size);
    }
    MoTechGpuPassCommand pass{};
    pass.color = kBackdropTarget;
    list.pass(pass, draws);
    if (behind) {
        list.destroy_texture(kBackdropField);
    }
    if (woven) {
        list.destroy_texture(kBackdropOtherField);
    }
    const MoTechGpuList table = list.table();
    if (device.replay(device.self, &table) != MOTECH_OK) {
        throw std::runtime_error(std::string("The GPU could not compose the backdrop: ") +
                                 device.error(device.self));
    }
    target_ = size;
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
