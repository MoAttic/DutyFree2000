// SPDX-License-Identifier: GPL-3.0-or-later
#include "client/in_public.h"
#include "client/snd_public.h"
#include "r_public.h"
#include "r_ui.h"
#include "r_world.h"
#include "sys/sys_interp.h"
#include "ui/options_store.h"
#include "ui/ui_public.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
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

std::string unavailable_option(const TsOptions &next, const TsOptions &previous, int version,
                               bool native) {
    for (const auto &field : options_fields()) {
        if (next.*field.member == previous.*field.member)
            continue;
        const auto member = field.member;
        // Widescreen, field of view and frame rate unlock work on every host.
        const bool everywhere = member == &TsOptions::widescreen || member == &TsOptions::fov ||
                                member == &TsOptions::unlock || member == &TsOptions::brightness;
        const bool shared = field.page == Page::Sound || field.page == Page::Assign ||
                            field.page == Page::Gamepad || field.page == Page::Mouse ||
                            field.page == Page::Hardware || member == &TsOptions::walk_mode ||
                            (field.page == Page::Interface && member != &TsOptions::hud) ||
                            (member == &TsOptions::base_version && next.base_version == version);
        const bool desktop =
            field.page == Page::Display || (member == &TsOptions::filter && next.filter != 0);
        const bool mobile = member == &TsOptions::cap_policy || member == &TsOptions::cap_hz ||
                            member == &TsOptions::filter;
        if (everywhere || shared || (native ? mobile : desktop))
            continue;
        return std::string(field.label) + " is unavailable";
    }
    return {};
}

ViewRequest view_request(sys::Size output, const TsOptions &options) {
    return {sys::view_aspect_scale(output, options.widescreen != 0), std::max(options.fov, 0)};
}

sys::Display display_request(sys::Size automatic, const TsOptions &options) {
    const sys::Size sizes[] = {automatic, {640, 480}, {1280, 720}, {1920, 1080}};
    const auto policy =
        sys::frame_policy(options.cap_policy, options.cap_hz, options.vsync, options.unlock != 0);
    return {sizes[std::clamp(options.resolution, 0, 3)], options.display_mode, policy.vsync};
}

bool FramePacer::due(uint64_t now_ns, const TsOptions &options) {
    return pacer.due(now_ns, sys::frame_policy(options.cap_policy, options.cap_hz, options.vsync,
                                               options.unlock != 0)
                                 .cap_hz);
}

// Presenting above the tick rate. The guest idles until its next field, and that time shows the
// held frame again at the unlocked rate. The step never moves: the idle ends at the same deadline
// either way.
static std::atomic<double> g_alpha{1.0};

double interpolation_alpha() {
    return g_alpha.load(std::memory_order_relaxed);
}

bool interpolated_view(float out[16]) {
    return sys::live_camera().view_at(static_cast<float>(interpolation_alpha()), out);
}

#if defined(TS_WITH_SDL) || defined(_WIN32) || defined(__ANDROID__)
static constexpr uint64_t kIdleGuardNs = 500000;
// Calls draw until the deadline with the tick alpha, as often as present_hz allows. Returns the
// count of presents.
static int present_between(uint64_t deadline_ns, uint64_t tick_ns, int present_hz, uint64_t now_ns,
                           uint64_t guard_ns, const std::function<uint64_t()> &draw) {
    int count = 0;
    const uint64_t tick_start = deadline_ns > tick_ns ? deadline_ns - tick_ns : 0;
    uint64_t last = now_ns;
    while (const uint64_t next =
               sys::next_extra_present_ns(tick_start, tick_ns, last, present_hz, guard_ns)) {
        sys::sleep_until(next);
        const uint64_t at = sys::monotonic_ns();
        g_alpha.store(sys::alpha_within(at, tick_start, tick_ns), std::memory_order_relaxed);
        if (world_callback_active())
            run_world_callback(g_alpha.load(std::memory_order_relaxed));
        last = draw();
        ++count;
        if (last >= deadline_ns)
            break;
    }
    g_alpha.store(1.0, std::memory_order_relaxed);
    return count;
}
#endif

#ifdef TS_WITH_SDL

