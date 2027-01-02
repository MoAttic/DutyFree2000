// SPDX-License-Identifier: GPL-3.0-or-later
// The mouse between two ticks, through the real pump of the window, the real engine and its queue,
// the guest pads and the player tick, up to the view of each picture. The window, the gamepad and
// the guest code are made up, so no device, no clock and no game byte is used.
#include "boot/game_look.h"
#include "client/in_events.h"
#include "client/in_public.h"
#include "dfs_check.h"
#include "fakes/fake_diagnostics.h"
#include "fakes/fake_input.h"
#include "g_joy_input.h"
#include "g_public.h"
#include "native_table.h"
#include "qcommon/com_public.h"
#include "renderer/r_public.h"
#include "sys/sys_interp.h"
#include "sys/sys_presenter.h"
#include "sys/sys_time.h"
#include "ui/ui_public.h"
#include <cmath>
#include <cstring>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

// The window that the renderer could open. No case shows a picture, so nothing asks for one.
namespace dfs::sys {
void open_window(Size) {}
bool window_open() {
    return false;
}
void save_display() {}
void restore_display() {}
std::string set_mode(Size, int, bool) {
    return {};
}
bool set_vsync(bool) {
    return true;
}
uint32_t display_refresh_mhz() {
    return 0;
}
std::vector<MoTechDisplayMode> display_modes() {
    return {};
}
Presenter &presenter() {
    throw std::logic_error("A test without a window asked for its presenter");
}
} // namespace dfs::sys

