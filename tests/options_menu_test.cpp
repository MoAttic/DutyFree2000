// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio_fake.h"
#include "client/in_bindings.h"
#include "client/in_events.h"
#include "client/in_public.h"
#include "client/snd_public.h"
#include "fakes/fake_disk.h"
#include "menu_art_fake.h"
#include "sys/sys_controls.h"
#include "sys/sys_disk.h"
#include "sys/sys_display_modes.h"
#include "ui/options_store.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstring>
#include <iostream>
#include <utility>

namespace fs = std::filesystem;
using dfs::test::fake_disk;

static std::string saved_text(const fs::path &path) {
    return fake_disk().text(path);
}

struct Counting : AudioSettings {
    OptionsStore &store;
    int requests = 0;
    explicit Counting(OptionsStore &inner) : store(inner) {}
    const TsOptions &effective() const override {
        return store.effective();
    }
    std::string request(const TsOptions &next) override {
        ++requests;
        return store.request(next);
    }
};

struct Fake : AudioSettings {
    TsOptions value;
    int requests = 0;
    std::string refuse;
    const TsOptions &effective() const override {
        return value;
    }
    std::string request(const TsOptions &next) override {
        ++requests;
        if (!refuse.empty())
            return refuse;
        value = next;
        return {};
    }
};

/** Focuses a row and confirms it. */
static void enter(OptionsMenu &menu, size_t row) {
    menu.focus(row);
    menu.step(OptionsKey::Confirm);
}

/** Opens a page from the first tab: flips to a tab and enters one of its rows. */
static void visit(OptionsMenu &menu, size_t tab, size_t row) {
    for (size_t at = 0; at < tab; ++at)
        menu.step(OptionsKey::Right);
    enter(menu, row);
}

static std::vector<std::string> labels_of(OptionsMenu &menu) {
    std::vector<std::string> labels;
    for (const auto &row : menu.rows())
        labels.push_back(row.label);
    return labels;
}

using Labels = std::vector<std::string>;

// Main menu and pause show the same tabs with the same pages, and none of them quits the game.
static void one_options_ui() {
    Fake settings;
    OptionsMenu menu(settings);
    const std::vector<std::pair<std::string, Labels>> tabs = {
        {"VIDEO", {"Display...", "Graphics...", "HUD..."}},
        {"SOUND", {"Volume...", "Output..."}},
        {"CONTROLS",
         {"Players...", "Ports...", "Gamepad...", "Sticks...", "Gyro...", "Mouse...",
          "Mouse motion...", "Keyboard...", "Buttons..."}},
        {"GAME", {"Edition...", "Memory cards...", "Bodies..."}},
        {"CHEATS", {"Cheats..."}}};
    for (auto context : {OptionsContext::Main, OptionsContext::Pause}) {
        menu.open(context);
        for (const auto &[name, pages] : tabs) {
            assert(menu.title() == name && menu.part() == MenuPart::Tab);
            assert(labels_of(menu) == pages);
            menu.step(OptionsKey::Right);
        }
        assert(menu.context() == context && menu.title() == "VIDEO");
        menu.step(OptionsKey::Left);
        assert(menu.title() == "CHEATS");
        menu.close();
    }
    settings.value.diag_developer = 1;
    menu.open(OptionsContext::Main);
    menu.step(OptionsKey::Left);
    assert(menu.title() == "DEVELOPER");
    assert((labels_of(menu) == Labels{"Runtime...", "Capture...", "Logs..."}));
}

// Every setting has one page, no page is longer than a 4:3 screen, and nothing quits the game or
// only goes back.
static void every_page_fits() {
    Fake settings;
    settings.value.diag_developer = 1;
    OptionsMenu menu(settings);
    menu.open(OptionsContext::Main);
    size_t pages = 0, rows = 0;
    for (int tab = 0; tab < 6; ++tab) {
        const size_t links = menu.rows().size();
        for (size_t row = 0; row < links; ++row, ++pages) {
            enter(menu, row);
            const auto shown = menu.rows();
            assert(menu.part() == MenuPart::Page && !shown.empty());
            for (const auto &one : shown)
                assert(one.label != "Go Back" && one.label.find("Quit") == std::string::npos);
            for (const size_t at : {size_t{0}, shown.size() - 1}) {
                const auto layout = menu_layout(MenuPart::Page, at, 640, 480, false);
                assert(layout.place(shown).size() == shown.size());
            }
            rows += shown.size();
            menu.step(OptionsKey::Back);
            assert(menu.part() == MenuPart::Tab && menu.selected() == row);
        }
        assert(menu_layout(MenuPart::Tab, 0, 640, 480, false).place(menu.rows()).size() == links);
        menu.step(OptionsKey::Right);
    }
    // The field table, the 11 rows of the audio table and 26 rows that are in neither.
    assert(pages == 21 && rows == options_fields().size() + 11 + 26);
    menu.step(OptionsKey::Back);
    assert(!menu.open() && settings.requests == 0);
}

// Each change applies at once, one Back leaves each level and nothing is asked.
static void changes_apply_at_once() {
    Fake settings;
    OptionsMenu menu(settings);
    menu.open(OptionsContext::Main);
    enter(menu, 0);
    menu.focus(5);
    assert(menu.rows()[5].label == "Brightness" && menu.rows()[5].level == 100);
    menu.step(OptionsKey::Right);
    assert(settings.requests == 0);
    menu.step(OptionsKey::Left);
    assert(settings.value.brightness == 95 && settings.requests == 1 && menu.rows()[5].level == 95);
    settings.refuse = "Picture refused";
    menu.step(OptionsKey::Left);
    assert(settings.value.brightness == 95 && menu.rows()[5].value == "95");
    assert(menu.error() == "Picture refused" && menu.help() == "Picture refused" && !menu.boxed());
    settings.refuse.clear();
    menu.step(OptionsKey::Back);
    assert(menu.part() == MenuPart::Tab && menu.error().empty());
    menu.step(OptionsKey::Back);
    assert(!menu.open() && settings.value.brightness == 95);
}

/** Runs one press and gives the sounds it played. */
static std::vector<int> heard(OptionsMenu &menu, OptionsKey key) {
    std::vector<int> out;
    menu.play = [&out](MenuCue cue) { out.push_back(static_cast<int>(cue)); };
    menu.step(key);
    menu.play = nullptr;
    return out;
}

using Sounds = std::vector<int>;

