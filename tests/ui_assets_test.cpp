// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "ui/ui_public.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <fstream>
#include <iterator>

using Bytes = std::vector<uint8_t>;

static void append(Bytes &bytes, uint32_t value, unsigned width = 4) {
    for (unsigned i = 0; i < width; ++i)
        bytes.push_back(value >> (i * 8));
}

static void record(Bytes &archive, uint32_t kind, std::string_view name, const Bytes &data) {
    append(archive, kind);
    append(archive, name.size());
    append(archive, data.size());
    archive.insert(archive.end(), name.begin(), name.end());
    archive.insert(archive.end(), data.begin(), data.end());
}

static void archive_checks() {
    Bytes texture;
    for (uint32_t n : {2, 1, 1, 2})
        append(texture, n);
    texture.insert(texture.end(), {33, 44, 55, 128, 66, 77, 88, 128, 1, 0});
    Bytes font;
    for (uint32_t n : {10, 12, 1})
        append(font, n);
    for (uint32_t n : {0, 0, 1, 2})
        append(font, n, 2);
    font.insert(font.end(), {255, 0});
    append(font, 1);
    append(font, 65534, 2);
    append(font, 0);
    Bytes strings;
    for (uint32_t n : {2, 0, 3})
        append(strings, n);
    strings.insert(strings.end(), {'Y', 'E', 'S'});
    Bytes layout;
    for (uint32_t n : {0, 0, 0, 0, 1, 7})
        append(layout, n);
    for (uint32_t n : {1, 2, 3})
        append(layout, n, 2);
    append(layout, 4096);
    for (uint32_t n : {4, 5, 6, 7})
        append(layout, n, 2);
    Bytes archive{'T', 'S', 'U', 'I'};
    append(archive, 4);
    record(archive, 1, "texture", texture);
    record(archive, 2, "font", font);
    record(archive, 3, "strings", strings);
    record(archive, 4, "layout", layout);
    const auto assets = parse_ui_archive(archive);
    assert(assets && assets->size() == 4);
    const auto &image = std::get<UiTexture>((*assets)[0].data);
    assert(image.width == 2 && image.height == 1 && image.levels == 1);
    assert(image.palette[1] == (Rgba8{66, 77, 88, 128}) && image.pixels[0] == 1);
    const auto &face = std::get<UiFont>((*assets)[1].data);
    assert(face.glyphs[0].y_offset == -1 && face.extra[0] == -2);
    assert(std::get<UiStrings>((*assets)[2].data) == (UiStrings{"", "YES"}));
    assert(std::get<UiLayout>((*assets)[3].data).items[0].direction[3] == 7);
    for (size_t length = 0; length < archive.size(); ++length)
        assert(!parse_ui_archive(std::span(archive).first(length)));
    for (size_t offset : {0, 7, 8, 15, 19, 27, 35, 56}) {
        auto malformed = archive;
        malformed[offset] = 255;
        assert(!parse_ui_archive(malformed));
    }
    archive.push_back(0);
    assert(!parse_ui_archive(archive));
    Bytes duplicate{'T', 'S', 'U', 'I', 2, 0, 0, 0};
    record(duplicate, 3, "duplicate", strings);
    record(duplicate, 3, "duplicate", strings);
    assert(!parse_ui_archive(duplicate));
}

static void device_checks() {
    assert(input_family(PadType::PS4, {}, "Xbox") == InputFamily::PS4);
    assert(input_family(PadType::PS5, {}, {}) == InputFamily::PS5);
    assert(input_family(PadType::Switch, {}, {}) == InputFamily::SWITCH);
    assert(input_family(PadType::Xbox, {}, {}) == InputFamily::XBOX);
    assert(input_family(PadType::Unknown, "030000004c050000e60c000000010000", {}) ==
           InputFamily::PS5);
    assert(input_family(PadType::Unknown, "030000004c050000c405000000010000", {}) ==
           InputFamily::PS4);
    assert(input_family(PadType::Unknown, "030000007e0500000920000000010000", {}) ==
           InputFamily::SWITCH);
    assert(input_family(PadType::Unknown, {}, "USB DualShock 2 adapter") == InputFamily::PS2);
    assert(input_family(PadType::Unknown, {}, "XINPUT Device") == InputFamily::XBOX);
    assert(input_family(PadType::Unknown, {}, {}) == InputFamily::XBOX);
    MenuDevices devices;
    assert(devices.menu_family() == InputFamily::KBM);
    devices.assign(1, MenuPad{1, InputFamily::SWITCH});
    assert(devices.port_family(1) == InputFamily::SWITCH &&
           devices.menu_family() == InputFamily::KBM);
    devices.assign(0, MenuPad{2, InputFamily::PS2});
    assert(devices.menu_family() == InputFamily::PS2);
    devices.keyboard_mouse();
    devices.assign(0, MenuPad{2, InputFamily::PS2});
    assert(devices.menu_family() == InputFamily::KBM);
    devices.gamepad();
    assert(devices.menu_family() == InputFamily::PS2);
    devices.keyboard_mouse();
    devices.assign(0, MenuPad{3, InputFamily::PS2});
    assert(devices.menu_family() == InputFamily::PS2);
    devices.assign(0, std::nullopt);
    assert(devices.menu_family() == InputFamily::KBM);
}

