// SPDX-License-Identifier: GPL-3.0-or-later
#include "r_public.h"
#include "client/in_public.h"
#include "client/snd_public.h"
#include "sys/sys_soft_canvas.h"
#include "ui/options_store.h"
#include "ui/ui_public.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <thread>
#include <vector>

namespace dfs::renderer {
Layout layout(sys::Size source, sys::Size output, const TsOptions &options) {
    const sys::Rect dest = sys::fit_output(output, options.widescreen);
    sys::Size target{};
    if (options.render_scale != 100) {
        const int scale = std::clamp(options.render_scale, 50, 200);
        target.w = std::max(1, source.w * scale / 100);
        target.h = std::max(1, source.h * scale / 100);
    }
    const int brightness = std::clamp(options.brightness, 0, 100);
    return {dest, target, options.filter == 1, uint8_t(255 * brightness / 100)};
}

sys::Presentation presentation(const TsOptions &options) {
    const int brightness = std::clamp(options.brightness, 0, 100);
    return {bool(options.widescreen), options.filter == 1, uint8_t(255 * brightness / 100)};
}

sys::Display display_request(sys::Size automatic, const TsOptions &options) {
    const sys::Size sizes[] = {automatic, {640, 480}, {1280, 720}, {1920, 1080}};
    return {sizes[std::clamp(options.resolution, 0, 3)], options.display_mode, bool(options.vsync)};
}

bool FramePacer::due(uint64_t now_ns, const TsOptions &options) {
    if (options.cap_policy != 1 || options.cap_hz <= 0) {
        hz = 0;
        return true;
    }
    if (hz != options.cap_hz) {
        hz = options.cap_hz;
        next_ns = now_ns;
        last_ns = 0;
        every = 0;
    }
    const uint64_t period = 1000000000ULL / hz;
    // Learn the field interval from the calls themselves. A cap that is a whole number of fields, such as 30 on
    // a 59.94 Hz game, shows every Nth field. A time grid would drift against the fields and slip a field now and
    // then, which is a visible hitch.
    if (last_ns && now_ns > last_ns && now_ns - last_ns >= period / 8 && now_ns - last_ns <= 2 * period) {
        const uint64_t gap = now_ns - last_ns;
        field_ns = field_ns ? (field_ns * 7 + gap) / 8 : gap;
    }
    last_ns = now_ns;
    if (field_ns) {
        const double ratio = double(period) / double(field_ns);
        const int whole = int(ratio + 0.5);
        const int fields = whole >= 2 && ratio > whole * 0.97 && ratio < whole * 1.03 ? whole : 0;
        if (fields != every) {
            every = fields;
            counted = fields - 1;
        }
        if (fields) {
            if (++counted < fields) return false;
            counted = 0;
            next_ns = now_ns + period;
            return true;
        }
    }
    // A field that arrives a little early still takes its slot, so host wakeup jitter cannot push a
    // frame to the following field and make the cadence stutter.
    const uint64_t slot_ns = now_ns + period / 8;
    if (slot_ns < next_ns) return false;
    // Keep the original cadence across late uploads. Consume missed slots at once.
    next_ns += (1 + (slot_ns - next_ns) / period) * period;
    return true;
}

uint64_t menu_wait_ns(uint64_t frame_start_ns, uint64_t now_ns, uint64_t period_ns) {
    if (now_ns <= frame_start_ns) return period_ns;
    const uint64_t spent = now_ns - frame_start_ns;
    return spent >= period_ns ? 0 : period_ns - spent;
}

void composite(OptionsMenu *menu, bool fps, bool in_gameplay, sys::Size size, InputFamily family, std::optional<MenuPoint> cursor);

#ifdef TS_WITH_SDL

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

static bool in_gameplay() {
    return host.in_gameplay ? host.in_gameplay() : false;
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
    const auto cursor = g_menu && g_menu->open()
        ? ui::cursor(menu_layout(g_menu->page(), g_menu->style().full_screen, g_menu->selected(), size.w, size.h))
        : std::optional<MenuPoint>{};
    composite(g_menu.get(), options.fps, in_gameplay(), size, ui::family(), cursor);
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
#elif defined(_WIN32) || defined(__ANDROID__)
// The menu runs at the guest field rate, the rate the display is set up for.
constexpr uint64_t kMenuPeriodNs = 16683333;
static Host host{};
static std::unique_ptr<OptionsStore> g_store;
static std::unique_ptr<OptionsMenu> g_menu;
static TsOptions g_defaults;
static bool g_initialized = false;

void configure(Host callbacks) { host = callbacks; }

static OptionsContext context() {
    return host.context ? host.context() : OptionsContext::Main;
}

static bool in_gameplay() {
    return host.in_gameplay ? host.in_gameplay() : false;
}

static std::string apply_native_options(const TsOptions &next, const TsOptions &previous) {
    for (const auto &field : options_fields()) {
        if (next.*field.member == previous.*field.member) continue;
        const auto member = field.member;
        if (field.page == Page::Sound || field.page == Page::Assign || field.page == Page::Gamepad ||
            field.page == Page::Mouse || field.page == Page::Hardware || member == &TsOptions::walk_mode ||
            (field.page == Page::Interface && member != &TsOptions::hud) ||
            member == &TsOptions::cap_policy || member == &TsOptions::cap_hz ||
            member == &TsOptions::brightness || member == &TsOptions::widescreen || member == &TsOptions::filter ||
            (member == &TsOptions::base_version && next.base_version == host.version))
            continue;
        return std::string(field.label) + " is unavailable";
    }
    if ((next.memory_card_1 != previous.memory_card_1 || next.memory_card_2 != previous.memory_card_2) &&
        (!host.slots || !host.slots(next.memory_card_1, next.memory_card_2)))
        return "Cannot open memory card slot 2";
    audio_host_volume(next.master, next.music, next.sfx);
    return {};
}

static void restore_native_options(const TsOptions &previous) {
    audio_host_volume(previous.master, previous.music, previous.sfx);
    if (host.slots) host.slots(previous.memory_card_1, previous.memory_card_2);
}

static void init_native_options() {
    g_initialized = true;
    auto directory = sys::preferences();
    if (!directory.empty()) {
        g_store = std::make_unique<OptionsStore>(directory, apply_native_options, restore_native_options);
        g_menu = std::make_unique<OptionsMenu>(*g_store);
        TsOptions defaults;
        defaults.base_version = host.version;
        g_menu->error(g_store->load(defaults));
        const auto &active = g_store->effective();
        audio_host_volume(active.master, active.music, active.sfx);
        if (host.slots) host.slots(active.memory_card_1, active.memory_card_2);
    }
    if (host.on_open) host.on_open();
}

static sys::NativeInput render_native(Frame frame, const TsOptions &options, OptionsMenu *menu) {
    const bool draw_menu = menu && menu->open();
    const bool gameplay = in_gameplay();
    auto placement = presentation(options);
    // Without an overlay the frame goes to the GPU as it is and brightness is a shader factor. An overlay is drawn
    // by the software canvas over a scratch frame, which then holds the brightness itself.
    if (overlay(draw_menu, options.fps, gameplay) == Overlay::None)
        return sys::native_frame(frame.pixels.data(), frame.size, placement);
    static std::vector<uint32_t> scratch;
    scratch.assign(frame.pixels.begin(), frame.pixels.end());
    sys::SoftCanvas::apply_brightness(scratch.data(), scratch.size(), options.brightness);
    sys::soft_bind(scratch.data(), frame.size);
    composite(draw_menu ? menu : nullptr, options.fps, gameplay, frame.size, InputFamily::PS2, std::nullopt);
    placement.brightness = 255;
    return sys::native_frame(scratch.data(), frame.size, placement);
}

void present(Frame frame) {
    if (!frame.valid()) return;
    if (!g_initialized) init_native_options();
    static FramePacer pacer;
    static uint16_t prev_buttons = 0;
    static uint16_t suppress_buttons = 0;
    static int prev_lx = 128, prev_ly = 128;

    const auto current = context();
    auto back = g_menu && host.options_page ? host.options_page(current) : ReturnToParent{};
    if (back) g_menu->open(current);
    const auto &options = g_store ? g_store->effective() : g_defaults;
    const bool menu = g_menu && g_menu->open();
    if (!menu && !pacer.due(sys::monotonic_ns(), options)) return;

    if (menu) {
        const auto start = sys::monotonic_ns();
        for (unsigned i = 0; i < 16; ++i) pad_host_button(i, false);
        for (unsigned i = 0; i < 4; ++i) pad_host_axis(i, 128);
        while (g_menu->open()) {
            const uint64_t frame_start = sys::monotonic_ns();
            const auto &live = g_store ? g_store->effective() : g_defaults;
            auto input = render_native(frame, live, g_menu.get());
            const uint16_t pressed = uint16_t(input.buttons & ~prev_buttons);
            const auto key = menu_key_from_native(pressed, prev_lx, prev_ly, input.axes[2], input.axes[3]);
            prev_buttons = input.buttons;
            prev_lx = input.axes[2];
            prev_ly = input.axes[3];
            if (key != OptionsKey::None) g_menu->step(key);
            if (g_menu->take_quit()) std::exit(0);
            if (g_menu->open())
                std::this_thread::sleep_for(std::chrono::nanoseconds(
                    menu_wait_ns(frame_start, sys::monotonic_ns(), kMenuPeriodNs)));
        }
        back();
        if (host.exclude_time) host.exclude_time(sys::monotonic_ns() - start);
        suppress_buttons = prev_buttons;
        pacer = {};
        return;
    }

    auto input = render_native(frame, options, nullptr);
    prev_buttons = input.buttons;
    prev_lx = input.axes[2];
    prev_ly = input.axes[3];
    suppress_buttons &= input.buttons;
    const uint16_t effective = uint16_t(input.buttons & ~suppress_buttons);
    for (unsigned i = 0; i < 16; ++i) pad_host_button(i, effective & (1u << i));
    for (unsigned i = 0; i < 4; ++i) pad_host_axis(i, input.axes[i]);
}
#endif
}