// Every press plays the one sound the game has for it, also when it repeats.
static void presses_are_heard() {
    const Sounds move{140}, change{141}, back{142}, none{};
    Fake settings;
    OptionsMenu menu(settings);
    menu.open(OptionsContext::Pause);
    for (int i = 0; i < 10; ++i)
        assert(heard(menu, OptionsKey::Right) == move &&
               heard(menu, OptionsKey::Down) == (menu.rows().size() > 1 ? move : none));
    assert(menu.title() == "VIDEO");
    menu.focus(1);
    assert(heard(menu, OptionsKey::Confirm) == move && menu.page() == Page::Graphics);
    assert(heard(menu, OptionsKey::Down) == move && heard(menu, OptionsKey::Right) == change);
    settings.refuse = "No";
    assert(heard(menu, OptionsKey::Right) == back);
    settings.refuse.clear();
    // The question opens in silence, and either answer plays the sound of the cursor.
    menu.focus(6);
    assert(heard(menu, OptionsKey::Left) == none && heard(menu, OptionsKey::Confirm) == none);
    assert(menu.boxed() && heard(menu, OptionsKey::Down) == move);
    assert(heard(menu, OptionsKey::Confirm) == move && !menu.boxed());
    menu.step(OptionsKey::Confirm);
    assert(heard(menu, OptionsKey::Back) == move && !menu.boxed());
    assert(heard(menu, OptionsKey::Back) == back && menu.part() == MenuPart::Tab);
    // A locked row sounds like going back.
    menu.step(OptionsKey::Right);
    menu.step(OptionsKey::Right);
    menu.step(OptionsKey::Confirm);
    assert(menu.page() == Page::Players && heard(menu, OptionsKey::Confirm) == back);
    assert(heard(menu, OptionsKey::Left) == back);
    menu.step(OptionsKey::Back);
    // A binding: the wait, the input, the clearing and a wait that is given up.
    enter(menu, 8);
    menu.focus(3);
    assert(heard(menu, OptionsKey::Confirm) == move && menu.capturing());
    Sounds caught;
    menu.play = [&caught](MenuCue cue) { caught.push_back(static_cast<int>(cue)); };
    menu.capture(binding::mouse + 2);
    assert(caught == change);
    menu.focus(4);
    assert(heard(menu, OptionsKey::Confirm) == move);
    menu.focus(3);
    menu.step(OptionsKey::Confirm);
    assert(heard(menu, OptionsKey::Down) == none && heard(menu, OptionsKey::Back) == back);
    menu.step(OptionsKey::Back);
    // The game plays its own sound for the menu that closes.
    assert(heard(menu, OptionsKey::Back) == none && !menu.open());
}

// The Players page has a row for every seat, for any number of them, and each seat has its own
// plug.
static void every_seat_has_its_rows() {
    for (const size_t seats : {1u, 2u, 4u, 5u, 9u}) {
        Fake settings;
        settings.value.devices.assign(seats, -1);
        OptionsMenu menu(settings);
        menu.open(OptionsContext::Main);
        visit(menu, 2, 0);
        size_t players = 0;
        for (const auto &row : menu.rows())
            players += row.label.starts_with("Player ") ? 1 : 0;
        assert(players == seats);
        settings.value.plug(seats - 1, false);
        assert(!settings.value.seat_plugged(seats - 1) && settings.value.seat_plugged(seats));
    }
}

// A value with no room beside its label is cut, and the help line shows it whole.
static void long_values_show_in_the_help() {
    Fake settings;
    OptionsMenu menu(settings);
    const std::string pad(40, 'W');
    menu.devices({pad});
    menu.open(OptionsContext::Main);
    visit(menu, 2, 0);
    menu.focus(0);
    assert(menu.help().empty());
    settings.value.automatic = 0;
    settings.value.devices = {0, -1, -1, -1};
    menu.focus(1);
    assert(menu.rows()[1].enabled && menu.help() == pad);
}

/** The rows of the page in focus as label and value. */
static std::vector<std::pair<std::string, std::string>> shown_on(OptionsMenu &menu) {
    std::vector<std::pair<std::string, std::string>> out;
    for (const auto &row : menu.rows())
        out.emplace_back(row.label, row.value);
    return out;
}

// The two pages of the Sound tab list the audio table, and each change is live.
static void sound_pages() {
    fake_output() = FakeOutput{};
    Fake settings;
    OptionsMenu menu(settings);
    menu.open(OptionsContext::Main);
    visit(menu, 1, 0);
    using Rows = std::vector<std::pair<std::string, std::string>>;
    assert((shown_on(menu) == Rows{{"Music", "On"},
                                   {"Music volume", "100"},
                                   {"Sound", "On"},
                                   {"Sound volume", "100"},
                                   {"Voice volume", "100"}}));
    // Speech is mixed with the effects, so its row says why.
    for (size_t row = 0; row < 5; ++row) {
        const auto entry = menu.rows()[row];
        assert(entry.enabled == (row != 4) && entry.enabled == entry.why.empty());
    }
    menu.focus(4);
    assert(menu.help() == "Speech is mixed with effects. Use Sound volume");
    menu.step(OptionsKey::Left);
    assert(settings.audio_changes == 0);
    // A switch that is off keeps its volume and disables its row.
    for (const size_t entry : {size_t{0}, size_t{2}}) {
        menu.focus(entry);
        menu.step(OptionsKey::Confirm);
        assert(menu.rows()[entry].value == "Off" && !menu.rows()[entry + 1].enabled);
        assert(menu.rows()[entry + 1].value == "100");
        menu.step(OptionsKey::Confirm);
        assert(menu.rows()[entry].value == "On" && menu.rows()[entry + 1].enabled);
    }
    menu.step(OptionsKey::Back);
    enter(menu, 1);
    assert((shown_on(menu) == Rows{{"Master volume", "100"},
                                   {"Output device", "default"},
                                   {"Speakers", "Auto"},
                                   {"Spatial audio", "Off"},
                                   {"Mute in background", "Off"},
                                   {"Buffer", "Balanced"}}));
    menu.step(OptionsKey::Left);
    assert(menu.rows()[0].value == "95" && menu.rows()[0].level == 95);
    menu.focus(1);
    menu.step(OptionsKey::Right);
    assert(menu.rows()[1].value == "Speakers" && fake_output().device == "Speakers");
    // Spatial audio reaches the output at once, on and off.
    menu.focus(3);
    menu.step(OptionsKey::Confirm);
    assert(menu.rows()[3].value == "On" && fake_output().config.spatial);
    menu.step(OptionsKey::Confirm);
    assert(menu.rows()[3].value == "Off" && !fake_output().config.spatial);
    menu.focus(5);
    menu.step(OptionsKey::Right);
    assert(menu.rows()[5].value == "Safe");
    assert(fake_output().config.latency == MOTECH_AUDIO_LATENCY_SAFE);
    // A refused change keeps the old value and says why.
    fake_output().refuse = MOTECH_ERR_IO;
    menu.step(OptionsKey::Left);
    assert(menu.rows()[5].value == "Safe" && menu.help().starts_with("Buffer cannot change: "));
    fake_output().refuse = MOTECH_OK;
    // Mute in background follows the focus.
    menu.focus(4);
    menu.step(OptionsKey::Confirm);
    assert(!fake_output().muted);
    settings.focus_audio(false);
    assert(fake_output().muted);
    settings.focus_audio(true);
    assert(!fake_output().muted);
    // One device leaves nothing to choose.
    fake_output().devices = {"default"};
    assert(!menu.rows()[1].enabled && menu.rows()[1].why == "There is nothing else to choose");
    fake_output() = FakeOutput{};
}

