// SPDX-License-Identifier: GPL-3.0-or-later
// Which pad family a controller is, and the prompt icons each family shows.
#include "ui_button_icons.h"
#include <algorithm>
#include <string>

namespace {
constexpr size_t kGuidLength = 32;
constexpr size_t kVendorAt = 8;
constexpr size_t kProductAt = 16;
constexpr size_t kIdDigits = 4;
constexpr int kIconCenter = 6;
constexpr int kIconOuterRadiusSquared = 40;
constexpr int kIconInnerRadiusSquared = 25;
constexpr int kLetterFirst = 4;
constexpr int kLetterLast = 8;
constexpr int kLetterSide = 5;
constexpr Rgba8 kIconRim = {96, 107, 116, 255};
constexpr Rgba8 kIconFace = {32, 37, 42, 255};
constexpr const char *kDpadLabel = "DPAD";
constexpr Rgba8 kInkXboxA = {141, 233, 135, 255};
constexpr Rgba8 kInkXboxB = {255, 126, 115, 255};
constexpr Rgba8 kInkSwitch = {250, 249, 244, 255};
constexpr Rgba8 kInkPs4Cross = {145, 203, 255, 255};
constexpr Rgba8 kInkPs4Circle = {255, 149, 151, 255};
constexpr Rgba8 kInkPs5 = {0xF0, 0xF2, 0xF6, 0xFF};
constexpr Rgba8 kInkPs2Cross = {155, 161, 255, 255};
constexpr Rgba8 kInkPs2Circle = {255, 122, 145, 255};

/** What the name, vendor and product of a pad say about its family. Vendor words are little endian.
 */
struct PadIdentity {
    std::string lower;
    std::string_view vendor;
    std::string_view product;

    /** True when the lowercase name holds the term. */
    bool has(std::string_view term) const {
        return lower.find(term) != std::string::npos;
    }
    /** True when the product is one of the two named. */
    bool product_is(std::string_view first, std::string_view second) const {
        return product == first || product == second;
    }
};

/** The family a known pad type names, or nothing for an unknown type. */
std::optional<InputFamily> family_of_type(PadType type) {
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
    return std::nullopt;
}

/** Reads the lowercase name and the vendor and product words of an SDL GUID. */
PadIdentity identify(std::string_view guid, std::string_view name) {
    PadIdentity id;
    id.lower = std::string(name);
    std::transform(id.lower.begin(), id.lower.end(), id.lower.begin(), [](unsigned char c) {
        return static_cast<char>(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c);
    });
    // SDL's USB GUID stores vendor and product as little-endian words.
    if (guid.size() == kGuidLength) {
        id.vendor = guid.substr(kVendorAt, kIdDigits);
        id.product = guid.substr(kProductAt, kIdDigits);
    }
    return id;
}

/** The vendor word of Sony pads, little endian. */
constexpr std::string_view kSonyVendor = "4c05";

/** True when the name or the Sony ids say a PS5 pad. */
bool is_ps5(const PadIdentity &id) {
    return id.has("dualsense") || id.has("ps5") ||
           (id.vendor == kSonyVendor && id.product_is("e60c", "f20d"));
}

/** True when the name or the Sony ids say a PS4 pad. */
bool is_ps4(const PadIdentity &id) {
    return id.has("dualshock 4") || id.has("ps4") ||
           (id.vendor == kSonyVendor && id.product_is("c405", "cc09"));
}

/** True when the name or the vendor says a Switch pad. */
bool is_switch(const PadIdentity &id) {
    return id.has("switch") || id.has("joy-con") || id.vendor == "7e05";
}

/** True when the name or the vendor says an Xbox pad. */
bool is_xbox(const PadIdentity &id) {
    return id.has("xbox") || id.has("xinput") || id.vendor == "5e04";
}

/** Guesses the family of a pad of unknown type from its name and USB ids. Defaults to Xbox. */
InputFamily family_of_identity(const PadIdentity &id) {
    if (id.has("dualshock 2") || id.has("playstation 2") || id.has("ps2")) {
        return InputFamily::PS2;
    }
    if (is_ps5(id)) {
        return InputFamily::PS5;
    }
    if (is_ps4(id)) {
        return InputFamily::PS4;
    }
    if (is_switch(id)) {
        return InputFamily::SWITCH;
    }
    if (is_xbox(id)) {
        return InputFamily::XBOX;
    }
    return id.vendor == kSonyVendor ? InputFamily::PS2 : InputFamily::XBOX;
}

/** Draws a round pad button with a letter inside it in the given ink. */
PromptImage pad_icon(char letter, Rgba8 ink) {
    PromptImage image;
    image.width = image.height;
    const auto glyph = prompt_glyph(static_cast<unsigned char>(letter));
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const int radius =
                (x - kIconCenter) * (x - kIconCenter) + (y - kIconCenter) * (y - kIconCenter);
            if (radius > kIconOuterRadiusSquared) {
                continue;
            }
            auto &pixel = image.pixels[static_cast<size_t>(y) * static_cast<size_t>(image.width) +
                                       static_cast<size_t>(x)];
            pixel = radius > kIconInnerRadiusSquared ? kIconRim : kIconFace;
            const bool in_letter =
                x >= kLetterFirst && x <= kLetterLast && y >= kLetterFirst && y <= kLetterLast;
            const int bit = kLetterSide * kLetterSide - 1 -
                            ((y - kLetterFirst) * kLetterSide + (x - kLetterFirst));
            if (in_letter && (glyph & (1u << bit)) != 0u) {
                pixel = ink;
            }
        }
    }
    return image;
}
} // namespace

InputFamily input_family(PadType type, std::string_view guid, std::string_view name) {
    if (const auto known = family_of_type(type)) {
        return *known;
    }
    return family_of_identity(identify(guid, name));
}

void MenuDevices::assign(unsigned port, std::optional<MenuPad> pad) {
    if (port >= ports_.size() || ports_[port] == pad) {
        return;
    }
    ports_[port] = pad;
    if (port == 0) {
        use_pad_ = pad.has_value();
    }
}

InputFamily MenuDevices::port_family(unsigned port) const {
    if (port >= ports_.size()) {
        return InputFamily::KBM;
    }
    const std::optional<MenuPad> &pad = ports_[port];
    return pad.has_value() ? pad->family : InputFamily::KBM;
}

const PromptImage &button_icon(InputFamily family, MenuPrompt prompt) {
    static const std::array atlas{
        std::array{steel_cap("ARROW"), steel_cap("ENTER"), steel_cap("ESC")},
        std::array{steel_cap(kDpadLabel), pad_icon('A', kInkXboxA), pad_icon('B', kInkXboxB)},
        std::array{steel_cap(kDpadLabel), pad_icon('A', kInkSwitch), pad_icon('B', kInkSwitch)},
        std::array{steel_cap(kDpadLabel), pad_icon('X', kInkPs4Cross),
                   pad_icon('O', kInkPs4Circle)},
        std::array{steel_cap(kDpadLabel), pad_icon('X', kInkPs5), pad_icon('O', kInkPs5)},
        std::array{steel_cap(kDpadLabel), pad_icon('X', kInkPs2Cross),
                   pad_icon('O', kInkPs2Circle)},
    };
    return atlas[static_cast<unsigned>(family)][static_cast<unsigned>(prompt)];
}
