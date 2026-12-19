// SPDX-License-Identifier: GPL-3.0-or-later
#include "r_ui.h"
#include "sys/sys_soft_canvas.h"
#include <algorithm>

namespace dfs::renderer {
Overlay overlay(bool menu, bool fps, bool in_gameplay) {
    if (menu)
        return Overlay::Menu;
    return (fps && in_gameplay) ? Overlay::Fps : Overlay::None;
}

OptionsKey menu_key_from_native(uint16_t pressed, int prev_lx, int prev_ly, int lx, int ly) {
    if ((pressed & (1u << 4)) || (ly < 64 && prev_ly >= 64))
        return OptionsKey::Up;
    if ((pressed & (1u << 6)) || (ly > 192 && prev_ly <= 192))
        return OptionsKey::Down;
    if ((pressed & (1u << 7)) || (lx < 64 && prev_lx >= 64))
        return OptionsKey::Left;
    if ((pressed & (1u << 5)) || (lx > 192 && prev_lx <= 192))
        return OptionsKey::Right;
    if (pressed & ((1u << 14) | (1u << 3)))
        return OptionsKey::Confirm;
    if (pressed & ((1u << 13) | (1u << 0)))
        return OptionsKey::Back;
    return OptionsKey::None;
}

uint32_t FpsCounter::sample(uint64_t now_ns) {
    constexpr uint64_t kWindowNs = 500000000ULL;
    constexpr uint64_t kWarmupNs = 100000000ULL;
    constexpr uint64_t kPauseResetNs = 1000000000ULL;
    if (window_start_ns == 0) {
        window_start_ns = now_ns;
        last_ns = now_ns;
        frames = 0;
        return displayed;
    }
    if (now_ns <= last_ns)
        return displayed;
    if (now_ns - last_ns > kPauseResetNs) {
        window_start_ns = now_ns;
        last_ns = now_ns;
        frames = 0;
        return displayed;
    }
    last_ns = now_ns;
    ++frames;
    const uint64_t elapsed = now_ns - window_start_ns;
    if (elapsed >= kWindowNs) {
        displayed =
            static_cast<uint32_t>((uint64_t(frames) * 1000000000ULL + elapsed / 2) / elapsed);
        window_start_ns = now_ns;
        frames = 0;
    } else if (displayed == 0 && elapsed >= kWarmupNs) {
        return static_cast<uint32_t>((uint64_t(frames) * 1000000000ULL + elapsed / 2) / elapsed);
    }
    return displayed;
}

void FpsCounter::reset() {
    window_start_ns = 0;
    last_ns = 0;
    frames = 0;
    displayed = 0;
}

namespace {
// What the sinks registered, kept so a frame does not hash an atlas again. Valid for one registry
// epoch and one font.
struct UiTextures {
    uint64_t epoch = 0;
    uint64_t font_generation = 0;
    MaterialHandle fill = kNoMaterial;
    MaterialHandle font = kNoMaterial;
    MaterialHandle icons = kNoMaterial;
    sys::Size icons_size{};
};

UiTextures &textures() {
    static UiTextures cache;
    const uint64_t epoch = registry_epoch();
    if (cache.epoch != epoch)
        cache = {epoch, 0, kNoMaterial, kNoMaterial, kNoMaterial, {}};
    return cache;
}

uint64_t texture_key(TextureHandle handle) {
    return (registry_epoch() << 32) | uint64_t(handle) + 1;
}

void color_of(uint32_t rgba, float out[4]) {
    out[0] = float(rgba >> 24) / 255.f;
    out[1] = float((rgba >> 16) & 255u) / 255.f;
    out[2] = float((rgba >> 8) & 255u) / 255.f;
    out[3] = float(rgba & 255u) / 255.f;
}
} // namespace

bool NativeQuadSink::use_font(const ui::GameFont &font) {
    auto &cache = textures();
    const uint64_t generation = ui::game_font_generation();
    if (cache.font != kNoMaterial && cache.font_generation == generation)
        return true;
    // Equal content registers once, so a reloaded canonical font lands on the same texture and
    // material.
    const auto texture = register_texture(uint32_t(font.width), uint32_t(font.height), font.pixels);
    if (texture == kNoTexture)
        return false;
    cache.font =
        register_material({texture, Blend::Alpha, Filter::Linear, Wrap::Clamp, false, false});
    cache.font_generation = generation;
    return cache.font != kNoMaterial;
}

bool NativeQuadSink::use_icons(std::span<const uint32_t> texels, sys::Size size) {
    if (size.w <= 0 || size.h <= 0)
        return false;
    auto &cache = textures();
    const auto texture = register_texture(uint32_t(size.w), uint32_t(size.h), texels);
    if (texture == kNoTexture)
        return false;
    cache.icons =
        register_material({texture, Blend::Alpha, Filter::Nearest, Wrap::Clamp, false, false});
    cache.icons_size = size;
    return cache.icons != kNoMaterial;
}

bool NativeQuadSink::icons_ready() const {
    return textures().icons != kNoMaterial;
}

void NativeQuadSink::clip(const sys::Rect *rect) {
    clipped_ = rect != nullptr;
    if (rect)
        clip_ = *rect;
}

void NativeQuadSink::add(MaterialHandle material, sys::Rect dest, float sx, float sy, float sw,
                         float sh, const float color[4]) {
    if (material == kNoMaterial || dest.w <= 0 || dest.h <= 0)
        return;
    float x0 = float(dest.x), y0 = float(dest.y), x1 = float(dest.x + dest.w),
          y1 = float(dest.y + dest.h);
    const float fx = sw / float(dest.w), fy = sh / float(dest.h);
    if (clipped_) {
        // The cut moves the source edge by the same share, so the texels stay where they were.
        const float cx0 = std::max(x0, float(clip_.x)), cy0 = std::max(y0, float(clip_.y));
        const float cx1 = std::min(x1, float(clip_.x + clip_.w)),
                    cy1 = std::min(y1, float(clip_.y + clip_.h));
        if (cx0 >= cx1 || cy0 >= cy1)
            return;
        sx += (cx0 - x0) * fx;
        sy += (cy0 - y0) * fy;
        sw -= (cx0 - x0 + x1 - cx1) * fx;
        sh -= (cy0 - y0 + y1 - cy1) * fy;
        x0 = cx0, y0 = cy0, x1 = cx1, y1 = cy1;
    }
    Quad quad;
    quad.x = x0, quad.y = y0, quad.width = x1 - x0, quad.height = y1 - y0;
    quad.src_x = sx, quad.src_y = sy, quad.src_width = sw, quad.src_height = sh;
    std::copy(color, color + 4, quad.color);
    if (runs_.empty() || runs_.back().material != material)
        runs_.push_back({material, {}});
    runs_.back().quads.push_back(quad);
}

void NativeQuadSink::fill(sys::Rect rect, uint32_t rgba) {
    auto &cache = textures();
    if (cache.fill == kNoMaterial)
        cache.fill = register_material({kNoTexture, Blend::Alpha, Filter::Nearest});
    float color[4];
    color_of(rgba, color);
    add(cache.fill, rect, 0, 0, 0, 0, color);
}

void NativeQuadSink::glyph(sys::Rect source, sys::Rect dest, uint32_t rgba) {
    float color[4];
    color_of(rgba, color);
    add(textures().font, dest, float(source.x), float(source.y), float(source.w), float(source.h),
        color);
}

void NativeQuadSink::icon(sys::Rect source, sys::Rect dest) {
    const float white[4] = {1, 1, 1, 1};
    add(textures().icons, dest, float(source.x), float(source.y), float(source.w), float(source.h),
        white);
}

size_t NativeQuadSink::quad_count() const {
    size_t count = 0;
    for (const auto &run : runs_)
        count += run.quads.size();
    return count;
}

std::vector<uint64_t> NativeQuadSink::submit() {
    std::vector<uint64_t> ids;
    for (const auto &run : runs_)
        if (const uint64_t id =
                submit_quads(run.quads, run.material, float(design_.w), float(design_.h)))
            ids.push_back(id);
    runs_.clear();
    return ids;
}

sys::OverlayFrame overlay_frame(std::span<const uint64_t> ids, sys::Size design) {
    sys::OverlayFrame frame;
    frame.design = design;
    for (const uint64_t id : ids) {
        const NativeDraw *native = draw(id);
        const MaterialDef *def = native ? material(native->material) : nullptr;
        if (!def)
            continue;
        const Texture *tex = def->texture == kNoTexture ? nullptr : texture(def->texture);
        sys::OverlayRun run;
        if (tex) {
            run.key = texture_key(def->texture);
            run.texture_size = {int(tex->width), int(tex->height)};
            run.texels = tex->texels.data();
            run.linear = def->filter == Filter::Linear;
        }
        run.quads.reserve(native->quads.size());
        for (const Quad &q : native->quads) {
            sys::OverlayQuad out;
            out.x = q.x, out.y = q.y, out.width = q.width, out.height = q.height;
            if (tex) {
                out.u0 = q.src_x / float(tex->width), out.v0 = q.src_y / float(tex->height);
                out.u1 = (q.src_x + q.src_width) / float(tex->width);
                out.v1 = (q.src_y + q.src_height) / float(tex->height);
            }
            std::copy(q.color, q.color + 4, out.color);
            run.quads.push_back(out);
        }
        frame.runs.push_back(std::move(run));
    }
    return frame;
}

sys::OverlayFrame build_overlay(OptionsMenu *menu, bool fps, bool in_gameplay, sys::Size size,
                                InputFamily family, std::optional<MenuPoint> cursor) {
    static FpsCounter counter;
    static uint64_t marks[2] = {0, 0};
    // This call's draws live until the call after next, then the registry frees them.
    release_draws_before(marks[0]);
    marks[0] = marks[1];
    marks[1] = next_draw_id();
    NativeQuadSink sink(size);
    switch (overlay(menu && menu->open(), fps, in_gameplay)) {
    case Overlay::Menu: {
        counter.reset();
        const auto layout =
            menu_layout(menu->page(), menu->style().full_screen, menu->selected(), size.w, size.h);
        MenuRenderer{sink}.draw(*menu, layout, family, cursor);
        break;
    }
    case Overlay::Fps: {
        const uint32_t rate = counter.sample(sys::monotonic_ns());
        if (rate > 0)
            MenuRenderer{sink}.fps_hud(size, rate);
        break;
    }
    case Overlay::None:
        counter.reset();
        break;
    }
    return overlay_frame(sink.submit(), size);
}

size_t composite_soft(const sys::OverlayFrame &frame, uint32_t *pixels, sys::Size size) {
    sys::SoftCanvas canvas;
    canvas.bind(pixels, size);
    return canvas.draw_overlay(frame);
}
} // namespace dfs::renderer