// A new picture asks to be kept. Back, No and the timeout restore the old one.
static void picture_is_kept_or_restored() {
    Fake settings;
    settings.screen = {{{1280, 720, 60000}, {1920, 1080, 60000}}, 60000};
    const int small = dfs::sys::resolution_value({1280, 720});
    OptionsMenu menu(settings);
    menu.open(OptionsContext::Main);
    enter(menu, 0);
    for (int way = 0; way < 3; ++way) {
        menu.focus(1);
        menu.step(OptionsKey::Right);
        assert(menu.box() == OptionsBox::Picture && settings.value.resolution == small);
        assert(menu.question() == "Keep this picture? 15" && menu.selected() == 0);
        assert(menu.rows()[0].label == "No" && menu.rows()[1].label == "Yes");
        if (way == 0) {
            menu.step(OptionsKey::Back);
        } else if (way == 1) {
            menu.step(OptionsKey::Confirm);
        } else {
            menu.advance(14.5);
            assert(menu.question() == "Keep this picture? 1");
            menu.advance(0.6);
        }
        assert(!menu.boxed() && settings.value.resolution == 0 && menu.page() == Page::Display);
    }
    menu.focus(1);
    menu.step(OptionsKey::Right);
    menu.step(OptionsKey::Down);
    menu.step(OptionsKey::Left);
    menu.step(OptionsKey::Confirm);
    assert(!menu.boxed() && settings.value.resolution == small);
    assert(menu.rows()[1].value == "1280x720");
    menu.step(OptionsKey::Right);
    menu.close();
    assert(settings.value.resolution == small);
}

// Reset asks in a zoombox whose default is No, in the main menu and in a match.
static void reset_defaults_to_no() {
    for (auto context : {OptionsContext::Main, OptionsContext::Pause}) {
        Fake settings;
        assert(settings.table.nudge(MOTECH_CVAR_S_VOLUME, -1).empty() && settings.shown(5) == "95");
        OptionsMenu menu(settings);
        menu.open(context);
        enter(menu, 1);
        enter(menu, 6);
        assert(menu.box() == OptionsBox::Reset && menu.question() == "Reset to PS2 fidelity?");
        assert(menu.part() == MenuPart::Box && menu.page_part() == MenuPart::Page);
        menu.step(OptionsKey::Confirm);
        assert(!menu.boxed() && menu.selected() == 6);
        menu.step(OptionsKey::Confirm);
        menu.step(OptionsKey::Back);
        assert(settings.requests == 0 && settings.shown(5) == "95");
        enter(menu, 6);
        enter(menu, 1);
        assert(!menu.boxed() && settings.shown(5) == "100");
        assert(settings.value.render_scale == dfs::sys::kRenderScaleNativePercent);
    }
}

// Players cannot change during a match, and the help line says why.
static void match_locks_the_players() {
    Fake settings;
    OptionsMenu menu(settings);
    menu.open(OptionsContext::Pause);
    visit(menu, 2, 0);
    for (const auto &row : menu.rows())
        assert(!row.enabled && !row.why.empty());
    assert(menu.help() == "Change this from the main menu");
    menu.step(OptionsKey::Right);
    menu.step(OptionsKey::Confirm);
    assert(settings.requests == 0 && menu.page() == Page::Players);
}

// Page changes finish within 0.05 s and a zoombox within a sixth of a second at every refresh
// rate, and Back turns a change around from where it stands.
static void motion_is_short_at_every_rate() {
    for (const double hz : {37.0, 984.0}) {
        Fake settings;
        OptionsMenu menu(settings);
        menu.open(OptionsContext::Pause);
        assert(menu.shown() == 0.0f && menu.opened() == 0.0f);
        double spent = 0.0;
        while (menu.shown() < 1.0f) {
            menu.advance(1.0 / hz);
            spent += 1.0 / hz;
        }
        assert(spent < 0.05 + 1.0 / hz && menu.opened() == 1.0f);
        enter(menu, 1);
        menu.advance(0.02);
        const float child = menu.shown();
        assert(child > 0.0f && child < 1.0f);
        menu.step(OptionsKey::Back);
        assert(std::abs(menu.shown() - (1.0f - child)) < 0.001f);
        menu.advance(0.05);
        assert(menu.shown() == 1.0f);
        // A tab that flips in starts at nothing, and the menu around it stays.
        menu.step(OptionsKey::Right);
        assert(menu.shown() == 0.0f && menu.opened() == 1.0f);
        menu.advance(0.05);
        assert(menu.shown() == 1.0f);
        menu.step(OptionsKey::Left);
        enter(menu, 1);
        menu.advance(0.05);
        enter(menu, 6);
        assert(menu.grown() == 0.0f);
        menu.advance(kOptionsBoxSeconds / 2);
        assert(menu.grown() > 0.4f && menu.grown() < 0.6f);
        menu.advance(kOptionsBoxSeconds);
        assert(menu.grown() == 1.0f);
    }
}

// A closed menu takes no input and stays visible while it exits. Opening it again turns it back
// from where it stands, and an answered zoombox shrinks away.
static void menu_and_box_exit() {
    Fake settings;
    OptionsMenu menu(settings);
    assert(!menu.visible());
    menu.open(OptionsContext::Pause);
    menu.advance(0.05);
    menu.step(OptionsKey::Back);
    assert(!menu.open() && menu.visible() && menu.opened() == 1.0f);
    menu.advance(0.02);
    const float leaving = menu.opened();
    assert(menu.visible() && leaving > 0.0f && leaving < 1.0f);
    menu.open(OptionsContext::Pause);
    assert(menu.open() && std::abs(menu.opened() - leaving) < 0.001f);
    menu.advance(0.05);
    assert(menu.opened() == 1.0f);
    enter(menu, 1);
    enter(menu, 6);
    menu.advance(kOptionsBoxSeconds);
    menu.step(OptionsKey::Back);
    assert(!menu.boxed() && menu.grown() == 1.0f);
    menu.advance(0.02);
    assert(menu.grown() > 0.0f && menu.grown() < 1.0f);
    menu.advance(0.05);
    assert(menu.grown() == 0.0f);
    menu.close();
    menu.advance(0.05);
    assert(!menu.visible() && menu.opened() == 0.0f);
}

// The rows that pace the picture say Frame limit, and one Sync row chooses the wait for the
// display.
static void frame_limit_and_sync_rows() {
    Fake settings;
    OptionsMenu menu(settings);
    menu.open(OptionsContext::Main);
    enter(menu, 0);
    const auto rows = menu.rows();
    assert(rows[3].label == "Sync" && rows[3].value == "Off");
    assert(rows[4].label == "Frame Limit" && rows[4].value == "Unlimited" && rows[4].enabled);
    assert(rows[5].label == "Brightness");
    menu.focus(3);
    menu.step(OptionsKey::Right);
    assert(settings.value.sync == MOTECH_SYNC_VSYNC && menu.rows()[3].value == "VSync");
    menu.step(OptionsKey::Right);
    assert(settings.value.sync == MOTECH_SYNC_VRR && menu.rows()[3].value == "VRR");
}

// Pages entered faster than they leave never fill the transition stack.
static void fast_presses_lose_nothing() {
    Fake settings;
    OptionsMenu menu(settings);
    menu.open(OptionsContext::Main);
    menu.step(OptionsKey::Right);
    menu.step(OptionsKey::Right);
    for (int turn = 0; turn < 4; ++turn) {
        for (size_t row = 0; row < 8; ++row) {
            enter(menu, row);
            assert(menu.part() == MenuPart::Page);
            menu.step(OptionsKey::Back);
        }
    }
    assert(menu.open() && menu.title() == "CONTROLS");
}

