// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/options_store.h"
#include "iop/pad.h"
#include <cassert>
#include <cstring>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;

uint8_t *g_ram;
void (*k_vblank_hook)() = nullptr;
uint64_t k_vblank_count() { return 0; }
[[noreturn]] void shim_missing(const std::string &) { std::abort(); }

static std::string read(const fs::path &path) {
    std::ifstream stream(path);
    return {std::istreambuf_iterator<char>(stream), {}};
}

int main(int argc, char **argv) {
    assert(argc == 2);
    auto fresh = (fs::path(argv[1]) / "options.XXXXXX").string();
    assert(mkdtemp(fresh.data()));
    const fs::path root = fresh;
    const auto directory = root / "profile";
    const auto displaced = root / "prior";
    const auto file = directory / "settings.json";

    TsOptions runtime;
    const TsOptions defaults;
    assert(defaults.display_mode == 0 && defaults.render_scale == 100 && defaults.cap_policy == 0);
    assert(defaults.master == 100 && defaults.music == 100 && defaults.sfx == 100);
    assert(defaults.memory_card_1 && !defaults.memory_card_2 && !defaults.cheats);
    int applied = 0, restored = 0;
    bool fail_save = false, fail_apply = false;
    OptionsStore store(directory, [&](const TsOptions &next, const TsOptions &) -> std::string {
        ++applied;
        runtime = next;
        if (fail_save) {
            fs::rename(directory, displaced);
            std::ofstream(directory) << "Block directory creation";
        }
        return fail_apply ? "Display refused" : "";
    }, [&](const TsOptions &previous) {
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
    TsOptions roundtrip;
    assert(options_from_json(prior, roundtrip) && roundtrip == next);
    assert(!options_from_json("{\"music\": 5.5}", roundtrip) && roundtrip == next);
    assert(!options_from_json("{\"music\": 4294967296}", roundtrip));
    assert(!options_from_json("{\"devices\": [0]}", roundtrip));
    OptionsStore reopened(directory);
    assert(reopened.load().empty() && reopened.effective() == next);
    assert(store.request(next).empty() && applied == 1);
    auto refused = next;
    refused.music = 25;
    fail_apply = true;
    assert(store.request(refused) == "Display refused");
    fail_apply = false;
    assert(applied == 2 && restored == 1 && read(file) == prior);
    assert(runtime == next && store.effective() == next);
    fail_save = true;
    assert(store.request(refused) == "Cannot save settings.json");
    fail_save = false;
    assert(applied == 3 && restored == 2 && read(file) == prior);
    assert(runtime == next && store.effective() == next);
    assert(std::distance(fs::directory_iterator(directory), fs::directory_iterator{}) == 1);

    OptionsMenu menu(store);
    auto key = [&](OptionsKey value) { assert(menu.open()); menu.step(value); };
    for (auto context : {OptionsContext::Unavailable, OptionsContext::Main, OptionsContext::Pause}) {
        menu.open(context);
        assert(menu.open() == (context != OptionsContext::Unavailable));
        if (menu.open()) key(OptionsKey::Back);
        constexpr int f1 = 58; // USB scancode for SDL_SCANCODE_F1, also tested without SDL.
        for (int code : {f1, int(binding::LB), int(binding::RB)}) {
            assert(options_action(code) == OptionsKey::None);
            menu.step(options_action(code));
            assert(!menu.open());
        }
    }
    menu.open(OptionsContext::Main);
    assert(menu.style().full_screen && menu.title() == "Main Options");
    assert(menu.rows().size() == 6 && menu.rows()[5].label == "QUIT GAME");

    key(OptionsKey::Confirm);
    assert(menu.page() == Page::Video && menu.rows().size() == 3);
    key(OptionsKey::Confirm);
    assert(menu.page() == Page::Display && menu.rows()[0].value == "Windowed");
    fail_apply = true;
    key(OptionsKey::Right);
    fail_apply = false;
    assert(menu.error() == "Display refused" && menu.rows()[0].value == "Windowed");
    key(OptionsKey::Back);
    key(OptionsKey::Back);
    key(OptionsKey::Up);
    assert(menu.selected() == 5);
    key(OptionsKey::Confirm);
    assert(!menu.take_quit() && menu.rows()[5].value == "Confirm again");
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
        for (unsigned i = 0; i < (index + 16 - current) % 16; ++i) key(OptionsKey::Right);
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
    assert(pad_serve(0x80000100, 1, 0x100, 0x14, 0x200, 0x18));
    assert(ram[0x402] == 255 && ram[0x403] == 255);
    for (int axis = 4; axis < 8; ++axis) assert(ram[0x400 + axis] == 128);

    key(OptionsKey::Back);
    key(OptionsKey::Back);
    key(OptionsKey::Back);
    assert(!menu.open());
    pad_host_suppress(false);
    assert(pad_held(0) == ((1 << 14) | (1 << 3)));
    menu.open(OptionsContext::Pause);
    assert(!menu.style().full_screen && menu.title() == "Pause Options");
    assert(menu.rows().size() == 5 && menu.rows().back().label == "Cheats");
    key(OptionsKey::Down);
    key(OptionsKey::Down);
    key(OptionsKey::Confirm);
    key(OptionsKey::Confirm);
    assert(menu.page() == Page::Assign);
    for (const auto &row : menu.rows()) assert(!row.enabled);
    key(OptionsKey::Back);
    key(OptionsKey::Back);
    key(OptionsKey::Back);
    assert(!menu.open());
    assert(fs::remove_all(root));
    std::cout << "options_menu_test: passed\n";
}
