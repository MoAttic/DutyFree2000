// SPDX-License-Identifier: GPL-3.0-or-later
#include "r_public.h"
#include "ui/ui_public.h"

namespace dfs::renderer {
Overlay overlay(bool menu, bool fps, bool in_gameplay) {
    if (menu) return Overlay::Menu;
    return (fps && in_gameplay) ? Overlay::Fps : Overlay::None;
}

OptionsKey menu_key_from_native(uint16_t pressed, int prev_lx, int prev_ly, int lx, int ly) {
    if ((pressed & (1u << 4)) || (ly < 64 && prev_ly >= 64)) return OptionsKey::Up;
    if ((pressed & (1u << 6)) || (ly > 192 && prev_ly <= 192)) return OptionsKey::Down;
    if ((pressed & (1u << 7)) || (lx < 64 && prev_lx >= 64)) return OptionsKey::Left;
    if ((pressed & (1u << 5)) || (lx > 192 && prev_lx <= 192)) return OptionsKey::Right;
    if (pressed & ((1u << 14) | (1u << 3))) return OptionsKey::Confirm;
    if (pressed & ((1u << 13) | (1u << 0))) return OptionsKey::Back;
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
    if (now_ns <= last_ns) return displayed;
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
        displayed = static_cast<uint32_t>((uint64_t(frames) * 1000000000ULL + elapsed / 2) / elapsed);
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

void composite(OptionsMenu *menu, bool fps, bool in_gameplay, sys::Size size, InputFamily family, std::optional<MenuPoint> cursor) {
    static FpsCounter counter;
    switch (overlay(menu && menu->open(), fps, in_gameplay)) {
    case Overlay::Menu: {
        counter.reset();
        const auto layout = menu_layout(menu->page(), menu->style().full_screen, menu->selected(), size.w, size.h);
        MenuRenderer{}.draw(*menu, layout, family, cursor);
        break;
    }
    case Overlay::Fps: {
        const uint32_t rate = counter.sample(sys::monotonic_ns());
        if (rate > 0) MenuRenderer{}.fps_hud(size, rate);
        break;
    }
    case Overlay::None:
        counter.reset();
        break;
    }
}
}