// The Render Scale starts at the height of the window, goes up without an end and stops at both
// ends.
static void render_scale_row() {
    Fake settings;
    OptionsMenu menu(settings);
    menu.open(OptionsContext::Main);
    enter(menu, 0);
    menu.focus(2);
    assert(menu.rows()[2].label == "Render scale" && menu.rows()[2].value == "Auto");
    // It has no highest value, and still its arrow stands clear of its label.
    assert(menu.rows()[2].widest.size() == 4);
    menu.step(OptionsKey::Left);
    assert(menu.rows()[2].value == "Auto" && settings.requests == 0);
    for (int step = 1; step <= 40; ++step) {
        menu.step(OptionsKey::Right);
        assert(settings.value.render_scale == step * 25);
    }
    assert(menu.rows()[2].value == "1000");
    const auto &fields = options_fields();
    const auto field = std::find_if(fields.begin(), fields.end(), [](const OptionsField &one) {
        return one.member == &TsOptions::render_scale;
    });
    assert(field != fields.end() && field->endless && (field->max - field->min) % field->step == 0);
    settings.value.render_scale = field->max;
    menu.step(OptionsKey::Right);
    assert(settings.value.render_scale == field->max);
}

// The Frame Limit row starts at Unlimited, steps from Auto through the numeric caps and wraps at
// both ends.
static void frame_limit_row() {
    Fake settings;
    settings.screen = {{{1920, 1080, 144000}}, 144000};
    OptionsMenu menu(settings);
    menu.open(OptionsContext::Main);
    enter(menu, 0);
    menu.focus(4);
    const std::vector<std::string> labels = {"Auto",   "36 Hz",  "48 Hz",  "60 Hz",  "72 Hz",
                                             "144 Hz", "288 Hz", "432 Hz", "576 Hz", "Unlimited"};
    for (const auto &label : labels) {
        menu.step(OptionsKey::Right);
        assert(menu.rows()[4].value == label);
    }
    menu.step(OptionsKey::Right);
    assert(settings.value.frame_limit == kFrameLimitAuto);
    menu.step(OptionsKey::Left);
    assert(settings.value.frame_limit == kFrameLimitUnlimited);
    // A cap the settings file holds and the menu does not list steps to its neighbours.
    settings.value.frame_limit = 90;
    assert(menu.rows()[4].value == "90 Hz");
    menu.step(OptionsKey::Right);
    assert(settings.value.frame_limit == 144);
}

// Mobile builds hide the Windowed and Fullscreen display modes with the Display mode row.
static void mobile_display_checks() {
    static_assert(host_options_platform() == OptionsPlatform::Desktop);
    Fake settings;
    auto video_rows = [&](OptionsPlatform platform) {
        OptionsMenu menu(settings, platform);
        assert(menu.platform() == platform);
        menu.open(OptionsContext::Main);
        assert(menu.selected() == 0);
        menu.step(OptionsKey::Confirm);
        return menu.rows();
    };
    const auto desktop = video_rows(OptionsPlatform::Desktop);
    assert(desktop[0].label == "Display mode" && desktop[0].value == "Windowed");
    assert(OptionsMenu(settings).platform() == OptionsPlatform::Desktop);
    for (int mode = 0; mode < 3; ++mode) {
        settings.value.display_mode = mode;
        const auto mobile = video_rows(OptionsPlatform::Mobile);
        assert(mobile.size() == desktop.size() - 1);
        for (size_t row = 0; row < mobile.size(); ++row)
            assert(mobile[row].label == desktop[row + 1].label);
    }
}

// A console change of an audio option is live, saved and listed, and a bad value is undone. The
// saved name of an absent device survives, and a bad saved value refuses the load.
static void console_audio(const fs::path &directory) {
    fake_output() = FakeOutput{};
    const auto file = directory / "config.cfg";
    auto engine = std::make_shared<dfs::Engine>(directory);
    {
        OptionsStore store(engine, fake_audio());
        assert(store.load().empty());
        assert(engine->exec("s_musicvolume 0.25") && store.audio().rows()[1].value == "25");
        assert(saved_text(file).find("seta s_musicvolume \"0.25\"") != std::string::npos);
        assert(engine->exec("s_musicvolume 1.5") && store.audio().rows()[1].value == "25");
        assert(saved_text(file).find("seta s_musicvolume \"0.25\"") != std::string::npos);
        assert(store.change_audio(kSoundSwitchCvar, 1).empty());
        assert(saved_text(file).find("seta s_sound \"0\"") != std::string::npos);
        assert(store.reset_audio().empty() && store.audio().rows()[1].value == "100");
        assert(store.change_audio(MOTECH_CVAR_S_DEVICE, 1).empty());
        assert(saved_text(file).find("seta s_device \"Speakers\"") != std::string::npos);
    }
    fake_output() = FakeOutput{};
    fake_output().devices = {"default"};
    {
        OptionsStore store(std::make_shared<dfs::Engine>(directory), fake_audio());
        assert(store.load().empty());
        assert(store.audio().rows()[6].value == "Speakers, not connected");
        assert(store.change_audio(MOTECH_CVAR_S_VOLUME, -1).empty());
        assert(saved_text(file).find("seta s_device \"Speakers\"") != std::string::npos);
    }
    fake_output() = FakeOutput{};
    fake_disk().put(file, "seta s_latency \"turbo\"\n");
    OptionsStore store(std::make_shared<dfs::Engine>(directory), fake_audio());
    assert(store.load().starts_with("Buffer cannot change: "));
    fake_output() = FakeOutput{};
}

/** A fresh profile saves the default look choices, and changed ones come back from config.cfg. */
static void saved_look_choices(const fs::path &directory) {
    const auto file = directory / "config.cfg";
    {
        OptionsStore store(std::make_shared<dfs::Engine>(directory), fake_audio());
        assert(store.load().empty() && !g_auto_lookahead);
        auto next = store.effective();
        assert(next.invert_look == 1 && next.auto_lookahead == 0);
        next.invert_look = 0;
        next.auto_lookahead = 1;
        assert(store.request(next).empty() && g_auto_lookahead);
        assert(saved_text(file).find("seta invert_look \"0\"") != std::string::npos);
        assert(saved_text(file).find("seta auto_lookahead \"1\"") != std::string::npos);
    }
    g_auto_lookahead = false;
    OptionsStore reopened(std::make_shared<dfs::Engine>(directory), fake_audio());
    assert(reopened.load().empty() && g_auto_lookahead);
    assert(reopened.effective().invert_look == 0 && reopened.effective().auto_lookahead == 1);
    g_auto_lookahead = false;
}

/** Gyro aim starts off at the scale of the hands, and every setting of it comes back from
 *  config.cfg. A value that MoTech would refuse never gets in. */
