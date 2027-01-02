// SPDX-License-Identifier: GPL-3.0-or-later
// Which pad each port holds, and the prompt icons of each MoTech prompt family.
#include "ui_button_icons.h"
#include <stdexcept>
#include <string_view>

namespace {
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
constexpr Rgba8 kInkPlain = {250, 249, 244, 255};
constexpr Rgba8 kInkCross = {145, 203, 255, 255};
constexpr Rgba8 kInkCircle = {255, 149, 151, 255};
/** The gamepad buttons that confirm and step back in the menu: south and east. */
constexpr int kConfirmButton = 0;
constexpr int kBackButton = 1;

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
            const bool in_column = x >= kLetterFirst && x <= kLetterLast;
            const bool in_letter = in_column && y >= kLetterFirst && y <= kLetterLast;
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

void MenuDevices::assign(unsigned port, std::optional<MenuPad> pad) {
    if (port >= ports_.size()) {
        ports_.resize(size_t{port} + 1);
    }
    if (ports_[port] == pad) {
        return;
    }
    ports_[port] = pad;
    if (port == 0) {
        use_pad_ = pad.has_value();
    }
}

MoTechPromptFamily MenuDevices::port_family(unsigned port) const {
    if (port >= ports_.size()) {
        return MOTECH_PROMPT_KEYBOARD;
    }
    const std::optional<MenuPad> &pad = ports_[port];
    return pad.has_value() ? pad->family : MOTECH_PROMPT_KEYBOARD;
}

namespace {
/** The ink of the letter on a face button. */
Rgba8 face_ink(MoTechPromptFamily family, int button) {
    if (family == MOTECH_PROMPT_XBOX) {
        return button == kConfirmButton ? kInkXboxA : kInkXboxB;
    }
    if (family == MOTECH_PROMPT_PLAYSTATION) {
        return button == kConfirmButton ? kInkCross : kInkCircle;
    }
    return kInkPlain;
}

/** Draws the cap of the button that does a menu action, with the label MoTech gives it. */
PromptImage action_icon(MoTechPromptFamily family, MoTechPromptGlyph glyph, int button) {
    if (family == MOTECH_PROMPT_KEYBOARD) {
        const char *key = motech_prompt_label(family, glyph);
        if (key == nullptr) {
            throw std::logic_error("The keyboard lacks the label of a menu action");
        }
        return steel_cap(key);
    }
    const char *label = motech_prompt_physical_label(family, button);
    if (label == nullptr) {
        throw std::logic_error("A prompt family lacks a face button");
    }
    // The PlayStation caps are shapes, which the letters X and O stand for.
    if (family == MOTECH_PROMPT_PLAYSTATION) {
        return pad_icon(button == kConfirmButton ? 'X' : 'O', face_ink(family, button));
    }
    const std::string_view text(label);
    return text.size() == 1 ? pad_icon(text.front(), face_ink(family, button)) : steel_cap(text);
}

/** Draws the three prompts of a family. */
std::array<PromptImage, kPromptCount> family_icons(MoTechPromptFamily family) {
    return {steel_cap(family == MOTECH_PROMPT_KEYBOARD ? "ARROW" : kDpadLabel),
            action_icon(family, MOTECH_GLYPH_CONFIRM, kConfirmButton),
            action_icon(family, MOTECH_GLYPH_BACK, kBackButton)};
}
} // namespace

const PromptImage &button_icon(MoTechPromptFamily family, MenuPrompt prompt) {
    static const auto atlas = [] {
        std::array<std::array<PromptImage, kPromptCount>, MOTECH_PROMPT_FAMILY_COUNT> all;
        for (size_t i = 0; i < all.size(); ++i) {
            all[i] = family_icons(static_cast<MoTechPromptFamily>(i));
        }
        return all;
    }();
    return atlas[static_cast<size_t>(family)][static_cast<size_t>(prompt)];
}
