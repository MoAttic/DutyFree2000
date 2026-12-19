// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui_button_icons.h"
#include <algorithm>
#include <string>

InputFamily input_family(PadType type, std::string_view guid, std::string_view name) {
    switch (type) {
    case PadType::Xbox:
        return InputFamily::XBOX;
    case PadType::Switch:
        return InputFamily::SWITCH;
    case PadType::PS4:
        return InputFamily::PS4;
    case PadType::PS5:
        return InputFamily::PS5;
    case PadType::PS3:
        return InputFamily::PS2;
    case PadType::Unknown:
        break;
    }
    std::string lower(name);
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; });
    const auto has = [&](std::string_view term) { return lower.find(term) != std::string::npos; };
    // SDL's USB GUID stores vendor and product as little-endian words.
    const auto vendor = guid.size() == 32 ? guid.substr(8, 4) : std::string_view{};
    const auto product = guid.size() == 32 ? guid.substr(16, 4) : std::string_view{};
    if (has("dualshock 2") || has("playstation 2") || has("ps2"))
        return InputFamily::PS2;
    if (has("dualsense") || has("ps5") ||
        (vendor == "4c05" && (product == "e60c" || product == "f20d")))
        return InputFamily::PS5;
    if (has("dualshock 4") || has("ps4") ||
        (vendor == "4c05" && (product == "c405" || product == "cc09")))
        return InputFamily::PS4;
    if (has("switch") || has("joy-con") || vendor == "7e05")
        return InputFamily::SWITCH;
    if (has("xbox") || has("xinput") || vendor == "5e04")
        return InputFamily::XBOX;
    if (vendor == "4c05")
        return InputFamily::PS2;
    return InputFamily::XBOX;
}

void MenuDevices::assign(unsigned port, std::optional<MenuPad> pad) {
    if (port >= ports_.size() || ports_[port] == pad)
        return;
    ports_[port] = pad;
    if (port == 0)
        use_pad_ = pad.has_value();
}

InputFamily MenuDevices::port_family(unsigned port) const {
    return port < ports_.size() && ports_[port] ? ports_[port]->family : InputFamily::KBM;
}

namespace {
PromptImage pad_icon(char letter, Rgba8 ink) {
    PromptImage image;
    image.width = image.height;
    const auto glyph = prompt_glyph(letter);
    for (int y = 0; y < image.height; ++y)
        for (int x = 0; x < image.width; ++x) {
            const int radius = (x - 6) * (x - 6) + (y - 6) * (y - 6);
            if (radius > 40)
                continue;
            auto &pixel = image.pixels[y * image.width + x];
            pixel = radius > 25 ? Rgba8{96, 107, 116, 255} : Rgba8{32, 37, 42, 255};
            if (x >= 4 && x <= 8 && y >= 4 && y <= 8 &&
                (glyph & (1u << (24 - (y - 4) * 5 - (x - 4)))))
                pixel = ink;
        }
    return image;
}
} // namespace

const PromptImage &button_icon(InputFamily family, MenuPrompt prompt) {
    static const std::array atlas{
        std::array{steel_cap("ARROW"), steel_cap("ENTER"), steel_cap("ESC")},
        std::array{steel_cap("DPAD"), pad_icon('A', {141, 233, 135, 255}),
                   pad_icon('B', {255, 126, 115, 255})},
        std::array{steel_cap("DPAD"), pad_icon('A', {250, 249, 244, 255}),
                   pad_icon('B', {250, 249, 244, 255})},
        std::array{steel_cap("DPAD"), pad_icon('X', {145, 203, 255, 255}),
                   pad_icon('O', {255, 149, 151, 255})},
        std::array{steel_cap("DPAD"), pad_icon('X', {240, 242, 246, 255}),
                   pad_icon('O', {240, 242, 246, 255})},
        std::array{steel_cap("DPAD"), pad_icon('X', {155, 161, 255, 255}),
                   pad_icon('O', {255, 122, 145, 255})},
    };
    return atlas[static_cast<unsigned>(family)][static_cast<unsigned>(prompt)];
}