static void saved_gyro(const fs::path &directory) {
    const auto file = directory / "config.cfg";
    TsOptions chosen;
    assert(chosen.gyro_mode == MOTECH_GYRO_OFF && chosen.gyro_space == MOTECH_GYRO_SPACE_PLAYER);
    assert(chosen.gyro_sensitivity == 100 && chosen.gyro_vertical_ratio == 100);
    assert(chosen.gyro_invert_x == 0 && chosen.gyro_invert_y == 0);
    assert(chosen.bindings[1][kGyroAction][0] == TsOptions::default_binding);
    {
        auto engine = std::make_shared<dfs::Engine>(directory);
        OptionsStore store(engine, fake_audio());
        assert(store.load().empty() && store.effective() == chosen);
        chosen.gyro_mode = MOTECH_GYRO_HOLD_TO_PAUSE;
        chosen.gyro_space = MOTECH_GYRO_SPACE_LOCAL;
        chosen.gyro_sensitivity = 1000;
        chosen.gyro_vertical_ratio = 25;
        chosen.gyro_invert_x = 1;
        chosen.gyro_invert_y = 1;
        chosen.bindings[1][kGyroAction] = {binding::R3, 0};
        assert(store.request(chosen).empty());
        for (const char *line :
             {"seta gyro_mode \"4\"", "seta gyro_space \"1\"", "seta gyro_sensitivity \"1000\"",
              "seta gyro_vertical_ratio \"25\"", "seta gyro_invert_x \"1\"",
              "seta gyro_invert_y \"1\"", "seta bind_pad_gyro \"1032 0\""}) {
            assert(saved_text(file).find(line) != std::string::npos);
        }
        for (const char *bad : {"seta gyro_mode 5", "seta gyro_space 2", "seta gyro_sensitivity 0",
                                "seta gyro_sensitivity 1025", "seta gyro_sensitivity 110",
                                "seta gyro_vertical_ratio 20", "seta gyro_vertical_ratio 205",
                                "seta gyro_invert_x 2"}) {
            assert(!engine->exec(bad) && store.effective() == chosen);
        }
    }
    OptionsStore reopened(std::make_shared<dfs::Engine>(directory), fake_audio());
    assert(reopened.load().empty() && reopened.effective() == chosen);
}

/** The Gyro page names every choice and steps the sensitivity from 0.25 to 10 times. */
static void gyro_rows() {
    Fake settings;
    OptionsMenu menu(settings);
    menu.open(OptionsContext::Pause);
    visit(menu, 2, 4);
    assert(menu.page() == Page::Gyro);
    assert((labels_of(menu) == Labels{"Gyro aim", "Real world sensitivity", "Vertical ratio",
                                      "Invert x", "Invert y", "Gyro space"}));
    assert(menu.rows()[0].value == "Off");
    for (const char *mode :
         {"Always On", "While Aiming", "Hold to Enable", "Hold to Pause", "Off", "Always On"}) {
        menu.step(OptionsKey::Right);
        assert(menu.rows()[0].value == mode);
    }
    menu.focus(1);
    assert(menu.rows()[1].value == "1.00x");
    menu.step(OptionsKey::Right);
    assert(menu.rows()[1].value == "1.25x" && settings.value.gyro_sensitivity == 125);
    for (int press = 0; press < 50; ++press)
        menu.step(OptionsKey::Left);
    assert(menu.rows()[1].value == "0.25x" && menu.rows()[1].level == 0);
    for (int press = 0; press < 50; ++press)
        menu.step(OptionsKey::Right);
    assert(menu.rows()[1].value == "10.00x" && menu.rows()[1].level == 100);
    for (const size_t row : {size_t{3}, size_t{4}}) {
        menu.focus(row);
        menu.step(OptionsKey::Right);
    }
    assert(settings.value.gyro_invert_x == 1 && settings.value.gyro_invert_y == 1);
    assert(settings.value.invert_look == 1 && settings.value.invert_y == 0);
    menu.focus(5);
    menu.step(OptionsKey::Right);
    assert(menu.rows()[5].value == "Local");
}

/** The settings that MonkeyWars adds start at the console look, survive a reopen and roll back. */
static void fancy_settings(const fs::path &directory) {
    const auto file = directory / "config.cfg";
    const TsOptions defaults;
    assert(defaults.sync == MOTECH_SYNC_OFF && defaults.frame_limit == kFrameLimitUnlimited);
    assert(defaults.lighting_mode == MOTECH_LIGHT_BACKEND_AUTHENTIC && defaults.shadows == 0);
    assert(defaults.crt == MOTECH_CRT_OFF && defaults.oled_care == MOTECH_OLED_CARE_OFF);
    assert(defaults.hud_safe_zone == 0);
    assert(defaults.ragdoll == 1 && defaults.corpse_fade == 600);
    bool refuse = false;
    int restored = 0;
    TsOptions chosen;
    {
        auto engine = std::make_shared<dfs::Engine>(directory);
        OptionsStore store(
            engine, fake_audio(),
            [&](const TsOptions &, const TsOptions &) {
                return std::string(refuse ? "Refused" : "");
            },
            [&](const TsOptions &) { ++restored; });
        assert(store.load().empty() && store.effective() == defaults);
        for (const int sync : {MOTECH_SYNC_VSYNC, MOTECH_SYNC_VRR, MOTECH_SYNC_OFF}) {
            chosen = store.effective();
            chosen.sync = sync;
            assert(store.request(chosen).empty() && store.effective().sync == sync);
        }
        chosen.sync = MOTECH_SYNC_VRR;
        chosen.crt = MOTECH_CRT_ON;
        assert(store.request(chosen).empty());
        assert(store.effective().oled_care == MOTECH_OLED_CARE_OFF);
        chosen.oled_care = MOTECH_OLED_CARE_STRONG;
        chosen.hud_safe_zone = 15;
        chosen.ragdoll = 0;
        chosen.corpse_fade = kCorpseNeverFades;
        assert(store.request(chosen).empty());
        // A console command takes any number of seconds, and no value outside the range.
        assert(engine->exec("seta g_corpsefade 45") && store.effective().corpse_fade == 45);
        for (const char *bad : {"seta g_corpsefade -2", "seta g_corpsefade 86401",
                                "seta hud_safe_zone 16", "seta crt 2", "seta oled_care 3",
                                "seta lighting_mode 3", "seta shadows 2", "seta g_ragdoll 2"}) {
            assert(!engine->exec(bad));
        }
        chosen = store.effective();
        const auto saved = saved_text(file);
        refuse = true;
        const std::vector<int TsOptions::*> members = {
            &TsOptions::lighting_mode, &TsOptions::shadows,       &TsOptions::crt,
            &TsOptions::oled_care,     &TsOptions::hud_safe_zone, &TsOptions::ragdoll,
            &TsOptions::corpse_fade};
        for (const auto member : members) {
            auto next = chosen;
            next.*member = member == &TsOptions::corpse_fade ? 0 : (chosen.*member == 0 ? 1 : 0);
            assert(store.request(next) == "Refused" && store.effective() == chosen);
            assert(saved_text(file) == saved);
        }
        assert(restored == int(members.size()));
    }
    OptionsStore reopened(std::make_shared<dfs::Engine>(directory), fake_audio());
    assert(reopened.load().empty() && reopened.effective() == chosen);
}