namespace {
using dfs::sys::EventType;
using dfs::sys::live_camera;

/** Places of us-2.0 in guest memory: two functions, two words and the records of a player. */
constexpr uint32_t kPlayerTick = 0x281248, kCurrentPlayer = 0x3AFA24, kCameraMode = 0x3AF9D4;
constexpr uint32_t kPlayer = 0x800000, kCombined = 0x700000;
constexpr uint32_t kFov = 0x104, kHeading = 0x114, kPitch = 0x11c, kCombinedAt = 0x6e8;
/** The camera of a scene, which looks where it wants. */
constexpr uint32_t kOrbitCamera = 5;
constexpr double kDegree = std::numbers::pi / 180.0;
/** The guest buttons that the left mouse button, Space, the south button of a gamepad and a wheel
 *  click up press by default. */
constexpr uint16_t kFire = 1u << 9, kAction = 1u << 14, kPrevious = 1u << 8;
constexpr int kSouth = 0;

std::vector<uint8_t> g_memory;
/** The guest buttons that the last tick read. */
uint16_t g_buttons = 0;

template <class T> T get(uint32_t at) {
    T value;
    std::memcpy(&value, g_memory.data() + at, sizeof value);
    return value;
}
template <class T> void put(uint32_t at, T value) {
    std::memcpy(g_memory.data() + at, &value, sizeof value);
}

/** The guest body of the player tick, which leaves the view as the host turned it. */
void player_body(uint8_t *, R5900Context *, PS2Runtime *) {}

/** The camera of the guest: looks from the eyes of the player and ends with the combined matrix. */
void camera_tick() {
    MoTechLook at{};
    at.yaw = static_cast<double>(get<float>(kPlayer + kHeading)) * kDegree;
    at.pitch = static_cast<double>(get<float>(kPlayer + kPitch)) * kDegree;
    MoTechLookBasis axes{};
    CHECK(motech_look_basis(&at, &axes) == MOTECH_OK);
    const MoTechVec3 &r = axes.right, &u = axes.up, &f = axes.forward;
    const float view[16] = {r.x, u.x, -f.x, 0, r.y, u.y, -f.y, 0, r.z, u.z, -f.z, 0, 0, 0, 0, 1};
    live_camera().capture(view);
    game_view_after_multiply(g_memory.data(), kCombined);
}

/** One field of the guest, which reads the pad as the simulation gives it. */
void guest_field(void *, double) {
    binding::pads().commit(0, dfs::sys::kNtscRate);
    const PadInput input = pad_input(0);
    g_buttons = input.buttons;
    GamePad pad{.connected = true, .buttons = input.buttons};
    pad.look = {input.look.yaw, input.look.pitch};
    game_feed_pad(0, pad);
    static PS2Runtime runtime{shim_imports()};
    R5900Context context{};
    game_promote_lookup(kPlayerTick)(g_memory.data(), &context, &runtime);
    camera_tick();
}

/** The game module over the made up guest. */
const MoTechGameModApi &made_up_game() {
    static const MoTechGameModApi api = [] {
        MoTechGameModApi out{};
        out.table = MOTECH_TABLE_HEADER(MoTechGameModApi);
        out.init = [](void *, const MoTechHost *) -> int { return MOTECH_OK; };
        out.shutdown = [](void *) {};
        out.tick = guest_field;
        out.render = [](void *, double) {};
        out.on_input = [](void *, const MoTechInputEvent *event) {
            binding::pads().handle(*event);
        };
        out.reseed = [](void *, uint64_t) {};
        out.state = [](void *, MoTechStateSet *) -> int { return MOTECH_OK; };
        out.on_event = [](void *, const MoTechTickEvent *) {};
        return out;
    }();
    return api;
}

/** One turn of the main loop: the pump, then the tick that hears it. */
void frame(dfs::Engine &engine) {
    dfs::ui::pump(OptionsContext::Unavailable, true, [&engine] { engine.pump_input(); });
    CHECK(engine.step());
}
/** What the renderer does before each picture of a running level. */
void listen() {
    dfs::ui::listen(OptionsContext::Unavailable);
}

void push(EventType type, int code = 0) {
    dfs::sys::Event event;
    event.type = type;
    event.code = code;
    dfs::test::fake_input().events.push_back(event);
}
void move(float dx, float dy = 0) {
    dfs::sys::Event event;
    event.type = EventType::Motion;
    event.dx = dx;
    event.dy = dy;
    dfs::test::fake_input().events.push_back(event);
}

/** Where a picture looks, in degrees. */
struct Shown {
    double yaw = 0, pitch = 0;
};
/** The view that the renderer gives a picture of a camera tick at a place. */
Shown picture(uint64_t tick, double alpha) {
    float view[16]{};
    const dfs::renderer::PictureAlpha placed(alpha);
    CHECK(dfs::renderer::interpolated_view(tick, view));
    return {std::atan2(static_cast<double>(view[2]), static_cast<double>(view[10])) / kDegree,
            -std::asin(static_cast<double>(view[6])) / kDegree};
}
/** The newest tick, and the one two ticks older that is on screen as a rule. */
uint64_t newest() {
    return live_camera().newest()->tick;
}
uint64_t on_screen() {
    return newest() - 2;
}
Shown guest() {
    return {static_cast<double>(get<float>(kPlayer + kHeading)),
            static_cast<double>(get<float>(kPlayer + kPitch))};
}
bool near(double a, double b, double slack = 2e-3) {
    return std::abs(a - b) <= slack;
}

/** Ends whatever a case left behind: a level view at rest with every tick on it. */
void rest(dfs::Engine &engine) {
    put(kCameraMode, 0u);
    put(kPlayer + kHeading, 0.0f);
    put(kPlayer + kPitch, 0.0f);
    live_camera().reset();
    for (int i = 0; i < 4; ++i) {
        frame(engine);
    }
    CHECK(guest().yaw == 0 && near(picture(on_screen(), 0.5).yaw, 0));
}

/** The degrees that one count turns the guest, measured by a tick. */
double degrees_per_count(dfs::Engine &engine) {
    rest(engine);
    move(100);
    frame(engine);
    const double each = guest().yaw / 100;
    CHECK(each < 0); // the mouse went right, and a positive yaw turns left
    return each;
}

/** A movement between two ticks turns the next extra picture, whether it shows the newest tick or
 *  an older one. The next tick turns the guest by it once, and no later picture turns again. */
void a_movement_turns_the_next_picture_once(dfs::Engine &engine, double each) {
    rest(engine);
    const uint64_t held = on_screen();
    move(40, -20);
    CHECK(near(picture(held, 0.25).yaw, 0)); // nobody has read the mouse yet
    listen();
    for (const uint64_t tick : {held, held + 1, held + 2}) {
        CHECK(near(picture(tick, 0.25).yaw, 40 * each));
        CHECK(near(picture(tick, 0.25).pitch, -20 * each));
    }
    move(20);
    listen();
    CHECK(near(picture(held, 0.5).yaw, 60 * each) && guest().yaw == 0);
    frame(engine);
    CHECK(near(guest().yaw, 60 * each) && near(guest().pitch, -20 * each));
    for (int later = 0; later < 4; ++later) {
        for (const double alpha : {0.0, 0.5, 1.0}) {
            const Shown shown = picture(on_screen(), alpha);
            CHECK(near(shown.yaw, 60 * each) && near(shown.pitch, -20 * each));
        }
        frame(engine);
        CHECK(near(guest().yaw, 60 * each));
    }
}

/** An even movement gives even pictures over the ticks too: each shows every count so far. */
void an_even_movement_gives_even_pictures(dfs::Engine &engine, double each) {
    constexpr int kPictures = 4, kTicks = 10;
    constexpr float kCounts = 6;
    rest(engine);
    double sent = 0;
    for (int tick = 0; tick < kTicks; ++tick) {
        for (int i = 0; i < kPictures; ++i) {
            move(kCounts);
            sent += static_cast<double>(kCounts);
            listen();
            CHECK(near(picture(on_screen(), double(i) / kPictures).yaw, sent * each));
        }
        frame(engine);
        CHECK(near(guest().yaw, sent * each, 5e-3));
    }
}

/** Every press that came and went between two ticks is down for the next tick and for no other,
 *  from the mouse, the keyboard, the wheel and a gamepad. */
void no_press_between_two_ticks_is_lost(dfs::Engine &engine) {
    auto &host = dfs::test::fake_input();
    const auto one_tick = [&engine](uint16_t button) {
        frame(engine);
        CHECK(g_buttons == button);
        frame(engine);
        CHECK(g_buttons == 0);
    };
    host.pads.push_back({});
    host.infos.push_back({7, MOTECH_PROMPT_PLAYSTATION, "Pad"});
    push(EventType::Devices);
    rest(engine);
    push(EventType::MouseDown, 1);
    listen();
    push(EventType::MouseUp, 1);
    listen();
    one_tick(kFire);
    push(EventType::KeyDown, binding::Space);
    push(EventType::KeyUp, binding::Space);
    listen();
    listen();
    one_tick(kAction);
    host.pads[0].buttons = 1u << kSouth;
    listen();
    host.pads[0].buttons = 0;
    listen();
    one_tick(kAction);
    dfs::sys::Event wheel;
    wheel.type = EventType::Wheel;
    wheel.dy = 1;
    host.events.push_back(wheel);
    listen();
    one_tick(kPrevious);
    // A button that is held stays down, and its release comes with the tick after it.
    push(EventType::MouseDown, 1);
    listen();
    frame(engine);
    frame(engine);
    CHECK(g_buttons == kFire);
    push(EventType::MouseUp, 1);
    listen();
    frame(engine);
    frame(engine);
    CHECK(g_buttons == 0);
    host.pads.clear();
    host.infos.clear();
    push(EventType::Devices);
    frame(engine);
}

/** A flick turns a picture no further past the drawn view than the limit, in every direction, and
 *  a scope makes the limit smaller. The guest still turns all of it. */
void a_fast_turn_stops_at_the_drawn_edge(dfs::Engine &engine, double each) {
    using dfs::look::kLateLimitDegrees;
    for (const float counts : {2000.0f, -2000.0f}) {
        rest(engine);
        move(counts);
        listen();
        const double way = counts > 0 ? -kLateLimitDegrees : kLateLimitDegrees;
        CHECK(near(picture(on_screen(), 0.5).yaw, way));
        frame(engine);
        CHECK(near(guest().yaw, static_cast<double>(counts) * each, 1e-2));
        CHECK(near(picture(on_screen(), 0.5).yaw, way));
        frame(engine); // the next view is the turned one now, so the picture is on its way there
        frame(engine);
        frame(engine);
        CHECK(near(picture(on_screen(), 0.5).yaw, guest().yaw, 1e-2));
    }
    rest(engine);
    move(900, -900);
    listen();
    const Shown both = picture(on_screen(), 0.0);
    CHECK(near(std::hypot(both.yaw, both.pitch), kLateLimitDegrees));
    CHECK(both.yaw < 0 && both.pitch > 0);
    frame(engine);
    put(kPlayer + kFov, 15.0f);
    rest(engine);
    move(8000);
    listen();
    CHECK(near(picture(on_screen(), 0.0).yaw, -kLateLimitDegrees / 4));
    put(kPlayer + kFov, 60.0f);
    frame(engine);
}

/** A scene looks where it wants, and the free mouse of a menu turns nothing. */
void what_the_mouse_does_not_lead_stays(dfs::Engine &engine, double each) {
    rest(engine);
    put(kCameraMode, kOrbitCamera);
    frame(engine);
    move(40);
    listen();
    for (const uint64_t tick : {on_screen(), newest()}) {
        CHECK(near(picture(tick, 0.0).yaw, 0));
    }
    frame(engine);
    CHECK(near(guest().yaw, 40 * each));
    rest(engine);
    move(40);
    dfs::ui::listen(OptionsContext::Pause);
    CHECK(near(picture(on_screen(), 0.0).yaw, 0));
    frame(engine);
    CHECK(guest().yaw == 0);
}
} // namespace