static Host host{};
static sys::Size automatic;
static bool display_changed;
static std::unique_ptr<OptionsStore> g_store;
static std::unique_ptr<OptionsMenu> g_menu;
static TsOptions g_defaults;

void configure(Host callbacks) {
    host = callbacks;
}

static OptionsContext context() {
    return host.context ? host.context() : OptionsContext::Main;
}

static bool in_gameplay() {
    return host.in_gameplay ? host.in_gameplay() : false;
}

void pump_input() {
    ui::pump(context());
}

static void observe() {
    auto [size, mode, vsync] = sys::display();
    g_store->observe({size.w, size.h, mode, vsync});
}

static std::string apply_display(const TsOptions &next, const TsOptions &previous) {
    const auto request = display_request(automatic, next);
    if (next.resolution != previous.resolution || next.display_mode != previous.display_mode) {
        auto error = sys::set_mode(request.size, request.mode, next.resolution != 0);
        if (!error.empty())
            return error;
    }
    if (next.vsync != previous.vsync && !sys::set_vsync(request.vsync))
        return "VSync is unavailable";
    return {};
}

static std::string apply_options(const TsOptions &next, const TsOptions &previous) {
    display_changed = false;
    if (auto error = unavailable_option(next, previous, host.version, false); !error.empty())
        return error;
    if (next.render_scale != 100 && !sys::supports_targets())
        return "Render Scale is unavailable";
    if (next.display_mode != previous.display_mode || next.resolution != previous.resolution ||
        next.vsync != previous.vsync) {
        sys::save_display();
        display_changed = true;
    }
    auto error = apply_display(next, previous);
    observe();
    if (!error.empty())
        return error;
    if ((next.memory_card_1 != previous.memory_card_1 ||
         next.memory_card_2 != previous.memory_card_2) &&
        (!host.slots || !host.slots(next.memory_card_1, next.memory_card_2)))
        return "Cannot open memory card slot 2";
    audio_host_volume(next.master, next.music, next.sfx);
    return error;
}

