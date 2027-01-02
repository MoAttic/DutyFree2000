// SPDX-License-Identifier: GPL-3.0-or-later
// Host input of the game and the options menu: keys, mouse and pads to the guest pad, the menu
// that takes the devices away, pointer use and binding capture. The host events and the window are
// faked at the sys seam, so no SDL, window, device or profile folder is used.
#include "audio_fake.h"
#include "client/in_events.h"
#include "client/in_public.h"
#include "dfs_check.h"
#include "fakes/fake_input.h"
#include "menu_art_fake.h"
#include "sys/sys_public.h"
#include "ui/ui_public.h"
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {
using dfs::test::fake_input;
auto &g_host = fake_input();
} // namespace

namespace {
using dfs::sys::Event;
using dfs::sys::EventType;

/** Menu settings held in memory over the real audio table. */
struct Settings : AudioSettings {
    TsOptions value;
    /** The clicks are placed for a menu that fills the 4 by 3 area of this drawable. */
    Settings() {
        value.widescreen = 0;
    }
    const TsOptions &effective() const override {
        return value;
    }
    std::string request(const TsOptions &next) override {
        value = next;
        return {};
    }
};

void push(EventType type, int code = 0, int value = 0) {
    Event e;
    e.type = type;
    e.code = code;
    e.value = value;
    g_host.events.push_back(e);
}
void key_down(int scancode) {
    push(EventType::KeyDown, scancode);
}
void key_up(int scancode) {
    push(EventType::KeyUp, scancode);
}
void press(int scancode) {
    key_down(scancode);
    key_up(scancode);
}
void mouse(EventType type, int button, int x = 0, int y = 0) {
    Event e;
    e.type = type;
    e.code = button;
    e.x = x;
    e.y = y;
    g_host.events.push_back(e);
}
void click(int button, int x, int y) {
    mouse(EventType::MouseDown, button, x, y);
    mouse(EventType::MouseUp, button, x, y);
}
void motion(int x, int y, float dx = 0, float dy = 0) {
    Event e;
    e.type = EventType::Motion;
    e.x = x;
    e.y = y;
    e.dx = dx;
    e.dy = dy;
    g_host.events.push_back(e);
}
void wheel(int direction) {
    Event e;
    e.type = EventType::Wheel;
    e.dy = direction;
    g_host.events.push_back(e);
}

/** SDL numbers of the pad controls the cases use. */
constexpr int kSouth = 0, kLeftShoulder = 9, kRightShoulder = 10, kDpadDown = 12;
constexpr int kLeftX = 0, kLeftY = 1, kRightX = 2, kRightY = 3, kLeftTrigger = 4, kRightTrigger = 5;
void hold(int button, bool down) {
    const uint32_t bit = 1u << button;
    uint32_t &buttons = g_host.pads.at(0).buttons;
    buttons = down ? buttons | bit : buttons & ~bit;
}
void tilt(int axis, int16_t value) {
    g_host.pads.at(0).axes[size_t(axis)] = value;
}

/** One host poll in gameplay: the events, which the engine hands to the guest pads. */
void poll(OptionsContext context = OptionsContext::Unavailable) {
    // Unavailable is what the game reports in a level, where the helpers play.
    dfs::ui::pump(context, context == OptionsContext::Unavailable, [] {
        const MoTechInputApi &input = host_input().api();
        MoTechInputEvent event;
        while (input.poll(input.self, &event)) {
            binding::pads().handle(event);
        }
    });
}

/** One PS2 field: each player commits its buttons before the guest reads its pad. */
void field() {
    constexpr MoTechTickRate rate = {60000, 1001 * MOTECH_NS_PER_SECOND};
    for (unsigned player = 0; player < kInputPlayers; ++player) {
        binding::pads().commit(player, rate);
    }
}

/** One turn of the main loop in gameplay: the events, then the field that hears them. */
void frame(OptionsContext context = OptionsContext::Unavailable) {
    poll(context);
    field();
}

/** The menu loop: one host event at a time until the queue is empty. */
void deliver(OptionsMenu &menu, OptionsContext context) {
    while (!g_host.events.empty()) {
        dfs::ui::wait(context);
        menu.advance(1.0 / 60);
    }
}

bool axes_are(int rx, int ry, int lx, int ly) {
    const PadInput in = pad_input(0);
    return in.axes[0] == rx && in.axes[1] == ry && in.axes[2] == lx && in.axes[3] == ly;
}

void keys_drive_the_sticks_and_buttons() {
    key_down(26); // W
    key_down(binding::Space);
    frame();
    CHECK(pad_input(0).axes[3] == 0 && pad_input(0).axes[2] == 128 && (pad_held(0) & (1u << 14)));
    CHECK(g_host.mouse_captured);
    key_up(binding::Space);
    key_up(26);
    key_down(7);  // D
    key_down(12); // I
    key_down(15); // L
    key_down(binding::Up);
    frame();
    CHECK(axes_are(255, 255, 255, 128));
    CHECK(!(pad_held(0) & (1u << 14)) && (pad_held(0) & (1u << 4)));
    push(EventType::Blur);
    frame();
    CHECK(axes_are(128, 128, 128, 128) && pad_held(0) == 0);
    push(EventType::Focus);
    frame();
}

void pads_and_the_mouse_reach_the_guest() {
    g_host.pads.push_back({});
    g_host.infos.push_back({7, MOTECH_PROMPT_PLAYSTATION, "Pad"});
    push(EventType::Devices);
    frame();
    hold(kLeftShoulder, true);
    hold(kRightShoulder, true);
    frame();
    CHECK(!pad_suppressed() && pad_held(0) == 0x0300);
    hold(kRightShoulder, false);
    // The move stick sits in a corner, which the engine cuts back to the circle. The default look
    // is inverted, so the right stick pulled down reaches the guest as up.
    tilt(kLeftX, 32767);
    tilt(kLeftY, -32768);
    tilt(kRightX, -32768);
    tilt(kRightY, 32767);
    tilt(kRightTrigger, 12384); // a pad trigger reads 0 at rest and 32767 pressed
    frame();
    CHECK(pad_held(0) == 0x0900);
    CHECK(axes_are(0, 0, 217, 37));
    tilt(kRightTrigger, 0);
    tilt(kLeftTrigger, 32767);
    hold(kLeftShoulder, false);
    hold(kRightShoulder, true);
    frame();
    CHECK(pad_held(0) == 0x0600);
    tilt(kLeftTrigger, 0);
    hold(kRightShoulder, false);
    hold(kSouth, true);
    key_down(4);  // A
    key_down(22); // S
    key_down(21); // R
    mouse(EventType::MouseDown, 1);
    motion(0, 0, 400, -400);
    frame();
    CHECK(pad_held(0) == 0xc200);
    // The mouse turns the view to the right and up, and the right stick keeps what the pad said.
    CHECK(axes_are(0, 0, 0, 255));
    CHECK(pad_input(0).look.yaw < 0 && pad_input(0).look.pitch > 0);
    g_host.pads.clear();
    g_host.infos.clear();
    push(EventType::Devices);
    key_up(21);
    key_up(4);
    key_up(22);
    mouse(EventType::MouseUp, 1);
    mouse(EventType::MouseDown, 3);
    frame();
    for (int direction : {1, -1}) {
        wheel(direction);
        frame();
        CHECK(pad_held(0) == (direction > 0 ? 0x0900 : 0x0a00));
        frame();
        CHECK(pad_held(0) == 0x0800);
    }
    push(EventType::Blur);
    frame();
    CHECK(!pad_held(0) && !g_host.mouse_captured);
    push(EventType::Focus);
    frame();
    CHECK(!pad_held(0) && g_host.mouse_captured);
    mouse(EventType::MouseDown, 1);
    frame();
    CHECK(pad_held(0) == 0x0200);
    mouse(EventType::MouseUp, 1);
    frame();
}

/** On a turned picture a movement on the glass turns the view as the player sees it: the same
 *  right and up as on an upright one comes from right and down at 90 and from left and up at 270.
 */
void a_turned_picture_turns_the_mouse_movement() {
    for (const auto &[turns, dx, dy] :
         {std::tuple{1U, 400.0f, 400.0f}, std::tuple{3U, -400.0f, -400.0f}}) {
        dfs::sys::set_screen_turns(turns);
        motion(0, 0, dx, dy);
        frame();
        CHECK(pad_input(0).look.yaw < 0 && pad_input(0).look.pitch > 0);
    }
    dfs::sys::set_screen_turns(0);
}

/** At every turn a click on the glass reaches the row that is drawn under it: the click for the
 *  right arrow of the tab lies where the turn put that arrow. */
void a_turned_picture_turns_the_menu_pointer() {
    static constexpr int kWide = 1280, kHigh = 896, kArrowX = 1090, kArrowY = 120;
    const auto on_glass = [](uint32_t turns) {
        const std::pair<int, int> places[] = {{kArrowX, kArrowY},
                                              {kHigh - kArrowY, kArrowX},
                                              {kWide - kArrowX, kHigh - kArrowY},
                                              {kArrowY, kWide - kArrowX}};
        return places[turns];
    };
    const auto tab_after_click = [](uint32_t turns, std::pair<int, int> at) {
        Settings settings;
        OptionsMenu menu(settings);
        dfs::ui::attach(menu, settings, nullptr);
        dfs::sys::set_screen_turns(turns);
        menu.open(OptionsContext::Pause);
        push(EventType::Focus);
        motion(at.first, at.second);
        click(1, at.first, at.second);
        deliver(menu, OptionsContext::Pause);
        const std::string title = menu.title();
        menu.close();
        dfs::sys::set_screen_turns(0);
        return title;
    };
    const std::string first = tab_after_click(0, {640, 300});
    const std::string next = tab_after_click(0, on_glass(0));
    CHECK(next != first);
    for (uint32_t turns = 1; turns < 4; ++turns) {
        CHECK(tab_after_click(turns, on_glass(turns)) == next);
        CHECK(tab_after_click(turns, on_glass(0)) == first);
    }
}

// A press and its release reach the host within one field, well under 16 ms.
void clicks_shorter_than_a_field_reach_one_field() {
    constexpr uint16_t kFire = 1u << 9, kAlternate = 1u << 11, kAction = 1u << 14, kMenu = 1u << 3;
    const auto seen_once = [](uint16_t bit) {
        field();
        CHECK(pad_held(0) == bit);
        field();
        CHECK(pad_held(0) == 0);
    };
    frame();
    click(1, 0, 0);
    poll();
    seen_once(kFire);
    // The release arrives in a later poll, and the host polls again, before the field.
    mouse(EventType::MouseDown, 1);
    poll();
    mouse(EventType::MouseUp, 1);
    poll();
    poll();
    seen_once(kFire);
    click(3, 0, 0);
    poll();
    seen_once(kAlternate);
    press(binding::Space);
    poll();
    seen_once(kAction);
    press(binding::Esc);
    poll();
    seen_once(kMenu);
    // One click in every field is seen by every field.
    for (int i = 0; i < 8; ++i) {
        click(1, 0, 0);
        frame();
        CHECK(pad_held(0) == kFire);
    }
    frame();
    CHECK(pad_held(0) == 0);
}

// A title, intro or loading screen has no menu, but it is no level either: the mouse stays free
// and its cursor shows once it moves, until a pad is used.
void a_screen_outside_a_level_keeps_the_mouse_free() {
    const auto title = [] {
        dfs::ui::pump(OptionsContext::Unavailable, false, [] {
            const MoTechInputApi &input = host_input().api();
            MoTechInputEvent event;
            while (input.poll(input.self, &event)) {
                binding::pads().handle(event);
            }
        });
    };
    frame();
    CHECK(g_host.mouse_captured);
    title();
    CHECK(!g_host.mouse_captured);
    push(EventType::Motion);
    title();
    CHECK(!g_host.mouse_captured && g_host.cursor_shown);
    push(EventType::Button, kSouth);
    title();
    CHECK(!g_host.cursor_shown);
    frame();
    CHECK(g_host.mouse_captured && !g_host.cursor_shown);
}

void a_guest_menu_takes_the_keys_without_the_mouse() {
    const struct {
        int key;
        unsigned bit;
    } bindings[] = {{binding::Tab, 0},
                    {binding::Esc, 3},
                    {19, 3},
                    {binding::Up, 4},
                    {binding::Right, 5},
                    {binding::Down, 6},
                    {binding::Left, 7},
                    {20, 8},
                    {8, 9},
                    {binding::RightShift, 10},
                    {binding::RightCtrl, 11},
                    {25, 12},
                    {6, 13},
                    {binding::Backspace, 13},
                    {binding::Enter, 14},
                    {binding::KeypadEnter, 14},
                    {binding::Space, 14},
                    {9, 15}};
    for (const auto &binding : bindings) {
        key_down(binding.key);
        frame(OptionsContext::Main);
        CHECK(pad_held(0) == (1u << binding.bit) && !g_host.mouse_captured);
        key_up(binding.key);
    }
    frame(OptionsContext::Main);
}

void the_menu_owns_the_devices(OptionsMenu &menu, Settings &settings) {
    menu.open(OptionsContext::Main);
    press(binding::Right);
    press(binding::Down);
    press(binding::Enter);
    key_down(26); // W, which the game must not see
    frame(OptionsContext::Main);
    CHECK(menu.page() == Page::Output);
    CHECK(pad_suppressed() && pad_held(0) == 0 && !g_host.mouse_captured);
    // Master volume is the first row of the Output page.
    press(binding::Left);
    // The change applies at once, so one Escape leaves the page and one closes the menu.
    press(binding::Esc);
    press(binding::Esc);
    deliver(menu, OptionsContext::Main);
    CHECK(!menu.open() && settings.shown(5) == "95");
}

void the_pointer_works_the_menu(OptionsMenu &menu, Settings &settings) {
    menu.open(OptionsContext::Pause);
    push(EventType::Focus);
    // A unit is 1.87 pixels and the canvas starts at x 42. The right arrow of the tab is at x 1090
    // and y 120, the second page of the tab at y 348, and the bar of the first row from x 281 to
    // 759 at y 428.
    motion(640, 300);
    click(1, 1090, 120);
    click(3, 0, 348);
    click(1, 640, 348);
    push(EventType::Axis, kLeftX, 20000);
    click(1, 330, 428);
    motion(330, 428);
    push(EventType::Button, kDpadDown);
    click(1, 330, 428);
    motion(330, 428);
    click(1, 330, 428);
    // The right button leaves the page and then the menu.
    click(3, 640, 348);
    click(3, 640, 348);
    deliver(menu, OptionsContext::Pause);
    CHECK(!menu.open());
    CHECK(settings.shown(5) == "90" && settings.shown(1) == "100");
}

/** No menu of the game takes touch: fingers on a tab, a page and a row change nothing. */
void the_menu_ignores_touch(OptionsMenu &menu, Settings &settings) {
    menu.open(OptionsContext::Pause);
    const Page page = menu.page();
    const auto selected = menu.selected();
    const std::string row = settings.shown(5);
    // Where the_pointer_works_the_menu clicks, as fractions of the 1280 by 896 window.
    for (const auto &[x, y] : {std::pair{1090, 120}, std::pair{640, 348}, std::pair{330, 428}}) {
        for (const EventType type :
             {EventType::TouchDown, EventType::TouchUp, EventType::TouchCancel}) {
            Event e;
            e.type = type;
            e.dx = static_cast<float>(x) / 1280.0f;
            e.dy = static_cast<float>(y) / 896.0f;
            g_host.events.push_back(e);
        }
    }
    deliver(menu, OptionsContext::Pause);
    CHECK(g_host.events.empty());
    CHECK(menu.open() && menu.page() == page && menu.selected() == selected);
    CHECK(settings.shown(5) == row);
    menu.close();
}

/** The menu draws its own cursor in a style that has pictures, and the system shows none then. */
void the_menu_draws_its_cursor(OptionsMenu &menu, Settings &settings) {
    const auto shown = [&](int style) {
        settings.value.cursor = style;
        motion(640, 300);
        deliver(menu, OptionsContext::Pause);
        return dfs::ui::cursor(menu_layout(menu.part(), menu.selected(), 1194, 896));
    };
    menu.open(OptionsContext::Pause);
    CHECK(!shown(kCursorNone) && g_host.cursor_shown);
    const auto drawn = shown(0);
    CHECK(drawn && drawn->sheet == dfs::sys::menu_cursor(0) && !g_host.cursor_shown);
    settings.value.cursor = kCursorNone;
    menu.close();
}

void bindings_are_captured_and_played(OptionsMenu &menu, Settings &settings) {
    menu.open(OptionsContext::Pause);
    // Controls is the third tab and Buttons its last page.
    press(binding::Right);
    press(binding::Right);
    press(binding::Up);
    press(binding::Enter);
    const auto capture = [] {
        press(binding::Down);
        press(binding::Down);
        press(binding::Enter);
    };
    press(binding::Down);
    capture();
    click(2, 0, 0);
    press(binding::Up);
    press(binding::Up);
    press(binding::Right);
    capture();
    wheel(-1);
    for (int i = 0; i < 3; ++i)
        press(binding::Up);
    press(binding::Right);
    press(binding::Down);
    capture();
    push(EventType::Axis, kLeftTrigger, 10157); // one short of 31 percent
    push(EventType::Axis, kRightTrigger, 10158);
    // One Escape for each level closes the menu.
    press(binding::Esc);
    press(binding::Esc);
    deliver(menu, OptionsContext::Pause);
    CHECK(!menu.open());
    CHECK(settings.value.bindings[0][0][0] == binding::mouse + 2);
    CHECK(settings.value.bindings[0][1][0] == binding::wheel_down);
    CHECK(settings.value.bindings[1][1][0] == binding::rt);
    frame();
    CHECK(!pad_suppressed() && !pad_held(0) && g_host.mouse_captured);
    mouse(EventType::MouseDown, 2);
    wheel(-1);
    frame();
    CHECK(pad_held(0) == 0x0203);
    mouse(EventType::MouseUp, 2);
    frame();
}

/** The sensors run only in play with the setting on, and their readings turn the view while the
 *  stick is held. */
void the_gyro_turns_the_view_in_play(OptionsMenu &menu, Settings &settings) {
    g_host.pads.push_back({});
    g_host.infos.push_back({7, MOTECH_PROMPT_PLAYSTATION, "Pad"});
    push(EventType::Devices);
    frame();
    CHECK(g_host.switched == 0);
    settings.value.gyro_mode = MOTECH_GYRO_ALWAYS_ON;
    frame();
    frame();
    CHECK(g_host.sensing == std::set<uint32_t>{7} && g_host.switched == 1);
    uint64_t now = 1;
    const auto spin = [&now] {
        for (int i = 0; i < 5; ++i) {
            Event e;
            e.type = EventType::Sensor;
            now += 4'000'000;
            e.reading = {now, 7, MOTECH_INPUT_GYRO, {0, 1, 0}};
            g_host.events.push_back(e);
        }
    };
    tilt(kRightX, 32767);
    spin();
    frame();
    CHECK(pad_input(0).axes[0] == 255 && pad_input(0).look.yaw > 0);
    frame();
    CHECK(pad_input(0).axes[0] == 255 && pad_input(0).look == LookTurn{});
    // The menu stops the sensors, and a reading that was on its way turns nothing later.
    menu.open(OptionsContext::Pause);
    spin();
    poll(OptionsContext::Pause);
    CHECK(g_host.sensing.empty() && g_host.switched == 2);
    menu.close();
    frame();
    CHECK(g_host.sensing.size() == 1 && pad_input(0).look == LookTurn{});
    settings.value.gyro_mode = MOTECH_GYRO_OFF;
    frame();
    CHECK(g_host.sensing.empty());
    tilt(kRightX, 0);
    g_host.pads.clear();
    g_host.infos.clear();
    push(EventType::Devices);
    frame();
}

void prompts_rumble_and_a_broken_queue(OptionsMenu &menu) {
    g_host.pads.push_back({});
    g_host.infos.push_back({7, MOTECH_PROMPT_PLAYSTATION, "Pad"});
    push(EventType::Devices);
    push(EventType::Button, kSouth);
    frame();
    CHECK(dfs::ui::family() == MOTECH_PROMPT_PLAYSTATION);
    pad_rumble(0, 1, 100);
    CHECK(g_host.rumbles.size() == 1 && g_host.rumbles[0].starts_with("1 "));
    CHECK(menu.vibrate(1, 100).empty() && g_host.rumbles.back() == "1 65535 65535");
    menu.open(OptionsContext::Pause);
    g_host.queue_broken = true;
    dfs::ui::wait(OptionsContext::Pause);
    CHECK(!menu.open());
}
/** One host poll whose engine side is the console alone, which hears every input first. */
void console_poll(MoTechConsole *console) {
    dfs::ui::pump(OptionsContext::Unavailable, true, [console] {
        const MoTechInputApi &input = host_input().api();
        MoTechInputEvent event;
        while (input.poll(input.self, &event)) {
            if (!motech_console_handle_input(console, &event)) {
                binding::pads().handle(event);
            }
        }
    });
    field();
}

void type(const char *text) {
    Event e;
    e.type = EventType::Text;
    e.text = text;
    g_host.events.push_back(e);
}

void an_open_console_takes_the_keys() {
    constexpr int kW = 26, kPageUp = 75;
    const std::unique_ptr<MoTechCvarRegistry, decltype(&motech_cvar_registry_destroy)> cvars(
        motech_cvar_registry_create(), motech_cvar_registry_destroy);
    const std::unique_ptr<MoTechConsole, decltype(&motech_console_destroy)> console(
        motech_console_create(cvars.get()), motech_console_destroy);
    MoTechConsole *shown = console.get();
    motech_console_set_toggle_source(shown, binding::source_of(binding::Grave));
    Settings settings;
    settings.value.console_key = binding::Grave;
    OptionsMenu menu(settings);
    dfs::ui::attach(menu, settings, shown);
    g_host.events.clear();
    push(EventType::Focus);
    key_down(kW);
    console_poll(shown);
    CHECK(pad_input(0).axes[3] == 0 && !g_host.text_input);
    key_down(binding::Grave);
    console_poll(shown);
    CHECK(motech_console_is_open(shown) && g_host.text_input);
    // The key that was held lets go of the guest, and a repeat of the console key keeps it open.
    Event repeat;
    repeat.type = EventType::KeyDown;
    repeat.code = binding::Grave;
    repeat.repeat = true;
    g_host.events.push_back(repeat);
    console_poll(shown);
    console_poll(shown);
    CHECK(motech_console_is_open(shown) && pad_suppressed() && !g_host.mouse_captured);
    key_up(binding::Grave);
    key_up(kW);
    type("echo h\xc3\xa9i");
    press(binding::Enter);
    type("dra");
    press(binding::Up);
    console_poll(shown);
    CHECK(motech_console_log_count(shown) == 2 && motech_console_log_is_command(shown, 0));
    CHECK(std::string(motech_console_log_line(shown, 1)) == "hi");
    CHECK(std::string(motech_console_input_line(shown)) == "echo hi");
    press(binding::Down);
    console_poll(shown);
    CHECK(std::string(motech_console_input_line(shown)) == "dra");
    // PageUp and the wheel leave the newest line, and a submit returns to it.
    press(kPageUp);
    console_poll(shown);
    CHECK(motech_console_scroll_offset(shown) == 1);
    Event wheel;
    wheel.type = EventType::Wheel;
    wheel.dy = -1;
    g_host.events.push_back(wheel);
    console_poll(shown);
    CHECK(motech_console_scroll_offset(shown) == 0);
    wheel.dy = 1;
    g_host.events.push_back(wheel);
    press(binding::Enter);
    console_poll(shown);
    CHECK(motech_console_scroll_offset(shown) == 0 && !menu.open());
    // Escape stays with the console, and the console key closes it.
    press(binding::Esc);
    console_poll(shown);
    CHECK(!menu.open() && motech_console_is_open(shown));
    press(binding::Grave);
    console_poll(shown);
    CHECK(!motech_console_is_open(shown) && !g_host.text_input);
    console_poll(shown);
    CHECK(!pad_suppressed() && pad_input(0).axes[3] == 128);
    // A menu that opens takes the devices from the console.
    motech_console_set_open(shown, true);
    menu.open(OptionsContext::Pause);
    console_poll(shown);
    CHECK(!motech_console_is_open(shown));
    menu.close();
    dfs::ui::attach(menu, settings, nullptr);
}
} // namespace

int main() {
    test_begin();
    use_fake_art();
    keys_drive_the_sticks_and_buttons();
    pads_and_the_mouse_reach_the_guest();
    a_turned_picture_turns_the_mouse_movement();
    clicks_shorter_than_a_field_reach_one_field();
    Settings settings;
    OptionsMenu menu(settings);
    dfs::ui::attach(menu, settings, nullptr);
    a_screen_outside_a_level_keeps_the_mouse_free();
    a_guest_menu_takes_the_keys_without_the_mouse();
    the_menu_owns_the_devices(menu, settings);
    the_pointer_works_the_menu(menu, settings);
    the_menu_ignores_touch(menu, settings);
    the_menu_draws_its_cursor(menu, settings);
    bindings_are_captured_and_played(menu, settings);
    the_gyro_turns_the_view_in_play(menu, settings);
    prompts_rumble_and_a_broken_queue(menu);
    g_host.queue_broken = false;
    a_turned_picture_turns_the_menu_pointer();
    an_open_console_takes_the_keys();
    return test_finish();
}