/** A load holds the saved Lighting against the host and rolls back nothing else when refused. */
static void saved_lighting(const fs::path &directory) {
    TsOptions saved;
    {
        OptionsStore writer(std::make_shared<dfs::Engine>(directory), fake_audio());
        assert(writer.load().empty());
        saved = writer.effective();
        saved.lighting_mode = MOTECH_LIGHT_BACKEND_BAKED;
        saved.hud_safe_zone = 5;
        assert(writer.request(saved).empty());
    }
    for (const bool baked : {true, false}) {
        int restored = 0;
        OptionsStore store(
            std::make_shared<dfs::Engine>(directory), fake_audio(),
            [&](const TsOptions &next, const TsOptions &previous) {
                const bool turned_on = next.lighting_mode != previous.lighting_mode;
                return std::string(!baked && turned_on ? "Not baked" : "");
            },
            [&](const TsOptions &) { ++restored; });
        assert(store.load() == (baked ? "" : "Not baked"));
        TsOptions expected = saved;
        if (!baked) {
            expected.lighting_mode = MOTECH_LIGHT_BACKEND_AUTHENTIC;
        }
        assert(store.effective() == expected && restored == (baked ? 0 : 1));
    }
}

/** The new rows name their values, and a lying corpse can stay for ever. */
static void fancy_rows() {
    Fake settings;
    OptionsMenu menu(settings);
    menu.open(OptionsContext::Main);
    visit(menu, 3, 2);
    assert(menu.rows()[0].label == "Ragdolls" && menu.rows()[0].value == "On");
    assert(menu.rows()[1].label == "Corpse fade" && menu.rows()[1].value == "600 s");
    settings.value.corpse_fade = kCorpseNeverFades;
    assert(menu.rows()[1].value == "Never");
    menu.focus(1);
    menu.step(OptionsKey::Right);
    assert(settings.value.corpse_fade == 0 && menu.rows()[1].value == "Console");
    settings.value.corpse_fade = 45;
    assert(menu.rows()[1].value == "45 s");
    menu.step(OptionsKey::Right);
    assert(settings.value.corpse_fade == 60);
}

/** The cursor row starts at the first variant and offers the second and Off. */
static void cursor_row() {
    Fake settings;
    OptionsMenu menu(settings);
    menu.open(OptionsContext::Main);
    enter(menu, 2);
    menu.focus(2);
    assert(menu.rows()[2].label == "Mouse cursor" && menu.rows()[2].value == "Variant 1");
    for (const char *name : {"Variant 2", "Off", "Variant 1"}) {
        menu.step(OptionsKey::Right);
        assert(menu.rows()[2].value == name);
    }
}

/** How many input events the quiet game heard. */
static int g_heard = 0;

/** A game module that only counts the input events the console leaves to it. */
static const MoTechGameModApi &quiet_game() {
    static const MoTechGameModApi api = [] {
        MoTechGameModApi out{};
        out.table = MOTECH_TABLE_HEADER(MoTechGameModApi);
        out.init = [](void *, const MoTechHost *) -> int { return MOTECH_OK; };
        out.shutdown = [](void *) {};
        out.tick = [](void *, double) {};
        out.render = [](void *, double) {};
        out.on_input = [](void *, const MoTechInputEvent *) { ++g_heard; };
        out.reseed = [](void *, uint64_t) {};
        out.state = [](void *, MoTechStateSet *) -> int { return MOTECH_OK; };
        out.on_event = [](void *, const MoTechTickEvent *) {};
        return out;
    }();
    return api;
}

/** A booted engine over a settings folder, with the options store and a keyboard. */
struct ConsoleRig {
    HostInput input;
    std::shared_ptr<dfs::Engine> engine;
    std::unique_ptr<OptionsStore> store;

    explicit ConsoleRig(const fs::path &directory)
        : engine(std::make_shared<dfs::Engine>(directory)) {
        engine->add_plugin(MOTECH_PLUGIN_INPUT, "test.input", input.api());
        engine->boot("test.game", quiet_game());
        store = std::make_unique<OptionsStore>(engine, fake_audio());
        assert(store->load().empty());
    }
    /** Presses and releases a key, and returns how many of the two events the game heard. */
    int press(int scancode) {
        g_heard = 0;
        input.key(scancode, true);
        input.key(scancode, false);
        engine->pump_input();
        assert(engine->step());
        return g_heard;
    }
    void bind(int scancode) {
        TsOptions next = store->effective();
        next.console_key = scancode;
        assert(store->request(next).empty());
    }
};

/** The bound key opens and closes the MoTech console once a renderer draws it, and persists. */
static void console_key_toggles(const fs::path &directory) {
    const auto file = directory / "config.cfg";
    {
        ConsoleRig rig(directory);
        assert(rig.store->effective().console_key == binding::Grave);
        // Nothing draws the console yet, so the key belongs to the game.
        assert(rig.press(binding::Grave) == 2 && !rig.engine->console_open());
        rig.engine->register_console_renderer();
        assert(rig.press(binding::Grave) == 0 && rig.engine->console_open());
        assert(rig.press(binding::Grave) == 0 && !rig.engine->console_open());
        rig.bind(binding::Tab);
        assert(saved_text(file).find("seta bind_key_console \"43\"") != std::string::npos);
        assert(rig.press(binding::Grave) == 2 && !rig.engine->console_open());
        assert(!rig.engine->exec("seta bind_key_console 512"));
        assert(rig.store->effective().console_key == binding::Tab);
    }
    {
        ConsoleRig rig(directory);
        assert(rig.store->effective().console_key == binding::Tab);
        rig.engine->register_console_renderer();
        assert(rig.press(binding::Tab) == 0 && rig.engine->console_open());
        // Unbinding closes the console, which no key could close otherwise.
        rig.bind(0);
        assert(!rig.engine->console_open());
        assert(rig.press(binding::Tab) == 2 && rig.press(binding::Grave) == 2);
        assert(rig.press(binding::Space) == 2 && !rig.engine->console_open());
    }
    ConsoleRig rig(directory);
    assert(rig.store->effective().console_key == 0);
}

/** The Buttons page changes, clears and resets the console key. */
static void console_key_rows() {
    Fake settings;
    OptionsMenu menu(settings);
    menu.open(OptionsContext::Main);
    visit(menu, 2, 8);
    assert(menu.page() == Page::Buttons);
    assert(menu.rows()[6].label == "Console key" && menu.rows()[6].value == "`");
    // The console key is a keyboard one under either scheme.
    menu.focus(0);
    menu.step(OptionsKey::Right);
    enter(menu, 6);
    assert(menu.capturing() && menu.binding_scheme() == 0);
    assert(menu.rows()[6].value == "Press a key" && menu.rows()[3].value != "Press an input");
    menu.capture(binding::Tab);
    assert(settings.value.console_key == binding::Tab && menu.rows()[6].value == "Tab");
    assert(menu.binding_scheme() == 1);
    enter(menu, 6);
    menu.capture(binding::mouse + 1);
    assert(settings.value.console_key == binding::Tab);
    assert(menu.error() == "Only a keyboard key opens the console");
    enter(menu, 7);
    assert(settings.value.console_key == 0 && menu.rows()[6].value == "Empty");
    menu.focus(0);
    menu.step(OptionsKey::Right);
    enter(menu, 5);
    assert(settings.value.console_key == binding::Grave);
}