int main() {
    test_begin();
    dfs::sys::fake_diagnostics().native_promote = true;
    g_memory.resize(PS2_RAM_SIZE);
    CHECK(game_register_native_promotions("us-2.0"));
    game_set_body_runner(player_body);
    put(kCurrentPlayer, kPlayer);
    put(kPlayer + kCombinedAt, kCombined);
    put(kPlayer + kFov, 60.0f);
    dfs::look::start([](unsigned player) { return std::optional<unsigned>(player); });
    dfs::renderer::Host host{};
    host.in_gameplay = [] { return true; };
    host.late_look = dfs::look::late;
    dfs::renderer::configure(host);
    {
        dfs::Engine engine("/user");
        engine.add_plugin(MOTECH_PLUGIN_INPUT, "late_look.input", host_input().api());
        engine.boot("late_look", made_up_game());
        const double each = degrees_per_count(engine);
        a_movement_turns_the_next_picture_once(engine, each);
        an_even_movement_gives_even_pictures(engine, each);
        no_press_between_two_ticks_is_lost(engine);
        a_fast_turn_stops_at_the_drawn_edge(engine, each);
        what_the_mouse_does_not_lead_stays(engine, each);
    }
    dfs::renderer::configure({});
    dfs::look::stop();
    return test_finish();
}
