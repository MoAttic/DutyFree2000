// SPDX-License-Identifier: GPL-3.0-or-later
#include "r_ui.h"
#include <algorithm>
#include <stdexcept>

namespace dfs::renderer {
namespace {
/** The PS2 pad button bits the options menu reads. */
constexpr unsigned kPadSelect = 1u << 0u;
constexpr unsigned kPadStart = 1u << 3u;
constexpr unsigned kPadUp = 1u << 4u;
constexpr unsigned kPadRight = 1u << 5u;
constexpr unsigned kPadDown = 1u << 6u;
constexpr unsigned kPadLeft = 1u << 7u;
constexpr unsigned kPadCircle = 1u << 13u;
constexpr unsigned kPadCross = 1u << 14u;
/** A stick below the low mark or above the high mark counts as a push. */
constexpr int kStickLow = 64;
constexpr int kStickHigh = 192;

/** The frame counter windows, in nanoseconds. */
constexpr uint64_t kFpsWindowNs = 500000000ULL;
constexpr uint64_t kFpsWarmupNs = 100000000ULL;
constexpr uint64_t kFpsPauseResetNs = 1000000000ULL;
constexpr uint64_t kNsPerSecond = 1000000000ULL;

/** The shift that lifts a registry epoch above the texture handle in a device cache key. */
constexpr unsigned kEpochShiftBits = 32;
/** The shifts that bring each channel of a 0xRRGGBBAA color down to the low byte. */
constexpr unsigned kRedShiftBits = 24;
constexpr unsigned kGreenShiftBits = 16;
constexpr unsigned kBlueShiftBits = 8;
/** The mask of one color channel and the value of its brightest level. */
constexpr uint32_t kChannelMask = 255u;
constexpr float kChannelLevels = 255.0f;

/** Tells whether a stick moved from at or above the mark to below it. */
bool crossed_below(int previous, int now, int mark) {
    return now < mark && previous >= mark;
}

/** Tells whether a stick moved from at or below the mark to above it. */
bool crossed_above(int previous, int now, int mark) {
    return now > mark && previous <= mark;
}

/** Computes the rounded frames per second over an elapsed time. */
uint32_t rate_over(uint64_t frames, uint64_t elapsed_ns) {
    return static_cast<uint32_t>((frames * kNsPerSecond + elapsed_ns / 2) / elapsed_ns);
}

/** What the sinks registered, kept so a frame does not hash an atlas again. Valid for one registry
 *  epoch. */
struct UiTextures {
    uint64_t epoch = 0;
    MaterialHandle fill = kNoMaterial;
    MaterialHandle font = kNoMaterial;
    MaterialHandle icons = kNoMaterial;
    sys::Size icons_size{};
};

/** Returns the texture cache, cleared when the registry was cleared since it was filled. */
UiTextures &textures() {
    static UiTextures cache;
    const uint64_t epoch = registry_epoch();
    if (cache.epoch != epoch) {
        cache = {epoch, kNoMaterial, kNoMaterial, kNoMaterial, {}};
    }
    return cache;
}

/** Keys a registry texture for the device cache by epoch and handle. */
uint64_t texture_key(TextureHandle handle) {
    return (registry_epoch() << kEpochShiftBits) | (uint64_t(handle) + 1);
}

/** Splits a 0xRRGGBBAA color into four channels of 0 to 1. */
void color_of(uint32_t rgba, float out[sys::kColorChannels]) {
    out[0] = float(rgba >> kRedShiftBits) / kChannelLevels;
    out[1] = float((rgba >> kGreenShiftBits) & kChannelMask) / kChannelLevels;
    out[2] = float((rgba >> kBlueShiftBits) & kChannelMask) / kChannelLevels;
    out[sys::kColorChannels - 1] = float(rgba & kChannelMask) / kChannelLevels;
}

/** Turns whole pixels into a MoTech rectangle. */
MoTechRect floats(const sys::Rect &rect) {
    return {float(rect.x), float(rect.y), float(rect.w), float(rect.h)};
}

/** The material of the MoTech font atlas, whose alpha is the distance field. Registers it once. */
MaterialHandle font_material() {
    auto &cache = textures();
    if (cache.font != kNoMaterial) {
        return cache.font;
    }
    constexpr uint32_t white = 0x00ffffffu;
    constexpr unsigned alpha_shift_bits = 24;
    const std::span<const uint8_t> field(motech_font_atlas(),
                                         size_t(MOTECH_FONT_ATLAS_W) * MOTECH_FONT_ATLAS_H);
    std::vector<uint32_t> texels(field.size());
    std::transform(field.begin(), field.end(), texels.begin(),
                   [](uint8_t d) { return white | (uint32_t(d) << alpha_shift_bits); });
    const auto atlas = register_texture(MOTECH_FONT_ATLAS_W, MOTECH_FONT_ATLAS_H, texels);
    if (atlas != kNoTexture) {
        cache.font =
            register_material({atlas, Blend::Alpha, Filter::Linear, Wrap::Clamp, false, false});
    }
    if (cache.font == kNoMaterial) {
        throw std::runtime_error("Cannot register the font");
    }
    return cache.font;
}

/** A quad placed by its edges with the texel rectangle it samples. */
struct Box {
    float x0, y0, x1, y1;
    float sx, sy, sw, sh;
};

/** Cuts a box to a clip rectangle, moving the source edges by the same share so the texels stay
 *  where they were. False when nothing is left. */
bool cut_to_clip(Box &box, const sys::Rect &clip) {
    const float fx = box.sw / (box.x1 - box.x0), fy = box.sh / (box.y1 - box.y0);
    const float cx0 = std::max(box.x0, float(clip.x)), cy0 = std::max(box.y0, float(clip.y));
    const float cx1 = std::min(box.x1, float(clip.x + clip.w));
    const float cy1 = std::min(box.y1, float(clip.y + clip.h));
    if (cx0 >= cx1 || cy0 >= cy1) {
        return false;
    }
    box.sx += (cx0 - box.x0) * fx;
    box.sy += (cy0 - box.y0) * fy;
    box.sw -= (cx0 - box.x0 + box.x1 - cx1) * fx;
    box.sh -= (cy0 - box.y0 + box.y1 - cy1) * fy;
    box.x0 = cx0, box.y0 = cy0, box.x1 = cx1, box.y1 = cy1;
    return true;
}

/** Converts one registry quad into an overlay quad, with texture coordinates when it has a
 *  texture. */
MoTechGpuOverlayQuad overlay_quad(const Quad &q, const Texture *tex) {
    MoTechGpuOverlayQuad out{};
    out.x = q.x, out.y = q.y, out.width = q.width, out.height = q.height;
    if (tex) {
        out.u0 = q.src_x / float(tex->width), out.v0 = q.src_y / float(tex->height);
        out.u1 = (q.src_x + q.src_width) / float(tex->width);
        out.v1 = (q.src_y + q.src_height) / float(tex->height);
    }
    std::copy(q.color, q.color + sys::kColorChannels, out.color);
    return out;
}

/** Builds the overlay run of one submitted draw. */
sys::OverlayRun overlay_run(const NativeDraw &native, const MaterialDef &def) {
    const Texture *tex = def.texture == kNoTexture ? nullptr : texture(def.texture);
    sys::OverlayRun run;
    if (tex) {
        run.key = texture_key(def.texture);
        run.texture_size = {int(tex->width), int(tex->height)};
        run.texels = tex->texels.data();
        run.linear = def.filter == Filter::Linear;
        if (native.material == textures().font) {
            run.field_spread = static_cast<float>(MOTECH_FONT_SDF_SPREAD);
        }
    }
    run.quads.reserve(native.quads.size());
    for (const Quad &q : native.quads) {
        run.quads.push_back(overlay_quad(q, tex));
    }
    return run;
}

FpsCounter g_counter;
uint64_t g_marks[2] = {0, 0};

/** Draws the options menu into the sink and restarts the frame counter. */
void draw_menu_overlay(OptionsMenu &menu, NativeQuadSink &sink, sys::Size size,
                       MoTechPromptFamily family, const std::optional<MoTechPointerPoint> &cursor) {
    g_counter.reset();
    const auto layout = menu_layout(menu.boxed(), menu.selected(), size.w, size.h);
    MenuRenderer{sink}.draw(menu, layout, family, cursor);
}

/** Draws the frame counter into the sink once it has a rate to show. */
void draw_fps_overlay(NativeQuadSink &sink, sys::Size size, uint64_t presented,
                      float safe_percent) {
    const uint32_t rate = g_counter.sample(sys::monotonic_ns(), presented);
    if (rate > 0) {
        MenuRenderer{sink}.fps_hud(size, rate, safe_percent);
    }
}
} // namespace

/** Decides the overlay: the menu wins, the counter shows only in gameplay. */
Overlay overlay(bool menu, bool fps, bool in_gameplay) {
    if (menu) {
        return Overlay::Menu;
    }
    return (fps && in_gameplay) ? Overlay::Fps : Overlay::None;
}

/** Maps a pad press or a stick push to the menu key it stands for. */
OptionsKey menu_key_from_native(uint16_t pressed, int prev_lx, int prev_ly, int lx, int ly) {
    if ((pressed & kPadUp) || crossed_below(prev_ly, ly, kStickLow)) {
        return OptionsKey::Up;
    }
    if ((pressed & kPadDown) || crossed_above(prev_ly, ly, kStickHigh)) {
        return OptionsKey::Down;
    }
    if ((pressed & kPadLeft) || crossed_below(prev_lx, lx, kStickLow)) {
        return OptionsKey::Left;
    }
    if ((pressed & kPadRight) || crossed_above(prev_lx, lx, kStickHigh)) {
        return OptionsKey::Right;
    }
    if (pressed & (kPadCross | kPadStart)) {
        return OptionsKey::Confirm;
    }
    if (pressed & (kPadCircle | kPadSelect)) {
        return OptionsKey::Back;
    }
    return OptionsKey::None;
}

/** Starts a counting window at now_ns from the swaps counted so far. */
void FpsCounter::restart_window(uint64_t now_ns, uint64_t presented) {
    window_start_ns = now_ns;
    last_ns = now_ns;
    window_start_presented = presented;
}

/** Returns the rate to show: the swaps of the last full window over its length, or the warm up
 *  estimate before the first window completes. */
uint32_t FpsCounter::sample(uint64_t now_ns, uint64_t presented) {
    if (window_start_ns == 0) {
        restart_window(now_ns, presented);
        return displayed;
    }
    if (now_ns <= last_ns) {
        return displayed;
    }
    if (now_ns - last_ns > kFpsPauseResetNs) {
        restart_window(now_ns, presented);
        return displayed;
    }
    last_ns = now_ns;
    const uint64_t swaps = presented - window_start_presented;
    const uint64_t elapsed = now_ns - window_start_ns;
    if (elapsed >= kFpsWindowNs) {
        displayed = rate_over(swaps, elapsed);
        restart_window(now_ns, presented);
    } else if (displayed == 0 && elapsed >= kFpsWarmupNs) {
        return rate_over(swaps, elapsed);
    }
    return displayed;
}

/** Forgets the window and the shown rate. */
void FpsCounter::reset() {
    window_start_ns = 0;
    last_ns = 0;
    window_start_presented = 0;
    displayed = 0;
}

/** Registers the prompt atlas and keeps its material and size. */
bool NativeQuadSink::use_icons(std::span<const uint32_t> texels, sys::Size size) {
    if (size.w <= 0 || size.h <= 0) {
        return false;
    }
    auto &cache = textures();
    const auto texture = register_texture(uint32_t(size.w), uint32_t(size.h), texels);
    if (texture == kNoTexture) {
        return false;
    }
    cache.icons =
        register_material({texture, Blend::Alpha, Filter::Nearest, Wrap::Clamp, false, false});
    cache.icons_size = size;
    return cache.icons != kNoMaterial;
}

/** Says whether the prompt atlas is registered. */
bool NativeQuadSink::icons_ready() const {
    return textures().icons != kNoMaterial;
}

/** Sets or removes the clip rectangle. */
void NativeQuadSink::clip(const sys::Rect *rect) {
    clipped_ = rect != nullptr;
    if (rect) {
        clip_ = *rect;
    }
}

/** Adds one quad to the current run, or starts a new run when the material changes. */
void NativeQuadSink::add(MaterialHandle material, const MoTechRect &dest, const Source &source,
                         const float color[sys::kColorChannels]) {
    if (material == kNoMaterial || dest.w <= 0 || dest.h <= 0) {
        return;
    }
    Box box{dest.x,   dest.y,   dest.x + dest.w, dest.y + dest.h,
            source.x, source.y, source.w,        source.h};
    if (clipped_ && !cut_to_clip(box, clip_)) {
        return;
    }
    Quad quad;
    quad.x = box.x0, quad.y = box.y0, quad.width = box.x1 - box.x0, quad.height = box.y1 - box.y0;
    quad.src_x = box.sx, quad.src_y = box.sy, quad.src_width = box.sw, quad.src_height = box.sh;
    std::copy(color, color + sys::kColorChannels, quad.color);
    if (runs_.empty() || runs_.back().mesh || runs_.back().material != material) {
        runs_.push_back({material, {}, {}});
    }
    runs_.back().quads.push_back(quad);
}

/** Adds a solid rectangle using the untextured fill material. */
void NativeQuadSink::fill(sys::Rect rect, uint32_t rgba) {
    auto &cache = textures();
    if (cache.fill == kNoMaterial) {
        cache.fill = register_material({kNoTexture, Blend::Alpha, Filter::Nearest});
    }
    float color[sys::kColorChannels];
    color_of(rgba, color);
    add(cache.fill, floats(rect), {0, 0, 0, 0}, color);
}

/** Adds a glyph quad sampled from the font atlas. */
void NativeQuadSink::glyph(const MoTechFontQuad &quad, uint32_t rgba) {
    constexpr auto atlas_w = static_cast<float>(MOTECH_FONT_ATLAS_W);
    constexpr auto atlas_h = static_cast<float>(MOTECH_FONT_ATLAS_H);
    float color[sys::kColorChannels];
    color_of(rgba, color);
    add(font_material(), {quad.x0, quad.y0, quad.x1 - quad.x0, quad.y1 - quad.y0},
        {quad.u0 * atlas_w, quad.v0 * atlas_h, (quad.u1 - quad.u0) * atlas_w,
         (quad.v1 - quad.v0) * atlas_h},
        color);
}

/** Adds a prompt icon quad sampled from the icon atlas. */
void NativeQuadSink::icon(sys::Rect source, sys::Rect dest) {
    const float white[sys::kColorChannels] = {1, 1, 1, 1};
    add(textures().icons, floats(dest),
        {float(source.x), float(source.y), float(source.w), float(source.h)}, white);
}

/** Keeps triangles as a run of their own. */
void NativeQuadSink::mesh(std::span<const MoTechGpuOverlayVertex> vertices,
                          std::span<const uint32_t> indices, MoTechGpuOverlayBlend blend) {
    if (clipped_) {
        throw std::logic_error("A mesh cannot be cut");
    }
    sys::OverlayRun run;
    run.blend = blend;
    run.vertices.assign(vertices.begin(), vertices.end());
    run.indices.assign(indices.begin(), indices.end());
    runs_.push_back({kNoMaterial, {}, std::move(run)});
}

/** Counts the quads in every run. */
size_t NativeQuadSink::quad_count() const {
    size_t count = 0;
    for (const auto &run : runs_) {
        count += run.quads.size();
    }
    return count;
}

/** Submits each run to the registry and empties the sink. */
std::vector<uint64_t> NativeQuadSink::submit() {
    if (std::any_of(runs_.begin(), runs_.end(), [](const Run &run) { return run.mesh; })) {
        throw std::logic_error("The registry cannot draw triangles");
    }
    std::vector<uint64_t> ids;
    for (const auto &run : runs_) {
        if (const uint64_t id =
                submit_quads(run.quads, run.material, float(design_.w), float(design_.h))) {
            ids.push_back(id);
        }
    }
    runs_.clear();
    return ids;
}

/** Submits the quads and lays the meshes between them. */
sys::OverlayFrame NativeQuadSink::compose() {
    sys::OverlayFrame frame;
    frame.design = design_;
    for (auto &run : runs_) {
        if (run.mesh) {
            frame.runs.push_back(std::move(*run.mesh));
            continue;
        }
        const uint64_t id =
            submit_quads(run.quads, run.material, float(design_.w), float(design_.h));
        for (auto &drawn : overlay_frame(std::span(&id, 1), design_).runs) {
            frame.runs.push_back(std::move(drawn));
        }
    }
    runs_.clear();
    return frame;
}

/** Turns draws into overlay runs, skipping a draw whose material is gone. */
sys::OverlayFrame overlay_frame(std::span<const uint64_t> ids, sys::Size design) {
    sys::OverlayFrame frame;
    frame.design = design;
    for (const uint64_t id : ids) {
        const NativeDraw *native = draw(id);
        const MaterialDef *def = native ? material(native->material) : nullptr;
        if (def) {
            frame.runs.push_back(overlay_run(*native, *def));
        }
    }
    return frame;
}

/** Builds the menu or counter overlay and releases the draws of two calls ago. */
sys::OverlayFrame build_overlay(OptionsMenu *menu, const OverlayRequest &request) {
    // This call's draws live until the call after next, then the registry frees them.
    release_draws_before(g_marks[0], DrawKind::Quads);
    g_marks[0] = g_marks[1];
    g_marks[1] = next_draw_id();
    NativeQuadSink sink(request.size);
    switch (overlay(menu && menu->visible(), request.fps, request.in_gameplay)) {
    case Overlay::Menu:
        draw_menu_overlay(*menu, sink, request.size, request.family, request.cursor);
        break;
    case Overlay::Fps:
        draw_fps_overlay(sink, request.size, request.presented, request.safe_percent);
        break;
    case Overlay::None:
        g_counter.reset();
        break;
    }
    return sink.compose();
}
} // namespace dfs::renderer
