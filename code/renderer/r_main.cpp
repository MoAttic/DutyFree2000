// SPDX-License-Identifier: GPL-3.0-or-later
#include "r_public.h"
#include "client/snd_public.h"
#include "ui/options_store.h"
#include <algorithm>
#include <cstdio>
#include <memory>

namespace dfs::renderer {
Layout layout(sys::Size source, sys::Size output, const TsOptions &options) {
    auto [width, height] = output;
    sys::Rect dest{0, 0, width, height};
    if (options.widescreen) {
        dest.w = std::min(width, height * 16 / 9);
        dest.h = std::min(height, width * 9 / 16);
        dest.x = (width - dest.w) / 2;
        dest.y = (height - dest.h) / 2;
    }
    sys::Size target{};
    if (options.render_scale != 100) {
        target.w = std::max(1, source.w * options.render_scale / 100);
        target.h = std::max(1, source.h * options.render_scale / 100);
    }
    return {dest, target, options.filter == 1, uint8_t(255 * options.brightness / 100)};
}

sys::Display display_request(sys::Size automatic, const TsOptions &options) {
    const sys::Size sizes[] = {automatic, {640, 480}, {1280, 720}, {1920, 1080}};
    return {sizes[options.resolution], options.display_mode, bool(options.vsync)};
}

bool FramePacer::due(uint64_t now_ns, const TsOptions &options) {
    if (options.cap_policy != 1) {
        hz = 0;
        return true;
    }
    if (hz != options.cap_hz) {
        hz = options.cap_hz;
        next_ns = now_ns;
    }
    if (now_ns < next_ns) return false;
    // Keep the original cadence across late uploads. Consume missed slots at once.
    const uint64_t period = 1000000000ULL / hz;
    next_ns += (1 + (now_ns - next_ns) / period) * period;
    return true;
}

#ifdef TS_WITH_SDL
void composite(OptionsMenu *menu, bool fps, sys::Size size);

static Host host{};
static sys::Size automatic;
static bool display_changed;
static std::unique_ptr<OptionsStore> g_store;
static std::unique_ptr<OptionsMenu> g_menu;
static TsOptions g_defaults;

void configure(Host callbacks) { host = callbacks; }

static OptionsContext context() {
    return host.context ? host.context() : OptionsContext::Main;
}

void pump_input() { ui::pump(context()); }

static void observe() {
    auto [size, mode, vsync] = sys::display();
    g_store->observe({size.w, size.h, mode, vsync});
}

static std::string apply_display(const TsOptions &next, const TsOptions &previous) {
    const auto request = display_request(automatic, next);
    if (next.resolution != previous.resolution || next.display_mode != previous.display_mode) {
        auto error = sys::set_mode(request.size, request.mode, next.resolution != 0);
        if (!error.empty()) return error;
    }
    if (next.vsync != previous.vsync && !sys::set_vsync(request.vsync)) return "VSync is unavailable";
    return {};
}

static std::string apply_options(const TsOptions &next, const TsOptions &previous) {
    display_changed = false;
    for (const auto &field : options_fields()) {
        if (next.*field.member == previous.*field.member) continue;
        const auto member = field.member;
        if ((field.page == Page::Display && member != &TsOptions::unlock) ||
            field.page == Page::Sound || field.page == Page::Assign || field.page == Page::Gamepad ||
            field.page == Page::Mouse || field.page == Page::Hardware || member == &TsOptions::walk_mode ||
            (field.page == Page::Interface && member != &TsOptions::hud) ||
            member == &TsOptions::brightness || member == &TsOptions::widescreen ||
            (member == &TsOptions::filter && next.filter != 0) ||
            (member == &TsOptions::base_version && next.base_version == host.version))
            continue;
        return std::string(field.label) + " is unavailable";
    }
    if (next.render_scale != 100 && !sys::supports_targets())
        return "Render Scale is unavailable";
    if (next.display_mode != previous.display_mode || next.resolution != previous.resolution ||
        next.vsync != previous.vsync) {
        sys::save_display();
        display_changed = true;
    }
    auto error = apply_display(next, previous);
    observe();
    if (!error.empty()) return error;
    if ((next.memory_card_1 != previous.memory_card_1 || next.memory_card_2 != previous.memory_card_2) &&
        (!host.slots || !host.slots(next.memory_card_1, next.memory_card_2)))
        return "Cannot open memory card slot 2";
    audio_host_volume(next.master, next.music, next.sfx);
    return error;
}

static void restore_options(const TsOptions &previous) {
    if (display_changed) sys::restore_display();
    audio_host_volume(previous.master, previous.music, previous.sfx);
    if (host.slots) host.slots(previous.memory_card_1, previous.memory_card_2);
    observe();
}

static void init_options() {
    auto directory = sys::preferences();
    if (directory.empty()) {
        std::fprintf(stderr, "Settings directory is unavailable\n");
        return;
    }
    g_store = std::make_unique<OptionsStore>(directory, apply_options, restore_options);
    g_menu = std::make_unique<OptionsMenu>(*g_store);
    TsOptions defaults;
    defaults.base_version = host.version;
    g_menu->error(g_store->load(defaults));
    ui::attach(*g_menu, *g_store);
    observe();
}

static void render(sys::Size source, const TsOptions &options) {
    auto size = sys::display().size;
    auto plan = layout(source, size, options);
    sys::draw_frame(plan.destination, plan.target, plan.linear, plan.brightness);
    composite(g_menu.get(), options.fps, size);
    sys::present();
}

void present(Frame frame) {
    if (!frame.valid()) return;
    if (!sys::window_open()) {
        automatic = {std::min(1280, frame.size.w * 2), std::min(896, frame.size.h * 2)};
        sys::open_window(automatic);
        init_options();
        if (host.on_open) host.on_open();
    }
    const auto current = context();
    auto back = g_menu && host.options_page ? host.options_page(current) : ReturnToParent{};
    if (back) g_menu->open(current);
    else ui::pump(current);
    const auto &options = g_store ? g_store->effective() : g_defaults;
    static FramePacer pacer;
    const bool menu = g_menu && g_menu->open();
    if (!menu && !pacer.due(sys::monotonic_ns(), options)) return;
    sys::upload(frame.pixels.data(), frame.size);
    if (menu) {
        auto start = sys::monotonic_ns();
        while (g_menu->open()) {
            render(frame.size, options);
            ui::wait(current);
        }
        back();
        if (host.exclude_time) host.exclude_time(sys::monotonic_ns() - start);
        ui::suppress();
        observe();
        pacer = {};
    }
    render(frame.size, options);
}
#endif
}