int main() {
    use_fake_art();
    const fs::path root = "/options";
    const auto directory = root / "profile";
    dfs::test::FakeDisk kept_disk;
    const auto file = directory / "user" / "config.cfg";

    TsOptions runtime;
    const TsOptions defaults;
    assert(defaults.display_mode == 0 && defaults.frame_limit == kFrameLimitUnlimited &&
           defaults.sync == MOTECH_SYNC_OFF &&
           defaults.render_scale == dfs::sys::kRenderScaleAutomatic);
    assert(defaults.memory_card_1 && !defaults.memory_card_2 && !defaults.cheats);
    assert(defaults.invert_look == 1 && defaults.auto_lookahead == 0);
    assert(binding::tuning(defaults).stick_invert_y);
    saved_look_choices(root / "look");
    saved_gyro(root / "gyro");
    console_key_toggles(root / "console");
    console_key_rows();
    fancy_settings(root / "fancy");
    saved_lighting(root / "lit");
    int applied = 0, restored = 0;
    bool fail_save = false, fail_apply = false;
    auto engine = std::make_shared<dfs::Engine>(directory / "user");
    OptionsStore store(
        engine, fake_audio(),
        [&](const TsOptions &next, const TsOptions &) -> std::string {
            ++applied;
            runtime = next;
            if (fail_save) {
                // A file where the folder was blocks every write below it.
                kept_disk = fake_disk();
                assert(dfs::sys::remove_tree(directory));
                fake_disk().put(directory, "Block directory creation");
            }
            return fail_apply ? "Display refused" : "";
        },
        [&](const TsOptions &previous) {
            ++restored;
            runtime = previous;
            if (fail_save) {
                fake_disk() = kept_disk;
            }
        });
    store.observe({640, 480, 0, false});
    assert(store.observed().width == 640);
    auto next = defaults;
    next.fov = 65;
    next.devices = {0, 2, -1, 3};
    next.plugged[1] = false;
    next.bindings[0][3] = {42, 40};
    next.bindings[1][4] = {1035, 0};
    assert(store.request(next).empty() && applied == 1 && restored == 0);
    assert(runtime == next && store.effective() == next);
    auto prior = saved_text(file);
    for (const char *bad :
         {"seta fov 5.5", "seta fov 7", "seta fov 115", "seta fov -5", "seta fov \"\"",
          "seta devices \"\"", "seta devices \"0  1\"", "seta devices \"0 1 \"",
          "seta plugged \"1 2\"", "seta bind_key_start \"1\""})
        assert(!engine->exec(bad) && store.effective() == next && applied == 1);
    OptionsStore reopened(std::make_shared<dfs::Engine>(directory / "user"), fake_audio());
    assert(reopened.load().empty() && reopened.effective() == next);
    assert(store.request(next).empty() && applied == 1);
    // The settings file takes the Sync and Frame Limit texts of MoTech and no other text.
    {
        auto caps = std::make_shared<dfs::Engine>(root / "caps");
        OptionsStore capped(caps, fake_audio());
        assert(capped.load().empty());
        for (const auto &[text, value] :
             {std::pair{"auto", kFrameLimitAuto}, std::pair{"90", 90}, std::pair{"2000", 2000},
              std::pair{"unlimited", kFrameLimitUnlimited}}) {
            assert(caps->exec((std::string("seta r_frameLimit ") + text).c_str()));
            assert(capped.effective().frame_limit == value);
        }
        for (const char *bad :
             {"seta r_frameLimit 0", "seta r_frameLimit 4294968", "seta r_frameLimit 060",
              "seta r_frameLimit max", "seta screen_size 1", "seta screen_size 0x720",
              "seta screen_size 01280x720", "seta screen_size 1280x", "seta r_sync adaptive",
              "seta r_sync 1"}) {
            assert(!caps->exec(bad));
        }
        assert(capped.effective().frame_limit == kFrameLimitUnlimited);
        assert(caps->exec("seta screen_size 3440x1440"));
        assert(capped.effective().resolution == dfs::sys::resolution_value({3440, 1440}));
        assert(caps->exec("seta screen_size auto") && capped.effective().resolution == 0);
        assert(caps->exec("seta r_sync vrr") && capped.effective().sync == MOTECH_SYNC_VRR);
        // The seats are lists of any length.
        assert(caps->exec("seta devices \"0 1 2 3 4 5 6 7 8\""));
        assert(caps->exec("seta plugged \"1 1 1 1 1 1 1 1 0\""));
        assert(capped.effective().devices.size() == 9 && capped.effective().devices[8] == 8);
        assert(!capped.effective().seat_plugged(8) && capped.effective().seat_plugged(7));
        assert(caps->exec("seta devices 0") && capped.effective().devices.size() == 1);
        TsOptions fastest = capped.effective();
        fastest.frame_limit = 2000;
        assert(capped.request(fastest).empty());
        OptionsStore kept(std::make_shared<dfs::Engine>(root / "caps"), fake_audio());
        assert(kept.load().empty() && kept.effective().frame_limit == 2000);
        assert(kept.effective().sync == MOTECH_SYNC_VRR);
        // Screen Orientation takes the words of MoTech, starts at 0 on a PC and is kept.
        assert(kept.effective().orientation == MOTECH_ORIENTATION_0);
        assert(!caps->exec("seta r_orientation 45") && !caps->exec("seta r_orientation 3"));
        assert(caps->exec("seta r_orientation 270"));
        assert(capped.effective().orientation == MOTECH_ORIENTATION_270);
        OptionsStore turned(std::make_shared<dfs::Engine>(root / "caps"), fake_audio());
        assert(turned.load().empty());
        assert(turned.effective().orientation == MOTECH_ORIENTATION_270);
    }
    // The boot reads config.cfg into the engine before the window opens. The store made with the
    // window must still hand the saved display to the host.
    {
        const auto saved = directory / "startup";
        auto booted = std::make_shared<dfs::Engine>(saved);
        TsOptions fullscreen;
        fullscreen.display_mode = 2;
        // A desktop refuses a change of this one, so a load must not count it as a change.
        fullscreen.diag_audio_stats = 1;
        OptionsStore writer(booted, fake_audio());
        assert(writer.load().empty() && writer.request(fullscreen).empty());
        auto again = std::make_shared<dfs::Engine>(saved);
        {
            OptionsStore early(again, fake_audio());
            assert(early.load().empty());
        }
        int shown = -1, before = -1;
        OptionsStore window(
            again, fake_audio(),
            [&](const TsOptions &to, const TsOptions &from) -> std::string {
                shown = to.display_mode;
                before = from.display_mode;
                if (to.diag_audio_stats != from.diag_audio_stats) {
                    return "Audio Stats is unavailable";
                }
                return {};
            },
            [](const TsOptions &) {});
        assert(window.load().empty() && shown == 2 && before == 0);
        assert(dfs::sys::remove_tree(saved));
    }
    // A settings file from before Widescreen was the default holds it off under the old key, which
    // no longer counts. A choice under the new key is kept.
    {
        const auto saved = directory / "older";
        auto written = std::make_shared<dfs::Engine>(saved);
        assert(written->exec("seta widescreen \"0\"") && written->save());
        OptionsStore older(std::make_shared<dfs::Engine>(saved), fake_audio());
        assert(older.load().empty() && older.effective().widescreen == 1);
        TsOptions narrow = older.effective();
        narrow.widescreen = 0;
        assert(older.request(narrow).empty());
        OptionsStore chosen(std::make_shared<dfs::Engine>(saved), fake_audio());
        assert(chosen.load().empty() && chosen.effective().widescreen == 0);
        assert(dfs::sys::remove_tree(saved));
    }
    auto refused = next;
    refused.fov = 25;
    fail_apply = true;
    assert(store.request(refused) == "Display refused");
    fail_apply = false;
    assert(applied == 2 && restored == 1 && saved_text(file) == prior);
    assert(runtime == next && store.effective() == next);
    fail_save = true;
    assert(store.request(refused) == "Cannot save config.cfg");
    fail_save = false;
    assert(applied == 3 && restored == 2 && saved_text(file) == prior);
    assert(runtime == next && store.effective() == next);
    std::vector<fs::path> names;
    assert(dfs::sys::list_names(directory, names) && names.size() == 1);

    // A console command changes the live option, applies it and saves it, and a refusal undoes it.
    assert(engine->exec("fov 25") && applied == 4 && runtime.fov == 25);
    assert(store.effective().fov == 25 &&
           saved_text(file).find("seta fov \"25\"") != std::string::npos);
    fail_apply = true;
    assert(engine->exec("fov 30") && store.effective().fov == 25);
    fail_apply = false;
    assert(applied == 5 && restored == 3 && runtime.fov == 25);
    assert(std::string(engine->get("fov")) == "25");
    assert(engine->exec("fov 65") && store.effective() == next && saved_text(file) == prior);
    console_audio(root / "audio");
    applied = 3;
    restored = 2;

    one_options_ui();
    every_page_fits();
    changes_apply_at_once();
    presses_are_heard();
    every_seat_has_its_rows();
    long_values_show_in_the_help();
    sound_pages();
    picture_is_kept_or_restored();
    reset_defaults_to_no();
    match_locks_the_players();
    motion_is_short_at_every_rate();
    fast_presses_lose_nothing();
    menu_and_box_exit();
    frame_limit_and_sync_rows();
    render_scale_row();
    frame_limit_row();
    mobile_display_checks();
    fancy_rows();
    gyro_rows();
    cursor_row();
    assert(options_action(binding::Y) == OptionsKey::Back);
    Counting counting(store);
    OptionsMenu menu(counting);
    auto key = [&](OptionsKey value) {
        assert(menu.open());
        menu.step(value);
    };
    for (auto context :
         {OptionsContext::Unavailable, OptionsContext::Main, OptionsContext::Pause}) {
        menu.open(context);
        assert(menu.open() == (context != OptionsContext::Unavailable));
        if (menu.open())
            key(OptionsKey::Back);
        constexpr int f1 = 58; // USB scan code of the first function key, also tested without SDL.
        for (int code : {f1, int(binding::LB), int(binding::RB)}) {
            assert(options_action(code) == OptionsKey::None);
            menu.step(options_action(code));
            assert(!menu.open());
        }
    }

    // A refused change keeps the old value and the old file, and Back still leaves.
    menu.open(OptionsContext::Main);
    key(OptionsKey::Confirm);
    assert(menu.page() == Page::Display && menu.rows()[0].value == "Windowed");
    fail_apply = true;
    key(OptionsKey::Right);
    fail_apply = false;
    assert(menu.error() == "Display refused" && !menu.boxed() && counting.requests == 1);
    assert(applied == 4 && restored == 3 && menu.rows()[0].value == "Windowed");
    assert(store.effective() == next && runtime == next && saved_text(file) == prior);
    key(OptionsKey::Back);
    assert(menu.part() == MenuPart::Tab);

    visit(menu, 2, 7);
    assert(menu.page() == Page::Keyboard);
    assert(menu.rows()[3].value == "WASD" && menu.rows()[4].value == "Mouse or IJKL");
    key(OptionsKey::Back);
    enter(menu, 3);
    assert(menu.page() == Page::Sticks);
    assert(menu.rows()[4].value == "Left Stick" && menu.rows()[5].value == "Right Stick");
    key(OptionsKey::Back);
    enter(menu, 8);
    assert(menu.page() == Page::Buttons && menu.rows()[0].value == "Keyboard");
    unsigned current = 0;
    auto action = [&](unsigned index) {
        menu.focus(1);
        for (unsigned i = 0; i < (index + kBindableActions - current) % kBindableActions; ++i)
            key(OptionsKey::Right);
        current = index;
        assert(menu.rows()[1].value == options_actions()[index]);
        return menu.rows()[3].value;
    };
    assert(action(8) == "Wheel Up, Q" && action(9) == "LMB, Wheel Down, E");
    assert(action(10) == "LShift, RShift" && action(11) == "RMB, LCtrl, RCtrl");
    assert(action(14) == "Space, Enter, KP Enter" && action(15) == "R, F");
    menu.focus(3);
    key(OptionsKey::Confirm);
    menu.capture(binding::mouse + 2);
    assert(menu.rows()[3].value == "MMB");
    assert(store.effective().bindings[0][15][0] == binding::mouse + 2);
    menu.focus(4);
    key(OptionsKey::Confirm);
    assert(menu.rows()[3].value == "Empty");
    menu.focus(5);
    key(OptionsKey::Confirm);
    assert(menu.rows()[3].value == "R, F" && action(3) == "Esc, P");
    menu.focus(0);
    key(OptionsKey::Right);
    assert(menu.rows()[0].value == "Gamepad");
    assert(action(8) == "LB" && action(9) == "RB");
    assert(action(kGyroAction) == "Touchpad, Paddle 1, Misc");
    assert(action(10) == "LT" && action(11) == "RT");
    menu.focus(3);
    key(OptionsKey::Confirm);
    menu.capture(binding::lt);
    assert(menu.rows()[3].value == "LT");
    menu.focus(5);
    key(OptionsKey::Confirm);
    assert(menu.rows()[3].value == "RT");

    pad_script("0:10:start+lx=255");
    pad_host_button(14, true);
    assert(pad_held(0) == ((1 << 14) | (1 << 3)));
    // The guest reads a pad at rest while the menu is open.
    pad_host_suppress(menu.open());
    const PadInput rest = pad_input(0);
    assert(pad_held(0) == 0 && rest.buttons == 0);
    for (const uint8_t axis : rest.axes)
        assert(axis == kStickCenterByte);

    OptionsStore persisted(std::make_shared<dfs::Engine>(directory / "user"), fake_audio());
    assert(persisted.load().empty() && persisted.effective() == store.effective());
    key(OptionsKey::Back);
    key(OptionsKey::Back);
    assert(!menu.open());
    pad_host_suppress(false);
    assert(pad_held(0) == ((1 << 14) | (1 << 3)));

    // A value out of range keeps its text in bounds.
    {
        Fake bad_store;
        bad_store.value.display_mode = 99;
        OptionsMenu safe_menu(bad_store);
        safe_menu.open(OptionsContext::Main);
        safe_menu.step(OptionsKey::Confirm);
        assert(safe_menu.rows()[0].value == "Fullscreen");
        safe_menu.close();
    }

    std::cout << "options_menu_test: passed\n";
}
