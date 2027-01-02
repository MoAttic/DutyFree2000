// SPDX-License-Identifier: GPL-3.0-or-later
// The mouse look from the counts of a mouse to the two view angles of the guest. The mouse, the
// clock and the guest functions are made up, so no case waits and no game byte is used.
#include "boot/game_look.h"
#include "client/in_public.h"
#include "dfs_check.h"
#include "fakes/fake_diagnostics.h"
#include "g_joy_input.h"
#include "g_public.h"
#include "native_table.h"
#include "sys/sys_time.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <numbers>
#include <optional>
#include <vector>

namespace {
using binding::MouseLook;
constexpr MoTechTickRate kRate = dfs::sys::kNtscRate;
/** The degrees one count turns at a sensitivity of 100. */
constexpr double kDegreesPerCount = 0.022;
constexpr double kDegreesPerUnit = 360.0 / 4294967296.0;

InputOptions options() {
    InputOptions out{};
    out.mouse_sensitivity = out.vertical_ratio = 100;
    return out;
}

double degrees(int32_t units) {
    return units * kDegreesPerUnit;
}

bool near(double a, double b, double slack = 1e-6) {
    return std::abs(a - b) <= slack;
}

/** One poll and the tick that takes it. */
LookTurn tick(MouseLook &look, const InputOptions &with, float dx, float dy = 0) {
    look.turn(with, {.counts = {dx, dy}}, kRate);
    return look.take();
}

/** The turns of each tick of one second, for a mouse that moves evenly and reports at a rate. */
struct Second {
    double turned = 0, worst = 0;
};
Second even_motion(int report_hz, double counts_per_second) {
    MouseLook look;
    const InputOptions with = options();
    const double per_report = counts_per_second / report_hz;
    Second out;
    int sent = 0;
    for (uint64_t at = 1; at <= 60; ++at) {
        const double now = static_cast<double>(motech_tick_rate_time_ns(kRate, at)) / 1e9;
        const int due = static_cast<int>(now * report_hz);
        const double counts = (due - sent) * per_report;
        sent = due;
        const double turned = -degrees(tick(look, with, static_cast<float>(counts)).yaw);
        out.turned += turned;
        out.worst = std::max(out.worst, std::abs(turned - counts * kDegreesPerCount));
    }
    CHECK(near(out.turned, sent * per_report * kDegreesPerCount, 1e-4));
    return out;
}

/** Every tick turns by exactly what the mouse did, from a crawl to a flick, at every report rate.
 */
void every_count_turns_in_its_own_tick() {
    for (const int report_hz : {60, 125, 1000, 8000}) {
        for (const double speed : {30.0, 720.0, 9000.0, 60000.0}) {
            const Second run = even_motion(report_hz, speed);
            CHECK(run.worst < 1e-4);
        }
    }
    MouseLook look;
    // One count is no dead zone, and a flick past half a turn a second is not held back.
    CHECK(near(degrees(tick(look, options(), 1).yaw), -kDegreesPerCount));
    CHECK(near(degrees(tick(look, options(), 5000).yaw), -5000 * kDegreesPerCount));
    CHECK((tick(look, options(), 0) == LookTurn{}));
}

/** Down is down, Invert Y turns it over, and the vertical ratio and the zoom scale it. */
void the_options_shape_the_turn() {
    MouseLook look;
    InputOptions with = options();
    CHECK(near(degrees(tick(look, with, 0, 10).pitch), -10 * kDegreesPerCount));
    with.invert_y = 1;
    CHECK(near(degrees(tick(look, with, 0, 10).pitch), 10 * kDegreesPerCount));
    with = options();
    with.vertical_ratio = 50;
    CHECK(near(degrees(tick(look, with, 0, 10).pitch), -5 * kDegreesPerCount));
    look.settle({0, 0, 0.25f});
    CHECK(near(degrees(tick(look, options(), 40).yaw), -10 * kDegreesPerCount));
    with = options();
    with.acceleration = 1;
    with.accel_strength = 100;
    look.settle({0, 0, 1});
    // At 180 degrees a second acceleration counts in full.
    const auto full = static_cast<float>(180.0 * 1001 / 60000 / kDegreesPerCount);
    CHECK(near(degrees(tick(look, with, full).yaw),
               -2.0 * static_cast<double>(full) * kDegreesPerCount, 1e-4));
    with = options();
    with.smoothing = 55;
    look.release();
    CHECK(near(degrees(tick(look, with, 100).yaw), -50 * kDegreesPerCount));
    look.release();
    CHECK(near(degrees(tick(look, with, 0).yaw), 0));
}

/** The gyro turns the view by its own angle beside the mouse. Invert Y of the mouse leaves it
 * alone, a scope slows both, and the limit of the pitch holds both. */
void the_gyro_adds_to_the_mouse() {
    MouseLook look;
    InputOptions with = options();
    with.invert_y = 1;
    const double angle = std::numbers::pi / 180.0;
    look.turn(with, {{100, 0}, {5 * angle, 2 * angle}}, kRate);
    const LookTurn both = look.take();
    CHECK(near(degrees(both.yaw), 5 - 100 * kDegreesPerCount) && near(degrees(both.pitch), 2));
    look.settle({0, 0, 0.5f});
    look.turn(with, {.gyro = {4 * angle, 0}}, kRate);
    CHECK(near(degrees(look.take().yaw), 2));
    look.settle({0, 49, 1, true});
    CHECK(look.aiming());
    look.turn(with, {.gyro = {0, 4 * angle}}, kRate);
    CHECK(near(degrees(look.take().pitch), 1, 1e-4));
}

/** A placement drops what the mouse did before it, and the next motion turns the new view. */
void a_placement_resets_the_mailbox() {
    MouseLook look;
    const InputOptions with = options();
    tick(look, with, 300, 200);
    look.turn(with, {{500, 500}, {0.1, 0.1}}, kRate);
    look.place({90, 0, 1});
    CHECK((look.take() == LookTurn{}));
    CHECK((tick(look, with, 700, 700) == LookTurn{})); // gathered before the poll heard of it
    CHECK(near(degrees(tick(look, with, 10).yaw), -10 * kDegreesPerCount));
    // A camera cut does the same and stays where the guest last looked.
    look.settle({120, 45, 1});
    tick(look, with, 0);
    look.cut();
    CHECK((tick(look, with, 900, 900) == LookTurn{}));
    CHECK(near(degrees(tick(look, with, 0, -1000).pitch), 5));
}

/** The look goes on from where the sticks and the limits of the guest left the view. */
void the_guest_keeps_its_limits() {
    MouseLook look;
    const InputOptions with = options();
    look.settle({350, 50, 1});
    CHECK((tick(look, with, 0, -1000) == LookTurn{})); // the view is at its limit
    CHECK(near(degrees(tick(look, with, 0, 1).pitch), -kDegreesPerCount));
    // A stick turned the guest across the full circle. The mouse turns none of that again.
    look.settle({10, 0, 1});
    const LookTurn turn = tick(look, with, 100);
    CHECK(near(degrees(turn.yaw), -100 * kDegreesPerCount) && turn.pitch == 0);
}

/** What a picture looks ahead by is what the next tick turns, for every option that shapes it, and
 *  looking ahead takes nothing away. */
void a_look_ahead_is_the_next_turn() {
    const double angle = std::numbers::pi / 180.0;
    for (const int smoothing : {0, 55}) {
        for (const int acceleration : {0, 1}) {
            MouseLook look;
            InputOptions with = options();
            with.smoothing = smoothing;
            with.acceleration = acceleration;
            with.accel_strength = 50;
            tick(look, with, 80, 10);
            look.settle({30, 48, 0.5f});
            const LookInput input{{40, -500}, {angle, 0}};
            for (int picture = 0; picture < 3; ++picture) {
                const MoTechLookAngles ahead = look.ahead(with, input, kRate, 1.0);
                CHECK(near(ahead.pitch, 2 * angle)); // what is left to the limit
                CHECK(ahead.yaw != 0);
            }
            const MoTechLookAngles ahead = look.ahead(with, input, kRate, 1.0);
            look.turn(with, input, kRate);
            const LookTurn turned = look.take();
            CHECK(near(degrees(turned.yaw) * angle, ahead.yaw));
            CHECK(near(degrees(turned.pitch) * angle, ahead.pitch));
            // The rest of the smoothed counts comes in with the time of the tick.
            CHECK(look.ahead(with, {}, kRate, 0.0).yaw == 0);
            CHECK((look.ahead(with, {}, kRate, 1.0).yaw != 0) == (smoothing != 0));
            look.place({0, 0, 1});
            CHECK(look.ahead(with, input, kRate, 1.0).yaw == 0);
        }
    }
}

// ---- the hooks on the guest, over made up guest functions
struct Edition {
    const char *name;
    uint32_t player_tick, set_start, set_mode, current, controllers, level, mode;
};
constexpr Edition kEditions[] = {
    {"us-2.0", 0x281248, 0x27F138, 0x27E310, 0x3AFA24, 0x31DF68, 0x3AE760, 0x3AF9D4},
    {"us-1.1", 0x27E1F0, 0x27C100, 0x27B2D8, 0x3A40A4, 0x312CA8, 0x3A2A30, 0x3A405C},
    {"eu", 0x281570, 0x27F460, 0x27E638, 0x3C9C8C, 0x31E2E8, 0x3C89B0, 0x3C9C3C}};
constexpr uint32_t kPlayer = 0x800000, kFov = 0x104, kHeading = 0x114, kPitch = 0x11c,
                   kTurnMode = 0x120, kMoveState = 0x128, kAiming = 0x320;
/** The level in which the guest maps every player by its table. */
constexpr uint32_t kTableLevel = 102;

std::vector<uint8_t> g_memory;
template <class T> T get(uint32_t at) {
    T value;
    std::memcpy(&value, g_memory.data() + at, sizeof value);
    return value;
}
template <class T> void put(uint32_t at, T value) {
    std::memcpy(g_memory.data() + at, &value, sizeof value);
}

/** What the made up guest functions do, and the heading that the player tick saw. */
float g_seen = 0, g_stick = 0;
bool g_starting = false;
void guest_body(uint8_t *, R5900Context *, PS2Runtime *) {
    if (g_starting) {
        put(kPlayer + kHeading, 90.0f);
        put(kPlayer + kPitch, 0.0f);
        return;
    }
    g_seen = get<float>(kPlayer + kHeading);
    put(kPlayer + kHeading, std::fmod(g_seen + g_stick + 360.0f, 360.0f));
    put(kPlayer + kPitch, std::clamp(get<float>(kPlayer + kPitch), -50.0f, 50.0f));
}

void call(uint32_t address, uint32_t first = 0) {
    static PS2Runtime runtime{shim_imports()};
    R5900Context ctx{};
    ctx.r[4] = _mm_cvtsi32_si128(static_cast<int32_t>(first));
    const auto handler = game_promote_lookup(address);
    CHECK(handler != nullptr);
    if (handler) {
        handler(g_memory.data(), &ctx, &runtime);
    }
}

/** Feeds the turn of a field to a player, as a step of the simulation does. */
void feed(unsigned player, double yaw, double pitch = 0) {
    GamePad pad{.connected = true};
    pad.look = {static_cast<int32_t>(std::llround(yaw / kDegreesPerUnit)),
                static_cast<int32_t>(std::llround(pitch / kDegreesPerUnit))};
    game_feed_pad(player, pad);
}

/** Puts a player at rest into an edition, driven by a controller. */
void stand(const Edition &at, uint32_t controller) {
    CHECK(game_register_native_promotions(at.name));
    game_set_body_runner(guest_body);
    std::fill_n(g_memory.begin() + kPlayer, 0x800, uint8_t{0});
    put(at.current, kPlayer);
    put(at.level, kTableLevel);
    put(at.controllers, controller);
    put(at.mode, 0u);
    put(kPlayer + kFov, 60.0f);
    game_drop_looks();
}

void the_guest_view_turns(const Edition &at) {
    stand(at, 0);
    put(kPlayer + kHeading, 350.0f);
    feed(0, 15, 5);
    call(at.player_tick);
    // The guest saw the turned view and wrapped it, and the pitch is left to the player.
    CHECK(near(static_cast<double>(g_seen), 365, 1e-3));
    CHECK(near(static_cast<double>(get<float>(kPlayer + kHeading)), 5, 1e-3));
    CHECK(near(static_cast<double>(get<float>(kPlayer + kPitch)), 5, 1e-3));
    CHECK(get<uint32_t>(kPlayer + kTurnMode) == 1);
    // Nothing turns twice, and the turns of two fields before one tick add up.
    call(at.player_tick);
    CHECK(near(static_cast<double>(get<float>(kPlayer + kHeading)), 5, 1e-3));
    feed(0, -1);
    feed(0, -2);
    call(at.player_tick);
    CHECK(near(static_cast<double>(get<float>(kPlayer + kHeading)), 2, 1e-3));
    // The guest walks a player to a turret by itself.
    put(kPlayer + kMoveState, 6u);
    feed(0, 30);
    call(at.player_tick);
    put(kPlayer + kMoveState, 0u);
    call(at.player_tick);
    CHECK(near(static_cast<double>(get<float>(kPlayer + kHeading)), 2, 1e-3));
}

void a_spawn_and_a_cut_drop_the_turn(const Edition &at) {
    stand(at, 0);
    feed(0, 40);
    g_starting = true;
    call(at.set_start, kPlayer);
    g_starting = false;
    call(at.player_tick);
    CHECK(get<float>(kPlayer + kHeading) == 90.0f);
    feed(0, 40);
    call(at.set_mode, 7);
    CHECK(get<uint32_t>(at.mode) == 7);
    call(at.player_tick);
    CHECK(get<float>(kPlayer + kHeading) == 90.0f);
    feed(0, 40);
    call(at.set_mode, 7); // no change is no cut
    call(at.player_tick);
    CHECK(near(static_cast<double>(get<float>(kPlayer + kHeading)), 130, 1e-3));
}

/** The second port drives the player whose table entry names it. */
void each_controller_turns_its_own_player(const Edition &at) {
    stand(at, 4);
    feed(0, 40);
    feed(1, 10);
    call(at.player_tick);
    CHECK(near(static_cast<double>(get<float>(kPlayer + kHeading)), 10, 1e-3));
}

/** The host look hears the stick of the guest and goes on from there. */
void the_host_follows_the_guest(const Edition &at) {
    stand(at, 0);
    MouseLook &look = binding::pads().look(0);
    tick(look, options(), 0); // hears of the last placement
    g_stick = 45;
    put(kPlayer + kPitch, 49.0f);
    put(kPlayer + kAiming, 1u);
    CHECK(!look.aiming());
    call(at.player_tick);
    g_stick = 0;
    CHECK(look.aiming());
    const LookTurn turn = tick(look, options(), 100, -1000);
    CHECK(near(degrees(turn.yaw), -100 * kDegreesPerCount, 1e-4));
    CHECK(near(degrees(turn.pitch), 1, 1e-4)); // one degree is left to the limit
}

/** A long wait without a player tick, as in a pause, ends in no jump. */
void a_pause_ends_in_no_jump(const Edition &at) {
    stand(at, 0);
    call(at.player_tick);
    feed(0, 20);
    for (int field = 0; field < 20; ++field) {
        feed(0, 0);
    }
    call(at.player_tick);
    CHECK(get<float>(kPlayer + kHeading) == 0.0f);
}

/** A recorded turn plays back to the same bits, and what the record cannot hold comes later. */
void a_demo_turns_the_same(const Edition &at) {
    stand(at, 0);
    double asked = 0;
    std::vector<uint32_t> records;
    std::vector<float> headings;
    for (int i = 1; i <= 20; ++i) {
        const double yaw = 0.0123 * i;
        asked += yaw;
        feed(0, yaw, -0.01);
        records.push_back(game_look_record(0));
        call(at.player_tick);
        headings.push_back(get<float>(kPlayer + kHeading));
    }
    CHECK(near(static_cast<double>(headings.back()), asked, 0.006));
    stand(at, 0);
    for (size_t i = 0; i < records.size(); ++i) {
        game_look_replay(records[i]);
        call(at.player_tick);
        CHECK(get<float>(kPlayer + kHeading) == headings[i]);
    }
}
} // namespace

int main() {
    test_begin();
    every_count_turns_in_its_own_tick();
    the_options_shape_the_turn();
    the_gyro_adds_to_the_mouse();
    a_placement_resets_the_mailbox();
    the_guest_keeps_its_limits();
    a_look_ahead_is_the_next_turn();
    dfs::sys::fake_diagnostics().native_promote = true;
    g_memory.resize(PS2_RAM_SIZE);
    dfs::look::start([](unsigned player) { return std::optional<unsigned>(player); });
    for (const Edition &at : kEditions) {
        the_guest_view_turns(at);
        a_spawn_and_a_cut_drop_the_turn(at);
        each_controller_turns_its_own_player(at);
        the_host_follows_the_guest(at);
        a_pause_ends_in_no_jump(at);
        a_demo_turns_the_same(at);
    }
    dfs::look::stop();
    return test_finish();
}
