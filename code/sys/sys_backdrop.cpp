// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_backdrop.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>

namespace dfs::sys {
namespace {
/** The share of the menu picture that fades out at each edge, so it leaves no border. */
constexpr float kFeather = 0.035f;
/** A widescreen picture a hair wider than 4 by 3, from whole pixels, is the same shape. */
constexpr float kSameShape = 1.005f;
constexpr size_t kCellVertices = 6;
constexpr uint32_t kAllChannels = 0xFu;
constexpr size_t kCellCorners = 4;
constexpr uint32_t kOpaqueBlack = 0xFF000000u;
constexpr float kByteMax = 255.0f;

/** The width of the console picture, and the cells its wave grid has across and down it. */
constexpr float kGuestWidth = 640.0f;
constexpr float kColumns = 15.0f, kRows = 7.0f;
/** The grid reaches this many amplitudes past the picture, as each wave adds two sines. */
constexpr float kReach = 2.0f;
/** The console vertex colors are of 128 for full. */
constexpr float kFullColor = 128.0f;
/** The radians a second that the x and y waves of both layers turn. */
constexpr float kSpeedXX = 1.0f, kSpeedXY = 0.7f, kSpeedYX = 1.5f, kSpeedYY = 0.9f;
/** The wave clock repeats after this many seconds, since every speed is a tenth of a whole one. */
constexpr double kWaveLoopSeconds = 20.0 * std::numbers::pi;
/** The scroll of each layer in texture sizes a second: the 0.0008 and 0.00035 that
 *  frontfxBgTick adds on each of its sixty ticks a second. */
constexpr double kLowerScrollPerSecond = 0.048, kUpperScrollPerSecond = 0.021;
constexpr double kMsPerSecond = 1000.0;
/** The sideways offset of the lower layer that frontfxBgTick sets. */
constexpr float kLowerOffset = 0.2f;

/** What frontfxBgGfx gives one layer. */
struct Layer {
    uint32_t colour; /**< Red in the top byte. */
    int repeat_x, repeat_y;
    float xx, xy, yx, yy;
    float amp_x, amp_y;
};
/** The vertex colors of both layers. */
constexpr uint32_t kLowerColourRgba = 0x1515256Fu, kUpperColourRgba = 0x1F1F2F5Fu;
/** The grid cells one texture copy of each layer spans across and down. */
constexpr int kLowerAcrossCells = 9, kLowerDownCells = 4;
constexpr int kUpperAcrossCells = 16, kUpperDownCells = 8;
/** The radians a pixel of the two waves of each layer, in the order of frontfxBgGfx. */
constexpr float kLowerXxRadians = 0.1f, kLowerXyRadians = 0.15f;
constexpr float kLowerYxRadians = 0.12f, kLowerYyRadians = 0.07f;
constexpr float kUpperXxRadians = 0.15f, kUpperXyRadians = 0.07f;
constexpr float kUpperYxRadians = 0.08f, kUpperYyRadians = 0.12f;
/** The amplitude of each wave of a layer in pixels. */
constexpr float kLowerAcrossPixels = 7.0f, kLowerDownPixels = 5.0f;
constexpr float kUpperAcrossPixels = 4.0f, kUpperDownPixels = 2.0f;
constexpr std::array<Layer, kCloudLayers> kLayers{{
    {kLowerColourRgba, kLowerAcrossCells, kLowerDownCells, kLowerXxRadians, kLowerXyRadians,
     kLowerYxRadians, kLowerYyRadians, kLowerAcrossPixels, kLowerDownPixels},
    {kUpperColourRgba, kUpperAcrossCells, kUpperDownCells, kUpperXxRadians, kUpperXyRadians,
     kUpperYxRadians, kUpperYyRadians, kUpperAcrossPixels, kUpperDownPixels},
}};
/** Where the channels lie in a console color, red on top, and in a texel. */
constexpr uint32_t kRedShiftBits = 24u, kGreenShiftBits = 16u, kBlueShiftBits = 8u;
constexpr uint32_t kByteMask = 0xFFu, kTexelAlphaShiftBits = 24u;

/** The two triangles of a cell given its corners row by row. */
void add_cell(std::vector<MoTechGpuVertex> &out,
              const std::array<MoTechGpuVertex, kCellCorners> &c) {
    const auto &[top_left, top_right, bottom_left, bottom_right] = c;
    out.insert(out.end(), {top_left, top_right, bottom_left, top_right, bottom_right, bottom_left});
}

/** A textured draw over the target, mixed with what lies below by its alpha. */
MoTechGpuPipeline mixed(uint32_t texture, bool linear, MoTechGpuWrap wrap) {
    MoTechGpuPipeline p{};
    p.space = MOTECH_GPU_SPACE_TARGET;
    p.one = 1.0f;
    p.color_mask = kAllChannels;
    p.blend = {1,
               MOTECH_GPU_BLEND_ADD,
               MOTECH_GPU_FACTOR_SOURCE_ALPHA,
               MOTECH_GPU_FACTOR_ONE_MINUS_SOURCE_ALPHA,
               0.0f,
               1.0f};
    p.textured = 1;
    p.sampler.texture = texture;
    p.sampler.linear = linear ? 1 : 0;
    p.sampler.wrap_u = p.sampler.wrap_v = wrap;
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

/** The menu picture as triangles that fade out at its edges. A woven picture takes every row from
 *  the texture of its field, the first list for the rows of the parity and the second for the
 *  others. */
std::array<std::vector<MoTechGpuVertex>, 2> picture(Rect dest, Weave weave) {
    std::array<std::vector<MoTechGpuVertex>, 2> out;
    const std::vector<float> down = breaks(weave.rows);
    const std::vector<float> across = breaks(0);
    for (size_t j = 0; j + 1 < down.size(); ++j) {
        const float top = down[j], bottom = down[j + 1];
        const bool woven = weave.rows > 0;
        const int row =
            woven
                ? std::min(static_cast<int>((top + bottom) * 0.5f * static_cast<float>(weave.rows)),
                           weave.rows - 1)
                : 0;
        const size_t field = woven && ((weave.first_row + row) & 1) != weave.parity ? 1 : 0;
        const float held =
            woven ? (static_cast<float>(row) + 0.5f) / static_cast<float>(weave.rows) : 0.0f;
        for (size_t i = 0; i + 1 < across.size(); ++i) {
            const auto at = [&](float u, float v) {
                MoTechGpuVertex c{};
                c.x = static_cast<float>(dest.x) + u * static_cast<float>(dest.w);
                c.y = static_cast<float>(dest.y) + v * static_cast<float>(dest.h);
                c.w = c.q = c.r = c.g = c.b = 1.0f;
                c.a = edge_fade(u) * edge_fade(v);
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

/** What the menu picture of one show is taken from. */
struct Picture {
    const GpuDisplay &display;
    Rect part;   /**< The part of the display target that is shown. */
    bool woven;  /**< Whether the rows come from two fields. */
    bool linear; /**< Whether the picture is filtered. */
};

/** Copies the fields of the picture to textures and adds the draws that lay it on the clouds. */
void add_picture(GpuList &list, std::vector<MoTechGpuDraw> &draws, const Picture &from, Rect dest) {
    const Rect part = from.part;
    list.create_texture(kBackdropField, {part.w, part.h}, 1);
    list.copy_target(from.display.target, kBackdropField, part);
    if (from.woven) {
        list.create_texture(kBackdropOtherField, {part.w, part.h}, 1);
        list.copy_target(from.display.other_field, kBackdropOtherField, part);
    }
    const Weave weave{from.woven ? part.h : 0, part.y, from.display.parity & 1};
    const auto halves = picture(dest, weave);
    const std::array textures{kBackdropField, kBackdropOtherField};
    for (size_t i = 0; i < halves.size(); ++i) {
        if (!halves[i].empty()) {
            draws.push_back({mixed(textures[i], from.linear, MOTECH_GPU_WRAP_CLAMP),
                             list.add_vertices(halves[i]),
                             static_cast<uint32_t>(halves[i].size())});
        }
    }
}

/** Says whether the display has a picture to lay on the clouds. */
bool has_picture(const GpuDisplay &display, Presentation placement) {
    const bool wanted =
        placement.backdrop == Backdrop::Behind || placement.backdrop == Backdrop::Around;
    const bool named = display.target != MOTECH_GPU_NO_NAME;
    const bool sized = display.source.w > 0 && display.source.h > 0;
    return wanted && named && sized;
}

/** The names of the two layer textures on the device. */
constexpr std::array<uint32_t, kCloudLayers> kCloudNames{kBackdropClouds, kBackdropCloudsUpper};

/** Puts the layers on the device, over those of another pair. */
void upload_clouds(GpuList &list, const CloudPair &clouds, bool replace) {
    for (size_t i = 0; i < kCloudLayers; ++i) {
        const CloudTexture &layer = clouds[i];
        const Size size{layer.width, layer.height};
        if (replace) {
            list.destroy_texture(kCloudNames[i]);
        }
        list.create_texture(kCloudNames[i], size, 1);
        list.upload_texture(kCloudNames[i], 0, size, layer.texels);
    }
}

// The made smoke.

/** The side of a made layer, a power of two. */
constexpr int kSmokeSide = 256;
/** The lattice cells a layer has across, and how often each finer size doubles them. */
constexpr int kSmokeCells = 8;
constexpr int kSmokeOctaves = 4;
/** The widest lattice, which the finest size reaches. */
constexpr int kSmokeLattice = kSmokeCells << (kSmokeOctaves - 1);
/** How far the broad noise bends the fine noise, in lattice cells of the broadest size. */
constexpr float kSwirl = 1.2f;
/** The share of a layer that its thin wisps add. */
constexpr float kWispShare = 0.3f;
/** How alpha spreads over a made layer: the alpha below which each share of the texels lies, much
 *  like the disc clouds, with deep troughs and crests a little past full. */
struct Spread {
    float share, alpha;
};
constexpr float kTroughShare = 0.2f, kMiddleShare = 0.5f, kUpperShare = 0.75f;
constexpr float kHighShare = 0.9f, kCrestShare = 0.98f;
constexpr float kTroughAlpha = 2.0f, kMiddleAlpha = 40.0f, kUpperAlpha = 80.0f;
constexpr float kHighAlpha = 112.0f, kCrestAlpha = 144.0f, kPeakAlpha = 180.0f;
constexpr std::array<Spread, 7> kSpread{{{0.0f, 0.0f},
                                         {kTroughShare, kTroughAlpha},
                                         {kMiddleShare, kMiddleAlpha},
                                         {kUpperShare, kUpperAlpha},
                                         {kHighShare, kHighAlpha},
                                         {kCrestShare, kCrestAlpha},
                                         {1.0f, kPeakAlpha}}};
/** The share of the weight of one size of noise that the next finer size takes. */
constexpr float kOctaveWeightShare = 0.55f;
/** The slope of the ease curve 3t^2 - 2t^3. */
constexpr float kEaseSlope = 3.0f;
/** The seeds of the two made layers. */
constexpr uint32_t kLowerSeed = 1u, kUpperSeed = 11u;
constexpr uint32_t kWhiteRgb = 0x00FFFFFFu;
constexpr uint32_t kHashAcross = 0x8da6b343u, kHashDown = 0xd8163841u, kHashSeed = 0xcb1ab31fu;
constexpr uint32_t kHashStir = 0x5bd1e995u;
constexpr uint32_t kHashStirShiftBits = 13u, kHashFoldShiftBits = 15u;
constexpr uint32_t kValueMask = 0xFFFFu;
constexpr float kValueLevels = 65535.0f;

/** A value for every point of a repeating lattice. */
using Lattice = std::array<float, size_t{kSmokeLattice} * kSmokeLattice>;
/** A fixed value from 0 to 1 for every point, which the seed picks. */
Lattice make_lattice(uint32_t seed) {
    Lattice out{};
    for (uint32_t y = 0; y < kSmokeLattice; ++y) {
        for (uint32_t x = 0; x < kSmokeLattice; ++x) {
            uint32_t h = x * kHashAcross ^ y * kHashDown ^ seed * kHashSeed;
            h = (h ^ (h >> kHashStirShiftBits)) * kHashStir;
            out[y * kSmokeLattice + x] =
                static_cast<float>((h ^ (h >> kHashFoldShiftBits)) & kValueMask) / kValueLevels;
        }
    }
    return out;
}

/** A share eased at both ends. */
float smooth(float t) {
    return t * t * (kEaseSlope - (kEaseSlope - 1.0f) * t);
}

/** Smooth noise that repeats every `cells` cells, which is a power of two. */
float noise(const Lattice &lattice, float x, float y, int cells) {
    const float fx = std::floor(x), fy = std::floor(y);
    const int mask = cells - 1;
    const int x0 = static_cast<int>(fx) & mask, y0 = static_cast<int>(fy) & mask;
    const int x1 = (x0 + 1) & mask, y1 = (y0 + 1) & mask;
    const float u = smooth(x - fx), v = smooth(y - fy);
    const auto at = [&](int i, int j) {
        return lattice[static_cast<size_t>(j) * kSmokeLattice + static_cast<size_t>(i)];
    };
    const float top = std::lerp(at(x0, y0), at(x1, y0), u);
    return std::lerp(top, std::lerp(at(x0, y1), at(x1, y1), u), v);
}

/** The alpha of a texel that has this share of the others below it. */
float spread_alpha(float share) {
    size_t i = 1;
    while (i + 1 < kSpread.size() && kSpread[i].share < share) {
        ++i;
    }
    const Spread &from = kSpread[i - 1], &to = kSpread[i];
    return std::lerp(from.alpha, to.alpha, (share - from.share) / (to.share - from.share));
}

/** One made layer: billows with dark troughs, bent by broad noise and laced with thin wisps. The
 *  place is in cells of the broadest size, and every term repeats with the layer. */
CloudTexture make_smoke(uint32_t seed) {
    const Lattice body = make_lattice(seed), across = make_lattice(seed + 1),
                  down = make_lattice(seed + 2);
    CloudTexture out{kSmokeSide, kSmokeSide,
                     std::vector<uint32_t>(size_t{kSmokeSide} * kSmokeSide)};
    constexpr float kStep = static_cast<float>(kSmokeCells) / kSmokeSide;
    std::vector<std::pair<float, size_t>> ranked;
    ranked.reserve(out.texels.size());
    for (int y = 0; y < kSmokeSide; ++y) {
        for (int x = 0; x < kSmokeSide; ++x) {
            const float px = static_cast<float>(x) * kStep, py = static_cast<float>(y) * kStep;
            const float bx = px + kSwirl * (noise(across, px, py, kSmokeCells) - 0.5f);
            const float by = py + kSwirl * (noise(down, px, py, kSmokeCells) - 0.5f);
            float sum = 0.0f, wisp = 0.0f, weight = 0.5f, total = 0.0f;
            for (int octave = 0; octave < kSmokeOctaves; ++octave) {
                const int grow = 1 << octave;
                const float n = noise(body, bx * static_cast<float>(grow),
                                      by * static_cast<float>(grow), kSmokeCells * grow);
                sum += weight * n;
                const float ridge = 1.0f - std::fabs(2.0f * n - 1.0f);
                wisp += weight * ridge * ridge * ridge;
                total += weight;
                weight *= kOctaveWeightShare;
            }
            const float level = (sum * (1.0f - kWispShare) + wisp * kWispShare) / total;
            ranked.emplace_back(level, ranked.size());
        }
    }
    std::sort(ranked.begin(), ranked.end());
    for (size_t rank = 0; rank < ranked.size(); ++rank) {
        const float share = static_cast<float>(rank) / static_cast<float>(ranked.size() - 1);
        const auto alpha = static_cast<uint32_t>(std::lround(spread_alpha(share)));
        out.texels[ranked[rank].second] = kWhiteRgb | (alpha << kTexelAlphaShiftBits);
    }
    return out;
}

// The wave grid.

/** What every corner of one layer's grid is placed by. */
struct WaveGrid {
    const Layer &layer;
    Rect area;            /**< Where the console picture lies in the target. */
    float step_x, step_y; /**< The cells, in console pixels. */
    float scale_x, scale_y;
    float time, scroll_x, scroll_y;
    float half_texel_s, half_texel_t; /**< The console samples half a texel on. */
};

/** The corner of a column and a row, displaced by the two waves of its layer. */
MoTechGpuVertex wave_corner(const WaveGrid &grid, int column, int row) {
    const Layer &l = grid.layer;
    const float x = static_cast<float>(column) * grid.step_x - l.amp_x * kReach;
    const float y = static_cast<float>(row) * grid.step_y - l.amp_y * kReach;
    const float t = grid.time;
    const float dx =
        (std::sin(x * l.xx + t * kSpeedXX) + std::sin(y * l.yx + t * kSpeedYX)) * l.amp_x;
    const float dy =
        (std::sin(x * l.xy + t * kSpeedXY) + std::sin(y * l.yy + t * kSpeedYY)) * l.amp_y;
    const auto channel = [&](uint32_t shift) {
        return static_cast<float>((l.colour >> shift) & kByteMask) / kFullColor;
    };
    MoTechGpuVertex v{};
    v.x = static_cast<float>(grid.area.x) + (x + dx) * grid.scale_x;
    v.y = static_cast<float>(grid.area.y) + (y + dy) * grid.scale_y;
    v.w = v.q = 1.0f;
    v.r = channel(kRedShiftBits);
    v.g = channel(kGreenShiftBits);
    v.b = channel(kBlueShiftBits);
    v.a = channel(0u);
    v.s = static_cast<float>(column) / static_cast<float>(l.repeat_x) + grid.scroll_x +
          grid.half_texel_s;
    v.t = static_cast<float>(row) / static_cast<float>(l.repeat_y) + grid.scroll_y +
          grid.half_texel_t;
    return v;
}
} // namespace

const CloudPair &smoke_layers() {
    static const CloudPair layers{make_smoke(kLowerSeed), make_smoke(kUpperSeed)};
    return layers;
}

CloudPhase phase_at(uint64_t ms, int field_height) {
    const auto t = static_cast<double>(ms);
    CloudPhase at;
    at.time = static_cast<float>(std::fmod(t / kMsPerSecond, kWaveLoopSeconds));
    at.scroll_x1 = kLowerOffset;
    at.scroll_y1 = static_cast<float>(std::fmod(t / kMsPerSecond * kLowerScrollPerSecond, 1.0));
    at.scroll_y2 = static_cast<float>(std::fmod(t / kMsPerSecond * kUpperScrollPerSecond, 1.0));
    at.field_height = field_height;
    return at;
}

std::vector<MoTechGpuVertex> wave_mesh(size_t layer, Size size, Rect picture_area,
                                       const CloudPhase &at, const CloudTexture &texture) {
    std::vector<MoTechGpuVertex> out;
    const bool sized = size.w > 0 && size.h > 0;
    const bool placed = picture_area.w > 0 && picture_area.h > 0;
    const bool textured = texture.width > 0 && texture.height > 0 && at.field_height > 0;
    if (!(sized && placed && textured)) {
        return out;
    }
    const Layer &l = kLayers.at(layer);
    const auto lines = static_cast<float>(at.field_height);
    const float sx = static_cast<float>(picture_area.w) / kGuestWidth;
    const float sy = static_cast<float>(picture_area.h) / lines;
    const float step_x = (kGuestWidth + l.amp_x * 2.0f * kReach) / kColumns;
    const float step_y = (lines + l.amp_y * 2.0f * kReach) / kRows;
    // The grid of the console starts two amplitudes before the picture. It goes on both ways until
    // no displaced corner can uncover the output.
    const float left = -static_cast<float>(picture_area.x) / sx;
    const float top = -static_cast<float>(picture_area.y) / sy;
    const float right = static_cast<float>(size.w - picture_area.x) / sx;
    const float bottom = static_cast<float>(size.h - picture_area.y) / sy;
    const int i0 = static_cast<int>(std::floor(left / step_x));
    const int j0 = static_cast<int>(std::floor(top / step_y));
    const int i1 = static_cast<int>(std::ceil((right + l.amp_x * 2.0f * kReach) / step_x));
    const int j1 = static_cast<int>(std::ceil((bottom + l.amp_y * 2.0f * kReach) / step_y));
    const bool lower = layer == 0;
    const float scroll_x = lower ? at.scroll_x1 : at.scroll_x2;
    const float scroll_y = lower ? at.scroll_y1 : at.scroll_y2;
    const WaveGrid grid{l,
                        picture_area,
                        step_x,
                        step_y,
                        sx,
                        sy,
                        at.time,
                        scroll_x,
                        scroll_y,
                        0.5f / static_cast<float>(texture.width),
                        0.5f / static_cast<float>(texture.height)};
    out.reserve(static_cast<size_t>(i1 - i0) * static_cast<size_t>(j1 - j0) * kCellVertices);
    for (int j = j0; j < j1; ++j) {
        for (int i = i0; i < i1; ++i) {
            add_cell(out, {wave_corner(grid, i, j), wave_corner(grid, i + 1, j),
                           wave_corner(grid, i, j + 1), wave_corner(grid, i + 1, j + 1)});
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
    // Texel alpha keeps the console units, where full is 128.
    const CloudPair &clouds = placement.clouds ? *placement.clouds : smoke_layers();
    if (clouds_ != &clouds) {
        upload_clouds(list, clouds, clouds_ != nullptr);
    }
    std::vector<MoTechGpuDraw> draws;
    const Rect area = fit_output(size, false);
    for (size_t i = 0; i < kCloudLayers; ++i) {
        const auto mesh = wave_mesh(i, size, area, placement.clouds_at, clouds[i]);
        auto pipeline = mixed(kCloudNames[i], true, MOTECH_GPU_WRAP_REPEAT);
        pipeline.sampler.alpha_from_texture = 1;
        pipeline.one = kCloudFullAlpha / kByteMax;
        draws.push_back({pipeline, list.add_vertices(mesh), static_cast<uint32_t>(mesh.size())});
    }
    const bool pictured = has_picture(display, placement);
    const bool woven = pictured && display.other_field != MOTECH_GPU_NO_NAME;
    if (pictured) {
        // Behind keeps the 4 by 3 menu of a wallpaper page, and Around keeps the whole frame.
        const bool whole = placement.backdrop == Backdrop::Around;
        const Rect placed = fit_output(output, placement.widescreen);
        const Rect part = whole ? display.source : menu_part(display.source, {placed.w, placed.h});
        const Rect dest = fit_output(size, whole && placement.widescreen);
        add_picture(list, draws, {display, part, woven, placement.linear}, dest);
    }
    MoTechGpuPassCommand pass{};
    pass.color = kBackdropTarget;
    pass.clears_color = 1;
    pass.clear_color = kOpaqueBlack;
    list.pass(pass, draws);
    if (pictured) {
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
    clouds_ = &clouds;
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
