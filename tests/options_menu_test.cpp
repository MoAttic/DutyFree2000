// SPDX-License-Identifier: GPL-3.0-or-later
#include "iop/pad.h"
#include "ui/options_store.h"
#include <algorithm>
#include <cassert>
#include <cstring>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;

uint8_t *g_ram;
void (*k_vblank_hook)() = nullptr;
uint64_t k_vblank_count() {
    return 0;
}
[[noreturn]] void shim_missing(const std::string &) {
    std::abort();
}

static std::string read(const fs::path &path) {
    std::ifstream stream(path);
    return {std::istreambuf_iterator<char>(stream), {}};
}

struct Counting : OptionsSettings {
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

struct Fake : OptionsSettings {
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

// Enhanced is a top level category with its own submenus and the same APPLY CHANGES? flow.
static void enhanced_navigation() {
    Fake settings;
    OptionsMenu menu(settings);
    auto key = [&](OptionsKey value) { menu.step(value); };
    auto enter = [&](size_t row) {
        menu.focus(row);
        key(OptionsKey::Confirm);
    };
    for (auto context : {OptionsContext::Main, OptionsContext::Pause}) {
        menu.open(context);
        assert(menu.rows()[4].label == "Enhanced" && menu.rows()[5].label == "Cheats");
        enter(4);
        assert(menu.page() == Page::Enhanced && menu.title() == "Enhanced");
        const auto top = menu.rows();
        assert(top.size() == 4 && top[0].label == "Enhanced Video" &&
               top[1].label == "Enhanced Interface" && top[2].label == "Reset to PS2 Fidelity" &&
               top[3].label == "Go Back");
        enter(0);
        assert(menu.page() == Page::EnhancedVideo && menu.rows().size() == 5);
        assert(menu.rows()[0].label == "Render Scale" &&
               menu.rows()[1].label == "Frame Rate Unlock");
        assert(menu.rows()[2].label == "Field of View" && menu.rows().back().label == "Go Back");
        // Widescreen sits in this submenu. Changing it stages and asks before applying.
        size_t wide = 0;
        while (menu.rows()[wide].label != "Widescreen")
            ++wide;
        menu.focus(wide);
        key(OptionsKey::Right);
        assert(menu.staged().widescreen == 1 && menu.dirty() && settings.requests == 0);
        key(OptionsKey::Back);
        assert(menu.page() == Page::Apply && menu.title() == "APPLY CHANGES?");
        enter(1);
        assert(menu.page() == Page::Enhanced && !menu.dirty() && settings.requests == 0);
        enter(1);
        assert(menu.page() == Page::EnhancedInterface && menu.rows().size() == 3 &&
               menu.rows()[0].label == "FPS Counter" && menu.rows()[1].label == "Enhanced Menus");
        key(OptionsKey::Back);
        assert(menu.page() == Page::Enhanced);
        key(OptionsKey::Back);
        assert(menu.page() == Page::Root);
        key(OptionsKey::Back);
        assert(!menu.open());
    }
    // The Game category no longer carries Enhanced.
    menu.open(OptionsContext::Main);
    enter(3);
    assert(menu.page() == Page::Game && menu.rows().size() == 4 &&
           menu.rows()[2].label == "Diagnostics");
    key(OptionsKey::Back);
    key(OptionsKey::Back);
    assert(!menu.open() && settings.requests == 0);
}

// The Render Scale starts at the height of the window, goes up without an end and stops at both
// ends. The reset goes back to the size of the console.
static void render_scale_row() {
    Fake settings;
    OptionsMenu menu(settings);
    menu.open(OptionsContext::Main);
    menu.focus(4);
    menu.step(OptionsKey::Confirm);
    menu.focus(0);
    menu.step(OptionsKey::Confirm);
    assert(menu.page() == Page::EnhancedVideo && menu.rows()[0].label == "Render Scale");
    assert(menu.rows()[0].value == "Auto");
    menu.step(OptionsKey::Left);
    assert(menu.rows()[0].value == "Auto" && !menu.dirty());
    for (int step = 1; step <= 40; ++step) {
        menu.step(OptionsKey::Right);
        assert(menu.staged().render_scale == step * 25);
    }
    assert(menu.rows()[0].value == "1000");
    menu.close();
    const auto &fields = options_fields();
    const auto field = std::find_if(fields.begin(), fields.end(), [](const OptionsField &one) {
        return one.member == &TsOptions::render_scale;
    });
    assert(field != fields.end() && field->endless && (field->max - field->min) % field->step == 0);
    settings.value.render_scale = field->max;
    menu.open(OptionsContext::Main);
    menu.focus(4);
    menu.step(OptionsKey::Confirm);
    menu.focus(0);
    menu.step(OptionsKey::Confirm);
    menu.step(OptionsKey::Right);
    assert(menu.staged().render_scale == field->max);
    menu.step(OptionsKey::Back);
    menu.focus(2);
    menu.step(OptionsKey::Confirm);
    menu.step(OptionsKey::Confirm);
    assert(menu.staged().render_scale == dfs::sys::kRenderScaleNativePercent);
    menu.close();
}

// The Diagnostics page carries the telemetry switch, which stays off until the player sets it, and
// stepping it stages a field count that the next apply hands to the diagnostics.
static void telemetry_switch() {
    Fake settings;
    OptionsMenu menu(settings);
    menu.open(OptionsContext::Main);
    menu.focus(3);
    menu.step(OptionsKey::Confirm);
    assert(menu.page() == Page::Game);
    menu.focus(2);
    menu.step(OptionsKey::Confirm);
    assert(menu.page() == Page::Diagnostics);
    size_t row = 0;
    while (row < menu.rows().size() && menu.rows()[row].label != "Telemetry Fields")
        ++row;
    assert(row < menu.rows().size());
    assert(menu.staged().diag_telemetry_fields == 0);
    menu.focus(row);
    menu.step(OptionsKey::Right);
    assert(menu.staged().diag_telemetry_fields > 0 && menu.dirty());
}

static void staging_checks() {
    Fake settings;
    OptionsMenu menu(settings);
    auto key = [&](OptionsKey value) {
        assert(menu.open());
        menu.step(value);
    };
    auto enter = [&](size_t row) {
        menu.focus(row);
        key(OptionsKey::Confirm);
    };
    auto back_label = [&] { return menu.rows().back().label; };
    menu.open(OptionsContext::Main);
    assert(back_label() == "QUIT GAME");
    for (const auto &row : menu.rows())
        assert(row.label.rfind("Go Back", 0) != 0);

    enter(1);
    assert(menu.page() == Page::Sound && menu.rows().size() == 4 && back_label() == "Go Back");
    assert(menu.rows().back().enabled && !menu.rows().back().adjustable);
    key(OptionsKey::Back);
    assert(menu.page() == Page::Root && menu.selected() == 1 && settings.requests == 0);
    enter(1);
    enter(3);
    assert(menu.page() == Page::Root && settings.requests == 0);
    menu.step(OptionsKey::Confirm);
    assert(menu.page() == Page::Sound);
    menu.focus(3);
    key(OptionsKey::Right);
    key(OptionsKey::Left);
    assert(menu.page() == Page::Sound && back_label() == "Go Back" && settings.requests == 0);

    menu.focus(0);
    key(OptionsKey::Left);
    assert(menu.rows()[0].value == "95" && back_label() == "Go Back*" && menu.dirty());
    assert(settings.value.master == 100 && menu.staged().master == 95 && settings.requests == 0);
    key(OptionsKey::Right);
    assert(menu.rows()[0].value == "100" && back_label() == "Go Back" && !menu.dirty());
    key(OptionsKey::Left);
    menu.focus(1);
    key(OptionsKey::Left);
    assert(menu.rows()[1].value == "95" && back_label() == "Go Back*");
    key(OptionsKey::Right);
    assert(menu.rows()[1].value == "100" && back_label() == "Go Back*");
    menu.focus(0);
    key(OptionsKey::Right);
    assert(back_label() == "Go Back" && !menu.dirty() && menu.staged() == settings.value);
    assert(settings.requests == 0);

    key(OptionsKey::Left);
    key(OptionsKey::Back);
    assert(menu.page() == Page::Apply && menu.title() == "APPLY CHANGES?" && menu.selected() == 0);
    auto rows = menu.rows();
    assert(rows.size() == 2 && rows[0].label == "YES" && rows[1].label == "NO");
    assert(rows[0].enabled && rows[1].enabled && !rows[0].adjustable && !rows[1].adjustable);
    assert(rows[0].value.empty() && rows[1].value.empty());
    key(OptionsKey::Left);
    key(OptionsKey::Right);
    assert(menu.page() == Page::Apply && menu.selected() == 0 && settings.requests == 0);
    key(OptionsKey::Back);
    assert(menu.page() == Page::Sound && menu.selected() == 0 && back_label() == "Go Back*");
    assert(menu.rows()[0].value == "95" && menu.dirty() && settings.requests == 0);

    enter(3);
    assert(menu.page() == Page::Apply);
    key(OptionsKey::Down);
    assert(menu.selected() == 1);
    key(OptionsKey::Down);
    assert(menu.selected() == 0);
    key(OptionsKey::Up);
    assert(menu.selected() == 1);
    key(OptionsKey::Confirm);
    assert(menu.page() == Page::Root && menu.selected() == 1 && settings.requests == 0);
    assert(settings.value.master == 100 && !menu.dirty() && menu.staged() == settings.value);
    key(OptionsKey::Confirm);
    assert(menu.rows()[0].value == "100" && back_label() == "Go Back");

    key(OptionsKey::Left);
    key(OptionsKey::Back);
    key(OptionsKey::Confirm);
    assert(menu.page() == Page::Root && settings.requests == 1 && settings.value.master == 95);
    assert(!menu.dirty() && menu.error().empty());
    key(OptionsKey::Confirm);
    assert(menu.rows()[0].value == "95" && back_label() == "Go Back");

    settings.refuse = "Display refused";
    key(OptionsKey::Left);
    key(OptionsKey::Back);
    key(OptionsKey::Confirm);
    assert(settings.requests == 2 && menu.error() == "Display refused" &&
           settings.value.master == 95);
    assert(menu.page() == Page::Sound && menu.selected() == 0 && back_label() == "Go Back*");
    assert(menu.rows()[0].value == "90" && menu.staged().master == 90);
    settings.refuse.clear();
    key(OptionsKey::Back);
    assert(menu.page() == Page::Apply && menu.error().empty());
    key(OptionsKey::Confirm);
    assert(menu.page() == Page::Root && settings.requests == 3 && settings.value.master == 90);

    enter(0);
    enter(0);
    assert(menu.page() == Page::Display && menu.rows().size() == 8);
    key(OptionsKey::Right);
    assert(back_label() == "Go Back*" && settings.value.display_mode == 0);
    enter(7);
    assert(menu.page() == Page::Apply);
    key(OptionsKey::Confirm);
    assert(menu.page() == Page::Video && settings.value.display_mode == 1 &&
           settings.requests == 4);
    assert(back_label() == "Go Back");
    enter(3);
    assert(menu.page() == Page::Root && settings.requests == 4);

    enter(1);
    key(OptionsKey::Left);
    assert(menu.dirty());
    menu.close();
    assert(!menu.open() && !menu.dirty() && settings.requests == 4 && settings.value.master == 90);
    menu.open(OptionsContext::Main);
    enter(1);
    assert(menu.rows()[0].value == "90" && back_label() == "Go Back");
    key(OptionsKey::Back);

    enter(4);
    assert(menu.page() == Page::Enhanced && menu.rows()[2].label == "Reset to PS2 Fidelity");
    enter(2);
    assert(back_label() == "Go Back" && menu.rows()[2].value == "Confirm again");
    key(OptionsKey::Confirm);
    assert(back_label() == "Go Back*" && menu.staged().master == 100 &&
           settings.value.master == 90);
    assert(menu.staged().display_mode == 0 && settings.requests == 4);
    key(OptionsKey::Back);
    key(OptionsKey::Down);
    key(OptionsKey::Confirm);
    assert(menu.page() == Page::Root && settings.requests == 4 && settings.value.master == 90);

    enter(2);
    enter(2);
    assert(menu.page() == Page::Bindings && back_label() == "Go Back");
    enter(3);
    menu.capture(binding::mouse + 2);
    assert(menu.rows()[3].value == "MMB" && back_label() == "Go Back*" && settings.requests == 4);
    assert(settings.value.bindings[0][0][0] == TsOptions::default_binding);
    key(OptionsKey::Back);
    key(OptionsKey::Confirm);
    assert(menu.page() == Page::Control && settings.requests == 5);
    assert(settings.value.bindings[0][0][0] == binding::mouse + 2);
    key(OptionsKey::Back);
    key(OptionsKey::Back);
    assert(!menu.open());

    menu.open(OptionsContext::Pause);
    enter(2);
    enter(0);
    assert(menu.page() == Page::Assign);
    rows = menu.rows();
    for (size_t row = 0; row + 1 < rows.size(); ++row)
        assert(!rows[row].enabled);
    assert(rows.back().label == "Go Back" && rows.back().enabled);
    menu.focus(0);
    key(OptionsKey::Right);
    assert(!menu.dirty());
    enter(rows.size() - 1);
    assert(menu.page() == Page::Control && settings.requests == 5);
    enter(0);
    key(OptionsKey::Back);
    assert(menu.page() == Page::Control && settings.requests == 5);
    menu.close();
}

// On APPLY CHANGES? NO discards and exits to the parent, Back cancels to the panel,
// and YES applies and exits to the parent.
static void apply_exit_checks() {
    Fake settings;
    OptionsMenu menu(settings, OptionsPlatform::Desktop);
    auto enter = [&](size_t row) {
        menu.focus(row);
        menu.step(OptionsKey::Confirm);
    };
    auto go_back = [&] { enter(menu.rows().size() - 1); };
    menu.open(OptionsContext::Pause);
    enter(0);
    enter(0);
    assert(menu.page() == Page::Display);
    menu.focus(1);
    menu.step(OptionsKey::Right);
    assert(menu.dirty() && menu.staged().resolution == 1 && settings.value.resolution == 0);

    go_back();
    assert(menu.page() == Page::Apply && menu.selected() == 0);
    menu.step(OptionsKey::Back);
    assert(menu.page() == Page::Display && menu.selected() == menu.rows().size() - 1);
    assert(menu.dirty() && menu.staged().resolution == 1 && settings.requests == 0);

    go_back();
    menu.step(OptionsKey::Down);
    assert(menu.page() == Page::Apply && menu.selected() == 1 && menu.rows()[1].label == "NO");
    menu.step(OptionsKey::Confirm);
    assert(menu.page() == Page::Video && menu.selected() == 0 && menu.title() == "Video Options");
    assert(!menu.dirty() && menu.staged() == settings.value && settings.requests == 0);
    assert(settings.value.resolution == 0 && menu.rows().back().label == "Go Back");
    enter(0);
    assert(menu.page() == Page::Display && menu.rows()[1].value == "Auto");
    go_back();
    assert(menu.page() == Page::Video && settings.requests == 0);
    go_back();
    assert(menu.page() == Page::Root);

    enter(2);
    enter(1);
    enter(0);
    assert(menu.page() == Page::Gamepad);
    menu.focus(1);
    menu.step(OptionsKey::Right);
    assert(menu.dirty() && menu.staged().invert_look == 1);
    go_back();
    menu.focus(1);
    menu.step(OptionsKey::Confirm);
    assert(menu.page() == Page::Configure && menu.selected() == 0 && !menu.dirty());
    assert(settings.value.invert_look == 0 && settings.requests == 0);

    enter(0);
    menu.focus(1);
    menu.step(OptionsKey::Right);
    go_back();
    menu.step(OptionsKey::Confirm);
    assert(menu.page() == Page::Configure && !menu.dirty());
    assert(settings.value.invert_look == 1 && settings.requests == 1);
    menu.close();
}

// Mobile builds hide the Windowed and Fullscreen display modes with the Display Mode
// row.
static void mobile_display_checks() {
    static_assert(host_options_platform() == OptionsPlatform::Desktop);
    Fake settings;
    auto display_rows = [&](OptionsPlatform platform) {
        OptionsMenu menu(settings, platform);
        assert(menu.platform() == platform);
        menu.open(OptionsContext::Main);
        menu.step(OptionsKey::Confirm);
        menu.step(OptionsKey::Confirm);
        assert(menu.page() == Page::Display);
        return menu.rows();
    };
    const auto desktop = display_rows(OptionsPlatform::Desktop);
    assert(desktop.size() == 8 && desktop[0].label == "Display Mode" &&
           desktop[0].value == "Windowed");
    assert(OptionsMenu(settings).platform() == OptionsPlatform::Desktop);

    for (int mode = 0; mode < 3; ++mode) {
        settings.value.display_mode = mode;
        const auto mobile = display_rows(OptionsPlatform::Mobile);
        assert(mobile.size() == 7 && mobile[0].label == "Resolution");
        for (size_t row = 0; row + 1 < desktop.size(); ++row)
            assert(mobile[row].label == desktop[row + 1].label);
        for (const auto &row : mobile) {
            assert(row.label != "Display Mode");
            assert(row.value != "Windowed" && row.value != "Fullscreen" &&
                   row.value != "Borderless");
        }
    }

    settings.value = {};
    OptionsMenu menu(settings, OptionsPlatform::Mobile);
    menu.open(OptionsContext::Main);
    menu.step(OptionsKey::Confirm);
    menu.step(OptionsKey::Confirm);
    menu.step(OptionsKey::Right);
    assert(menu.staged().resolution == 1 && menu.staged().display_mode == 0);
    menu.close();
}

int main(int argc, char **argv) {
    assert(argc == 2);
    auto fresh = (fs::path(argv[1]) / "options.XXXXXX").string();
    assert(mkdtemp(fresh.data()));
    const fs::path root = fresh;
    const auto directory = root / "profile";
    const auto displaced = root / "prior";
    const auto file = directory / "user" / "config.cfg";

    TsOptions runtime;
    const TsOptions defaults;
    assert(defaults.display_mode == 0 && defaults.cap_policy == 0 &&
           defaults.render_scale == dfs::sys::kRenderScaleAutomatic);
    assert(defaults.master == 100 && defaults.music == 100 && defaults.sfx == 100);
    assert(defaults.memory_card_1 && !defaults.memory_card_2 && !defaults.cheats);
    int applied = 0, restored = 0;
    bool fail_save = false, fail_apply = false;
    auto engine = std::make_shared<dfs::Engine>(directory / "user");
    OptionsStore store(
        engine,
        [&](const TsOptions &next, const TsOptions &) -> std::string {
            ++applied;
            runtime = next;
            if (fail_save) {
                fs::rename(directory, displaced);
                std::ofstream(directory) << "Block directory creation";
            }
            return fail_apply ? "Display refused" : "";
        },
        [&](const TsOptions &previous) {
            ++restored;
            runtime = previous;
            if (fail_save) {
                fs::remove(directory);
                fs::rename(displaced, directory);
            }
        });
    store.observe({640, 480, 0, false});
    assert(store.observed().width == 640);
    auto next = defaults;
    next.music = 65;
    next.devices = {0, 2, -1, 3};
    next.plugged[1] = false;
    next.bindings[0][3] = {42, 40};
    next.bindings[1][4] = {1035, 0};
    assert(store.request(next).empty() && applied == 1 && restored == 0);
    assert(runtime == next && store.effective() == next);
    auto prior = read(file);
    for (const char *bad :
         {"seta s_musicvolume 5.5", "seta s_musicvolume 0.07", "seta s_musicvolume 65",
          "seta s_musicvolume 0.650", "seta s_musicvolume .5", "seta s_musicvolume -0.5",
          "seta s_musicvolume 0.x5", "seta s_musicvolume \"\"", "seta s_volume 1.05",
          "seta devices 0", "seta devices \"0 1 2 3 4\"", "seta bind_key_start \"1\""})
        assert(!engine->exec(bad) && store.effective() == next && applied == 1);
    OptionsStore reopened(std::make_shared<dfs::Engine>(directory / "user"));
    assert(reopened.load().empty() && reopened.effective() == next);
    assert(store.request(next).empty() && applied == 1);
    // The boot reads config.cfg into the engine before the window opens. The store made with the
    // window must still hand the saved display to the host.
    {
        const auto saved = directory / "startup";
        auto booted = std::make_shared<dfs::Engine>(saved);
        TsOptions fullscreen;
        fullscreen.display_mode = 2;
        // A desktop refuses a change of this one, so a load must not count it as a change.
        fullscreen.diag_audio_stats = 1;
        OptionsStore writer(booted);
        assert(writer.load().empty() && writer.request(fullscreen).empty());
        auto again = std::make_shared<dfs::Engine>(saved);
        {
            OptionsStore early(again);
            assert(early.load().empty());
        }
        int shown = -1, before = -1;
        OptionsStore window(
            again,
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
        fs::remove_all(saved);
    }
    auto refused = next;
    refused.music = 25;
    fail_apply = true;
    assert(store.request(refused) == "Display refused");
    fail_apply = false;
    assert(applied == 2 && restored == 1 && read(file) == prior);
    assert(runtime == next && store.effective() == next);
    fail_save = true;
    assert(store.request(refused) == "Cannot save config.cfg");
    fail_save = false;
    assert(applied == 3 && restored == 2 && read(file) == prior);
    assert(runtime == next && store.effective() == next);
    assert(std::distance(fs::directory_iterator(directory), fs::directory_iterator{}) == 1);

    // A console command changes the live option, applies it and saves it, and a refusal undoes it.
    assert(engine->exec("s_musicvolume 0.25") && applied == 4 && runtime.music == 25);
    assert(store.effective().music == 25 &&
           read(file).find("seta s_musicvolume \"0.25\"") != std::string::npos);
    fail_apply = true;
    assert(engine->exec("s_musicvolume 0.3") && store.effective().music == 25);
    fail_apply = false;
    assert(applied == 5 && restored == 3 && runtime.music == 25);
    assert(std::string(engine->get("s_musicvolume")) == "0.25");
    assert(engine->exec("s_musicvolume 0.65") && store.effective() == next && read(file) == prior);
    applied = 3;
    restored = 2;

    enhanced_navigation();
    telemetry_switch();
    render_scale_row();
    staging_checks();
    apply_exit_checks();
    mobile_display_checks();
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
    menu.open(OptionsContext::Main);
    assert(menu.style().full_screen && menu.title() == "Main Options");
    assert(menu.rows().size() == 7 && menu.rows()[4].label == "Enhanced" &&
           menu.rows()[6].label == "QUIT GAME");

    key(OptionsKey::Confirm);
    assert(menu.page() == Page::Video && menu.rows().size() == 4 &&
           menu.rows()[3].label == "Go Back");
    key(OptionsKey::Confirm);
    assert(menu.page() == Page::Display && menu.rows()[0].value == "Windowed");
    assert(menu.rows().back().label == "Go Back");
    key(OptionsKey::Right);
    assert(menu.rows()[0].value == "Borderless" && menu.rows().back().label == "Go Back*");
    assert(counting.requests == 0 && applied == 3 && store.effective() == next &&
           read(file) == prior);
    key(OptionsKey::Back);
    assert(menu.page() == Page::Apply && menu.title() == "APPLY CHANGES?" &&
           menu.rows().size() == 2);
    fail_apply = true;
    key(OptionsKey::Confirm);
    fail_apply = false;
    assert(menu.error() == "Display refused" && counting.requests == 1 && applied == 4 &&
           restored == 3);
    assert(menu.page() == Page::Display && menu.rows()[0].value == "Borderless");
    assert(menu.rows().back().label == "Go Back*" && store.effective() == next && runtime == next);
    assert(read(file) == prior);
    key(OptionsKey::Back);
    assert(menu.page() == Page::Apply && menu.error().empty());
    key(OptionsKey::Down);
    key(OptionsKey::Confirm);
    assert(menu.page() == Page::Video && counting.requests == 1 && applied == 4);
    assert(store.effective() == next && read(file) == prior);
    key(OptionsKey::Confirm);
    assert(menu.rows()[0].value == "Windowed" && menu.rows().back().label == "Go Back");
    key(OptionsKey::Back);
    key(OptionsKey::Back);
    assert(menu.page() == Page::Root && counting.requests == 1);
    key(OptionsKey::Up);
    assert(menu.selected() == 6);
    key(OptionsKey::Confirm);
    assert(!menu.take_quit() && menu.rows()[6].value == "Confirm again");
    key(OptionsKey::Confirm);
    assert(menu.take_quit() && !menu.take_quit());

    menu.focus(2);
    key(OptionsKey::Confirm);
    menu.focus(2);
    key(OptionsKey::Confirm);
    assert(menu.page() == Page::Bindings && menu.rows()[0].value == "Keyboard and Mouse");
    assert(menu.rows()[6].value == "WASD" && menu.rows()[7].value == "Mouse or IJKL");
    unsigned current = 0;
    auto action = [&](unsigned index) {
        menu.focus(1);
        for (unsigned i = 0; i < (index + 16 - current) % 16; ++i)
            key(OptionsKey::Right);
        current = index;
        assert(menu.rows()[1].value == options_actions()[index]);
        return menu.rows()[3].value;
    };
    assert(action(8) == "Wheel Up, Q" && action(9) == "Wheel Down, E");
    assert(action(10) == "RMB, LShift, RShift" && action(11) == "LMB, LCtrl, RCtrl");
    assert(action(14) == "Space, Enter, KP Enter" && action(15) == "R, F");
    menu.focus(3);
    key(OptionsKey::Confirm);
    menu.capture(binding::mouse + 2);
    assert(menu.rows()[3].value == "MMB");
    menu.focus(4);
    key(OptionsKey::Confirm);
    assert(menu.rows()[3].value == "Empty");
    menu.focus(5);
    key(OptionsKey::Confirm);
    assert(menu.rows()[3].value == "R, F" && action(3) == "Esc, P");
    menu.focus(0);
    key(OptionsKey::Right);
    assert(menu.rows()[0].value == "Gamepad");
    assert(menu.rows()[6].value == "Left Stick" && menu.rows()[7].value == "Right Stick");
    assert(action(8) == "LB" && action(9) == "RB");
    assert(action(10) == "LT" && action(11) == "RT");
    menu.focus(3);
    key(OptionsKey::Confirm);
    menu.capture(binding::lt);
    assert(menu.rows()[3].value == "LT");
    menu.focus(5);
    key(OptionsKey::Confirm);
    assert(menu.rows()[3].value == "RT");

    pad_init("0:10:start+lx=255");
    pad_host_button(14, true);
    assert(pad_held(0) == ((1 << 14) | (1 << 3)));
    static uint8_t ram[8192]{};
    g_ram = ram;
    const uint32_t buffer = 0x400;
    std::memcpy(ram + 0x110, &buffer, sizeof(buffer));
    pad_host_suppress(menu.open());
    assert(pad_held(0) == 0);
    ram[0x100] = 1;
    pad_feed(0, {pad_connected(0), pad_input(0)});
    assert(pad_serve({0x80000100, 1, 0x100, 0x14, 0x200, 0x18}));
    assert(ram[0x402] == 255 && ram[0x403] == 255);
    for (int axis = 4; axis < 8; ++axis)
        assert(ram[0x400 + axis] == 128);

    assert(menu.dirty() && menu.rows().back().label == "Go Back*");
    assert(counting.requests == 1 && store.effective().bindings == next.bindings);
    key(OptionsKey::Back);
    assert(menu.page() == Page::Apply && menu.selected() == 0);
    key(OptionsKey::Confirm);
    assert(menu.page() == Page::Control && !menu.dirty() && counting.requests == 2 && applied == 5);
    assert(store.effective().bindings == TsOptions{}.bindings && runtime == store.effective());
    OptionsStore persisted(std::make_shared<dfs::Engine>(directory / "user"));
    assert(persisted.load().empty() && persisted.effective() == store.effective());
    assert(read(file) != prior);
    key(OptionsKey::Back);
    key(OptionsKey::Back);
    assert(!menu.open());
    pad_host_suppress(false);
    assert(pad_held(0) == ((1 << 14) | (1 << 3)));
    menu.open(OptionsContext::Pause);
    assert(!menu.style().full_screen && menu.title() == "Pause Options");
    assert(menu.rows().size() == 6 && menu.rows().back().label == "Cheats");
    key(OptionsKey::Down);
    key(OptionsKey::Down);
    key(OptionsKey::Confirm);
    key(OptionsKey::Confirm);
    assert(menu.page() == Page::Assign);
    const auto assign = menu.rows();
    for (size_t row = 0; row + 1 < assign.size(); ++row)
        assert(!assign[row].enabled);
    assert(assign.back().label == "Go Back" && assign.back().enabled);
    menu.focus(assign.size() - 1);
    key(OptionsKey::Confirm);
    assert(menu.page() == Page::Control && counting.requests == 2);
    key(OptionsKey::Back);
    key(OptionsKey::Back);
    assert(!menu.open());

    // Selection remains in bounds if a page shrinks row count or receives out-of-range choice
    // values.
    {
        struct OutOfRangeStore : OptionsSettings {
            TsOptions val{};
            const TsOptions &effective() const override {
                return val;
            }
            std::string request(const TsOptions &next) override {
                val = next;
                return {};
            }
        } bad_store;
        bad_store.val.display_mode = 99;
        OptionsMenu safe_menu(bad_store);
        safe_menu.open(OptionsContext::Main);
        safe_menu.step(OptionsKey::Confirm); // Video
        safe_menu.step(OptionsKey::Confirm); // Display
        assert(safe_menu.rows()[0].value == "Fullscreen");
        safe_menu.close();

        // Bindings page: toggling scheme between KBM (10 rows) and Gamepad (9 rows) keeps selection
        // valid.
        safe_menu.open(OptionsContext::Main);
        safe_menu.focus(2); // Control
        safe_menu.step(OptionsKey::Confirm);
        safe_menu.focus(2); // Bindings
        safe_menu.step(OptionsKey::Confirm);
        assert(safe_menu.rows().size() == 10);
        safe_menu.focus(9); // Go Back
        assert(safe_menu.selected() == 9);
        safe_menu.focus(0);                // Scheme
        safe_menu.step(OptionsKey::Right); // Switch to Gamepad (9 rows)
        assert(safe_menu.rows().size() == 9 && safe_menu.selected() < safe_menu.rows().size());
        safe_menu.close();
    }

    assert(fs::remove_all(root));
    std::cout << "options_menu_test: passed\n";
}
