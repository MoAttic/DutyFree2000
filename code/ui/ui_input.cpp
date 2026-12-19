// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui_public.h"
#include <algorithm>
#include <cstdlib>
#include <utility>

namespace dfs::ui {
using enum sys::EventType;
static OptionsMenu *g_menu;
static OptionsSettings *g_store;
static TsOptions g_defaults;
static std::array<uint32_t, 4> g_menu_buttons;
static bool g_keys[binding::mouse];
static int g_mouse_x, g_mouse_y;
static std::array<bool, 256> g_mouse_buttons;
static bool g_wheel_up, g_wheel_down;
static float g_mouse_look[2];
static bool g_walk;
static MenuPointer g_pointer;
static MenuDevices g_prompt_devices;
static MenuPoint g_pointer_position;
static bool g_menu_focused = true;

static int player_controller(const TsOptions &options, unsigned player) {
    const int index = options.automatic ? int(player) + 1 : options.devices[player];
    return index > 0 && index <= sys::pad_count() ? index : 0;
}

static void sync_prompt_devices(const TsOptions &options) {
    for (unsigned port = 0; port < options.devices.size(); ++port) {
        int index = options.plugged[port] ? player_controller(options, port) : 0;
        if (!index) {
            g_prompt_devices.assign(port, std::nullopt);
            continue;
        }
        auto pad = sys::pad_info(index);
        g_prompt_devices.assign(port, MenuPad{pad.id, input_family(pad.type, pad.guid, pad.name)});
    }
}

static void update_devices() {
    if (!g_menu)
        return;
    std::vector<std::string> names{"Keyboard and Mouse"};
    for (int i = 1; i <= sys::pad_count(); ++i)
        names.push_back(sys::pad_info(i).name);
    g_menu->devices(std::move(names));
}

static MenuLayout current_menu_layout(int width, int height) {
    return menu_layout(g_menu->page(), g_menu->style().full_screen, g_menu->selected(), width,
                       height);
}

static MenuLayout sync_pointer() {
    const auto [width, height] = g_menu->open() ? sys::display().size : sys::Size{};
    const auto layout = current_menu_layout(width, height);
    g_pointer.target(layout, g_menu->page(), g_menu->selected(),
                     !g_menu->open() || g_menu->capturing() || !g_menu_focused);
    return layout;
}

static void pointer_event(const sys::Event &event, const MenuLayout &layout) {
    if (event.type != Motion && event.type != MouseDown && event.type != MouseUp &&
        event.type != Wheel)
        return;
    g_pointer_position = {double(event.x), double(event.y)};
    auto [width, height] = sys::window_size();
    const auto point = layout.view.map(g_pointer_position, width, height);
    if (event.type == Motion) {
        g_pointer.motion(*g_menu, point, layout);
    } else if (event.type == Wheel) {
        g_pointer.wheel(*g_menu, event.dx, event.dy, point, layout);
    } else if (event.code == 1 || event.code == 3) {
        const auto button = event.code == 1 ? PointerButton::Left : PointerButton::Right;
        g_pointer.button(*g_menu, button, event.type == MouseDown, point, layout);
    }
}

static void sync_cursor() {
    sys::cursor(g_pointer.visible() && !g_store->effective().cursor);
}

static bool gameplay_mouse(OptionsContext context) {
    return g_menu_focused && (!g_menu || !g_menu->open()) && context == OptionsContext::Unavailable;
}

static void clear_mouse() {
    g_mouse_buttons.fill(false);
    g_wheel_up = g_wheel_down = false;
    g_mouse_x = g_mouse_y = 0;
    g_mouse_look[0] = g_mouse_look[1] = 0;
}

static bool process_event(const sys::Event &event, OptionsContext context) {
    if (event.type == Quit)
        std::exit(0);
    if (event.type == Focus)
        g_menu_focused = true;
    if (event.type == Blur) {
        g_menu_focused = false;
        std::fill(std::begin(g_keys), std::end(g_keys), false);
        clear_mouse();
    }
    if (g_menu_focused && (event.type == KeyDown || event.type == KeyUp) && event.code >= 0 &&
        event.code < binding::mouse)
        g_keys[event.code] = event.type == KeyDown;
    int code = 0;
    if (event.type == MouseDown)
        code = binding::mouse + event.code;
    if (event.type == Wheel && event.dy) {
        const bool up = event.dy > 0;
        code = up ? binding::wheel_up : binding::wheel_down;
    }
    if (gameplay_mouse(context)) {
        if (event.type == Motion) {
            g_mouse_x += event.dx;
            g_mouse_y += event.dy;
        } else if ((event.type == MouseDown || event.type == MouseUp) && event.code >= 0 &&
                   size_t(event.code) < g_mouse_buttons.size()) {
            g_mouse_buttons[event.code] = event.type == MouseDown;
        }
        g_wheel_up |= code == binding::wheel_up;
        g_wheel_down |= code == binding::wheel_down;
    }
    if (event.type == Devices)
        update_devices();
    if (!g_menu)
        return false;
    const auto &settings = g_store->effective();
    if (event.type == Devices || event.type == Remap)
        sync_prompt_devices(settings);
    if (event.type == KeyDown || event.type == MouseDown || event.type == Wheel ||
        event.type == Motion)
        g_prompt_devices.keyboard_mouse();
    OptionsKey key = OptionsKey::None;
    if (event.type == KeyDown && !event.repeat) {
        auto scan = event.code;
        key = options_action(scan);
        code = scan;
        if (!g_menu->open() && scan == binding::walk)
            g_walk = !g_walk;
    }
    if (event.type == Button) {
        g_pointer.hide();
        g_prompt_devices.gamepad();
        code = binding::pad + event.code;
        key = options_action(code);
    }
    if (event.type == Axis) {
        const auto input = event.code;
        if (event.value > binding::trigger_threshold) {
            if (input == 4)
                code = binding::lt;
            if (input == 5)
                code = binding::rt;
        }
        const bool left = input <= 1;
        const int deadzone = input >= 4
                                 ? 12
                                 : (left == bool(settings.stick_layout) ? settings.look_deadzone
                                                                        : settings.move_deadzone);
        if (binding::axis(event.value, deadzone) != 0) {
            g_pointer.hide();
            g_prompt_devices.gamepad();
        }
    }
    if (event.type == KeyDown)
        g_pointer.hide();
    if (event.type == Devices || event.type == Resize)
        g_pointer.cancel();
    if (event.type == Leave)
        g_pointer.hide();
    const auto layout = sync_pointer();
    if (g_menu->open() && g_menu->capturing() && code) {
        if (g_menu->binding_scheme() == int(code >= binding::pad))
            g_menu->capture(code);
        else if (key == OptionsKey::Back)
            g_menu->step(key);
        sync_pointer();
        sync_cursor();
        return true;
    }
    const bool was_open = g_menu->open();
    const auto devices = settings.devices;
    const auto plugged = settings.plugged;
    const auto automatic = settings.automatic;
    if (was_open)
        pointer_event(event, layout);
    g_menu->step(key);
    const auto &applied = g_store->effective();
    if (devices != applied.devices || plugged != applied.plugged || automatic != applied.automatic)
        sync_prompt_devices(applied);
    sync_pointer();
    sync_cursor();
    if (g_menu->take_quit())
        std::exit(0);
    if (was_open)
        std::fill(std::begin(g_keys), std::end(g_keys), false);
    return was_open;
}

// Include triggers in the mask so a capture cannot leak into play before release.
using binding::left_trigger, binding::right_trigger;

static uint32_t controller_buttons(const sys::PadState &pad) {
    auto buttons = pad.buttons;
    if (pad.axes[4] > binding::trigger_threshold)
        buttons |= 1u << left_trigger;
    if (pad.axes[5] > binding::trigger_threshold)
        buttons |= 1u << right_trigger;
    return buttons;
}

static void sample_player(const TsOptions &options, unsigned player) {
    int pad = player_controller(options, player);
    const bool keyboard_active = options.automatic ? player == 0 : options.devices[player] == 0;
    const bool connected = options.plugged[player] && (keyboard_active || pad);
    pad_host_player(player, connected);
    const auto state = sys::pad_state(pad);
    const uint32_t held = controller_buttons(state);
    g_menu_buttons[player] &= held;
    if (!connected)
        return;
    binding::Sample sample{g_keys,          g_mouse_buttons, g_mouse_look,
                           g_wheel_up,      g_wheel_down,    g_walk,
                           keyboard_active, pad != 0,        held & ~g_menu_buttons[player]};
    std::copy_n(state.axes.begin(), 4, sample.axes);
    binding::apply(options, sample);
}

static void sample_pad(bool owned, OptionsContext context) {
    pad_host_clear();
    pad_host_suppress(owned);
    const auto &options = g_store ? g_store->effective() : g_defaults;
    const int motion[] = {std::exchange(g_mouse_x, 0), std::exchange(g_mouse_y, 0)};
    const bool use_mouse = !owned && gameplay_mouse(context);
    if (!use_mouse)
        clear_mouse();
    const bool relative = use_mouse && options.raw_input;
    sys::relative_mouse(relative);
    binding::mouse_motion(options, motion, use_mouse, g_mouse_look);
    if (owned) {
        for (unsigned player = 0; player < 4; ++player)
            g_menu_buttons[player] =
                controller_buttons(sys::pad_state(player_controller(options, player)));
        return;
    }
    for (unsigned player = 0; player < 4; ++player)
        sample_player(options, player);
    g_wheel_up = g_wheel_down = false;
}

void pump(OptionsContext context) {
    sys::Event event;
    bool owned = g_menu && g_menu->open();
    while (sys::next_event(event, false))
        owned |= process_event(event, context);
    sample_pad(owned, context);
}

void wait(OptionsContext context) {
    sys::Event event;
    if (sys::next_event(event, true)) {
        if (event.type != Timeout)
            process_event(event, context);
    } else {
        g_menu->close();
        sync_pointer();
        sync_cursor();
    }
}

void suppress() {
    sample_pad(true, OptionsContext::Unavailable);
}
InputFamily family() {
    return g_prompt_devices.menu_family();
}

std::optional<MenuPoint> cursor(const MenuLayout &layout) {
    if (g_pointer.visible() && g_store->effective().cursor) {
        auto [w, h] = sys::window_size();
        if (layout.view.map(g_pointer_position, w, h))
            return layout.view.drawable(g_pointer_position, w, h);
    }
    return {};
}

void attach(OptionsMenu &menu, OptionsSettings &store) {
    g_menu = &menu;
    g_store = &store;
    g_menu->vibrate = [](int device, int power) -> std::string {
        const auto amplitude = static_cast<uint16_t>(65535 * power / 100);
        if (!sys::rumble(device, amplitude, amplitude))
            return "Vibration is unavailable";
        return {};
    };
    pad_host_rumble([](unsigned player, uint8_t small, uint8_t large) {
        const auto &options = g_store->effective();
        if (int pad = player_controller(options, player); pad && options.rumble) {
            const auto low = static_cast<uint16_t>(257 * large * options.rumble_power / 100);
            const auto high = static_cast<uint16_t>(small ? 65535 * options.rumble_power / 100 : 0);
            sys::rumble(pad, low, high);
        }
    });
    update_devices();
    sync_prompt_devices(g_store->effective());
}
} // namespace dfs::ui