static void blit_checks() {
    const auto cap = steel_cap("enter-long");
    assert(cap.width == 37 && cap.pixels == steel_cap("ENTER").pixels);
    assert(steel_cap("@").pixels == steel_cap("?").pixels);
    assert(steel_cap("").width == 9);
    assert(cap.pixels[0][3] == 0);
    assert(cap.pixels[cap.width + 4] == cap.pixels[cap.width + 20]);
    assert(std::ranges::find(cap.pixels, Rgba8{239, 240, 229, 255}) != cap.pixels.end());
    const auto &xbox = button_icon(InputFamily::XBOX, MenuPrompt::Confirm);
    const auto &switch_pad = button_icon(InputFamily::SWITCH, MenuPrompt::Confirm);
    assert(xbox.pixels != switch_pad.pixels);
    assert(xbox.pixels != button_icon(InputFamily::PS5, MenuPrompt::Confirm).pixels);
    std::array<Rgba8, 16> pixels;
    pixels.fill({1, 2, 3, 4});
    assert(blit_prompt(cap, {pixels, 4, 4}, 0, 0));
    assert(pixels[0] == (Rgba8{1, 2, 3, 4}));
    assert(pixels[1] == cap.pixels[1]);
    assert(blit_prompt(xbox, {pixels, 4, 4}, -5, -5));
    assert(pixels[5] == xbox.pixels[6 * xbox.width + 6]);
    assert(!blit_prompt(xbox, {pixels, 5, 4}, 0, 0));
}

static void menu_checks() {
    struct Settings : OptionsSettings {
        TsOptions value;
        int requests = 0;
        const TsOptions &effective() const override {
            return value;
        }
        std::string request(const TsOptions &next) override {
            ++requests;
            value = next;
            return {};
        }
    } settings;
    OptionsMenu menu(settings);
    menu.open(OptionsContext::Pause);
    menu.step(OptionsKey::Down);
    menu.step(OptionsKey::Confirm);
    assert(menu.page() == Page::Sound && settings.value.master == 100);
    assert(menu.rows().back().label == "Go Back");
    menu.step(OptionsKey::Left);
    assert(settings.value.master == 100 && settings.requests == 0);
    assert(menu.rows()[0].value == "95" && menu.rows().back().label == "Go Back*");
    menu.step(OptionsKey::Back);
    assert(menu.page() == Page::Apply && menu.title() == "APPLY CHANGES?");
    menu.step(OptionsKey::Confirm);
    assert(settings.value.master == 95 && settings.requests == 1);
    assert(menu.page() == Page::Root && menu.selected() == 1);
    menu.step(OptionsKey::Confirm);
    menu.step(OptionsKey::Back);
    assert(menu.page() == Page::Root && settings.requests == 1);
}

static int test_main(int argc, char **argv) {
    menu_checks();
    archive_checks();
    device_checks();
    blit_checks();
    for (int i = 1; i < argc; ++i) {
        std::ifstream input(argv[i], std::ios::binary);
        const Bytes bytes{std::istreambuf_iterator<char>(input), {}};
        const auto archive = parse_ui_archive(bytes);
        if (!archive) {
            std::fprintf(stderr, "Invalid UI archive %s\n", argv[i]);
            return 1;
        }
        std::array<unsigned, 4> totals{};
        for (const auto &asset : *archive)
            ++totals[asset.data.index()];
        assert(std::ranges::all_of(totals, [](auto n) { return n != 0; }));
        std::printf("%s: %u textures, %u fonts, %u string records, %u layouts\n", argv[i],
                    totals[0], totals[1], totals[2], totals[3]);
    }
    std::puts("UI assets tests passed");
    return 0;
}

int main(int argc, char **argv) {
    test_begin();
    const int status = test_main(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