static void restore_options(const TsOptions &previous) {
    if (display_changed)
        sys::restore_display();
    audio_host_volume(previous.master, previous.music, previous.sfx);
    if (host.slots)
        host.slots(previous.memory_card_1, previous.memory_card_2);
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

static void apply_view(sys::Size output, const TsOptions &options) {
    if (!host.view)
        return;
    const auto view = view_request(output, options);
    host.view(view.aspect_scale, view.fov);
}

static sys::Size g_held{};

static void render(sys::Size source, const TsOptions &options) {
    auto size = sys::display().size;
    apply_view(size, options);
    auto plan = layout(source, size, options);
    sys::draw_frame(plan.destination, plan.target, plan.linear, plan.brightness);
    const auto cursor = g_menu && g_menu->open()
                            ? ui::cursor(menu_layout(g_menu->page(), g_menu->style().full_screen,
                                                     g_menu->selected(), size.w, size.h))
                            : std::optional<MenuPoint>{};
    // The menu and the counter are native quads drawn by the GPU over the frame. Without a device
    // nothing is drawn.
    const auto overlay_quads =
        build_overlay(g_menu.get(), options.fps, in_gameplay(), size, ui::family(), cursor);
    if (!overlay_quads.empty())
        sys::draw_overlay(overlay_quads);
    sys::present();
}

// The guest idle: show the uploaded frame again at the unlocked rate until the next field.
static void idle_present(uint64_t deadline_ns) {
    if (!g_store || (g_menu && g_menu->open()) || g_held.w <= 0)
        return;
    const auto &options = g_store->effective();
    const int hz =
        sys::unlocked_present_hz(options.unlock != 0, options.cap_policy, options.cap_hz);
    if (hz <= 0)
        return;
    const uint64_t tick = host.version == 2 ? sys::kPalFieldNs : sys::kNtscFieldNs;
    // With VSync a present blocks until the next refresh, so one more period is kept clear of the
    // next tick.
    const uint64_t guard = options.vsync ? 1000000000ull / uint64_t(hz) : kIdleGuardNs;
    present_between(deadline_ns, tick, hz, sys::monotonic_ns(), guard, [&] {
        render(g_held, options);
        return sys::monotonic_ns();
    });
}

void present(Frame frame) {
    if (!frame.valid())
        return;
    if (!sys::window_open()) {
        // Creating the window, the renderer and the options happens once. The guest clock and the
        // frame telemetry skip it, as they skip the menu, so it owes no fields and is no hitch.
        const auto opened_at = sys::monotonic_ns();
        automatic = {std::min(1280, frame.size.w * 2), std::min(896, frame.size.h * 2)};
        sys::open_window(automatic);
        init_options();
        sys::set_idle_hook(idle_present);
        if (host.on_open)
            host.on_open();
        if (host.exclude_time)
            host.exclude_time(sys::monotonic_ns() - opened_at);
    }
    g_held = frame.size;
    const auto current = context();
    auto back = g_menu && host.options_page ? host.options_page(current) : ReturnToParent{};
    if (back)
        g_menu->open(current);
    else
        ui::pump(current);
    const auto &options = g_store ? g_store->effective() : g_defaults;
    static FramePacer pacer;
    const bool menu = g_menu && g_menu->open();
    if (!menu && !pacer.due(sys::monotonic_ns(), options))
        return;
    sys::upload(frame.pixels.data(), frame.size);
    if (menu) {
        auto start = sys::monotonic_ns();
        while (g_menu->open()) {
            render(frame.size, options);
            ui::wait(current);
        }
        back();
        if (host.exclude_time)
            host.exclude_time(sys::monotonic_ns() - start);
        ui::suppress();
        observe();
        pacer = {};
    }
    render(frame.size, options);
}
#elif defined(_WIN32) || defined(__ANDROID__)
static Host host{};
static std::unique_ptr<OptionsStore> g_store;
static std::unique_ptr<OptionsMenu> g_menu;
static TsOptions g_defaults;
static bool g_initialized = false;

void configure(Host callbacks) {
    host = callbacks;
}

static OptionsContext context() {
    return host.context ? host.context() : OptionsContext::Main;
}

static bool in_gameplay() {
    return host.in_gameplay ? host.in_gameplay() : false;
}

static std::string apply_native_options(const TsOptions &next, const TsOptions &previous) {
    if (auto error = unavailable_option(next, previous, host.version, true); !error.empty())
        return error;
    if ((next.memory_card_1 != previous.memory_card_1 ||
         next.memory_card_2 != previous.memory_card_2) &&
        (!host.slots || !host.slots(next.memory_card_1, next.memory_card_2)))
        return "Cannot open memory card slot 2";
    audio_host_volume(next.master, next.music, next.sfx);
    return {};
}

static void restore_native_options(const TsOptions &previous) {
    audio_host_volume(previous.master, previous.music, previous.sfx);
    if (host.slots)
        host.slots(previous.memory_card_1, previous.memory_card_2);
}

static void idle_present_native(uint64_t deadline_ns);

static void init_native_options() {
    g_initialized = true;
    sys::set_idle_hook(idle_present_native);
    auto directory = sys::preferences();
    if (!directory.empty()) {
        g_store =
            std::make_unique<OptionsStore>(directory, apply_native_options, restore_native_options);
        g_menu = std::make_unique<OptionsMenu>(*g_store);
        TsOptions defaults;
        defaults.base_version = host.version;
        g_menu->error(g_store->load(defaults));
        const auto &active = g_store->effective();
        audio_host_volume(active.master, active.music, active.sfx);
        if (host.slots)
            host.slots(active.memory_card_1, active.memory_card_2);
    }
    if (host.on_open)
        host.on_open();
}

static sys::Size g_output{}; // the window as the last frame reported it

static sys::NativeInput present_native(const uint32_t *pixels, sys::Size size,
                                       sys::Presentation placement,
                                       const sys::OverlayFrame *overlay = nullptr) {
    auto input = sys::native_frame(pixels, size, placement, overlay);
    if (input.output.w > 0 && input.output.h > 0)
        g_output = input.output;
    return input;
}

static sys::NativeInput render_native(Frame frame, const TsOptions &options, OptionsMenu *menu) {
    const bool draw_menu = menu && menu->open();
    const bool gameplay = in_gameplay();
    auto placement = presentation(options);
    if (host.view) {
        // Until the window size is known, widescreen assumes 16 by 9.
        const auto view = view_request(g_output.w > 0 ? g_output : sys::Size{1920, 1080}, options);
        host.view(view.aspect_scale, view.fov);
    }
    // The frame goes to the GPU as it is and brightness is a shader factor. A menu or counter rides
    // along as native quads, which the presenter draws over the placed frame, so no pixel is
    // composed on the CPU.
    if (overlay(draw_menu, options.fps, gameplay) == Overlay::None)
        return present_native(frame.pixels.data(), frame.size, placement);
    const auto quads = build_overlay(draw_menu ? menu : nullptr, options.fps, gameplay, frame.size,
                                     InputFamily::PS2, std::nullopt);
    return present_native(frame.pixels.data(), frame.size, placement, &quads);
}

static std::vector<uint32_t> g_held_pixels;
static sys::Size g_held_size{};

// The guest idle: hand the held frame to the presenter again at the unlocked rate until the next
// field.
static void idle_present_native(uint64_t deadline_ns) {
    if (!g_store || (g_menu && g_menu->open()) || g_held_size.w <= 0)
        return;
    const auto &options = g_store->effective();
    const int hz =
        sys::unlocked_present_hz(options.unlock != 0, options.cap_policy, options.cap_hz);
    if (hz <= 0)
        return;
    const uint64_t tick = host.version == 2 ? sys::kPalFieldNs : sys::kNtscFieldNs;
    present_between(deadline_ns, tick, hz, sys::monotonic_ns(), kIdleGuardNs, [&] {
        render_native({g_held_pixels, g_held_size}, options, nullptr);
        return sys::monotonic_ns();
    });
}

void present(Frame frame) {
    if (!frame.valid())
        return;
    if (!g_initialized)
        init_native_options();
    static FramePacer pacer;
    static uint16_t prev_buttons = 0;
    static uint16_t suppress_buttons = 0;
    static int prev_lx = 128, prev_ly = 128;

    const auto current = context();
    auto back = g_menu && host.options_page ? host.options_page(current) : ReturnToParent{};
    if (back)
        g_menu->open(current);
    const auto &options = g_store ? g_store->effective() : g_defaults;
    const bool menu = g_menu && g_menu->open();
    if (!menu && !pacer.due(sys::monotonic_ns(), options))
        return;

    if (menu) {
        const auto start = sys::monotonic_ns();
        for (unsigned i = 0; i < 16; ++i)
            pad_host_button(i, false);
        for (unsigned i = 0; i < 4; ++i)
            pad_host_axis(i, 128);
        while (g_menu->open()) {
            const uint64_t frame_start = sys::monotonic_ns();
            const auto &live = g_store ? g_store->effective() : g_defaults;
            auto input = render_native(frame, live, g_menu.get());
            const uint16_t pressed = uint16_t(input.buttons & ~prev_buttons);
            const auto key =
                menu_key_from_native(pressed, prev_lx, prev_ly, input.axes[2], input.axes[3]);
            prev_buttons = input.buttons;
            prev_lx = input.axes[2];
            prev_ly = input.axes[3];
            if (key != OptionsKey::None)
                g_menu->step(key);
            if (g_menu->take_quit())
                std::exit(0);
            if (g_menu->open())
                sys::sleep_for(
                    sys::menu_wait_ns(frame_start, sys::monotonic_ns(), sys::kNtscFieldNs));
        }
        back();
        if (host.exclude_time)
            host.exclude_time(sys::monotonic_ns() - start);
        suppress_buttons = prev_buttons;
        pacer = {};
        return;
    }

    if (options.unlock) {
        g_held_pixels.assign(frame.pixels.begin(), frame.pixels.end());
        g_held_size = frame.size;
    } else {
        g_held_size = {};
    }
    auto input = render_native(frame, options, nullptr);
    prev_buttons = input.buttons;
    prev_lx = input.axes[2];
    prev_ly = input.axes[3];
    suppress_buttons &= input.buttons;
    const uint16_t effective = uint16_t(input.buttons & ~suppress_buttons);
    for (unsigned i = 0; i < 16; ++i)
        pad_host_button(i, effective & (1u << i));
    for (unsigned i = 0; i < 4; ++i)
        pad_host_axis(i, input.axes[i]);
}
#endif
} // namespace dfs::renderer
