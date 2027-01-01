// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ui_support.h"
#include "sys/sys_disk.h"
#include "sys/sys_public.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <stdexcept>
#include <string>
#include <system_error>

namespace {
/** The file of the user folder that holds the number of boots. */
constexpr const char *kBootCountFile = "boot_count";
/** What the screen of this port says and where its buttons lead. */
constexpr MoTechSupportSplashConfig kConfig{
    "DutyFree2000", "https://itsmo.me/support", "Support appreciated",
    nullptr,        "Check out my other work",  "https://itsmo.me/attic"};
/** The two link rows in units and lines, and the wider band of Continue. */
constexpr float kPlateLeft = 140.0f, kPlateWidth = 360.0f, kPlateLines = 32.0f;
constexpr float kLinkLine = 65.0f, kWorkLine = 101.0f, kContinueLine = 144.0f;
constexpr SupportBox kContinueBox{menu_row_left, kContinueLine, menu_row_right - menu_row_left,
                                  menu_row_lines};

/** Reads the boots counted so far, none before the first one. */
uint32_t boots_counted(const std::filesystem::path &file) {
    std::string text;
    const dfs::sys::Read read = dfs::sys::read_file(file, text);
    if (read == dfs::sys::Read::missing) {
        return 0;
    }
    uint32_t count = 0;
    const char *const end = text.data() + text.size();
    const auto [stop, error] = std::from_chars(text.data(), end, count);
    const bool unread = read != dfs::sys::Read::ok;
    const bool garbled = error != std::errc{} || stop != end;
    const bool out_of_range = count == 0 || count == UINT32_MAX;
    const bool damaged = unread || garbled;
    if (damaged || out_of_range) {
        throw std::runtime_error("Cannot read the boot count in " + file.string());
    }
    return count;
}

/** Adds this boot to the count on disk and answers its number. */
uint32_t count_boot(const std::filesystem::path &folder) {
    const std::filesystem::path file = folder / kBootCountFile;
    const uint32_t count = boots_counted(file) + 1;
    if (!dfs::sys::make_folders(folder) || !dfs::sys::write_atomic(file, std::to_string(count))) {
        throw std::runtime_error("Cannot save the boot count in " + file.string());
    }
    return count;
}
} // namespace

SupportBox support_box(size_t row) {
    if (row == kSupportContinue) {
        return kContinueBox;
    }
    return {kPlateLeft, row == kSupportLink ? kLinkLine : kWorkLine, kPlateWidth, kPlateLines};
}

MenuLayout support_layout(int width, int height) {
    return menu_layout(MenuPart::Tab, 0, width, height);
}

std::optional<MoTechPointerPoint> support_placed_point(dfs::sys::Rect placed, dfs::sys::Size design,
                                                       float x, float y) {
    const float across = x - static_cast<float>(placed.x);
    const float down = y - static_cast<float>(placed.y);
    const bool before = across < 0.0f || down < 0.0f;
    const bool past =
        across >= static_cast<float>(placed.w) || down >= static_cast<float>(placed.h);
    if (before || past) {
        return std::nullopt;
    }
    return MoTechPointerPoint{across * static_cast<float>(design.w) / static_cast<float>(placed.w),
                              down * static_cast<float>(design.h) / static_cast<float>(placed.h)};
}

MoTechSupportTouchPhase support_phase(dfs::sys::EventType type) {
    if (type == dfs::sys::EventType::TouchDown) {
        return MOTECH_SUPPORT_TOUCH_DOWN;
    }
    if (type == dfs::sys::EventType::TouchUp) {
        return MOTECH_SUPPORT_TOUCH_UP;
    }
    return MOTECH_SUPPORT_TOUCH_CANCEL;
}

MoTechSupportSplashRun support_run(bool headless, const char *testbench) {
    return {headless, testbench != nullptr};
}

std::optional<MoTechSupportSplash> support_on_boot(const std::filesystem::path &folder,
                                                   MoTechSupportSplashRun run) {
    if (run.headless || run.testbench) {
        return std::nullopt;
    }
    MoTechSupportSplash copy{};
    bool opened = false;
    if (motech_support_splash_open(&kConfig, run, count_boot(folder), &copy, &opened) !=
        MOTECH_OK) {
        throw std::logic_error("The support screen refused its config");
    }
    if (!opened) {
        return std::nullopt;
    }
    return copy;
}

void SupportScreen::begin() {
    sound(MenuCue::Unlock);
}

void SupportScreen::advance(double seconds) {
    clock_ += seconds;
    if (phase_ != SupportPhase::In && phase_ != SupportPhase::Out) {
        return;
    }
    phase_seconds_ = std::min(phase_seconds_ + seconds, kSupportSlideSeconds);
    if (phase_seconds_ >= kSupportSlideSeconds) {
        phase_ = phase_ == SupportPhase::In ? SupportPhase::Rest : SupportPhase::Done;
        phase_seconds_ = 0.0;
    }
}

float SupportScreen::slide() const {
    const auto quarter =
        static_cast<float>(phase_seconds_ / kSupportSlideSeconds) * (std::numbers::pi_v<float> / 2);
    switch (phase_) {
    case SupportPhase::In:
        return 1.0f - std::sin(quarter);
    case SupportPhase::Rest:
        return 0.0f;
    case SupportPhase::Out:
        return std::cos(quarter) - 1.0f;
    case SupportPhase::Done:
        break;
    }
    return -1.0f;
}

/** Plays a sound when the game lends its sounds. */
void SupportScreen::sound(MenuCue cue) const {
    if (play) {
        play(cue);
    }
}

void SupportScreen::dismiss() {
    if (phase_ == SupportPhase::Out || phase_ == SupportPhase::Done) {
        return;
    }
    phase_ = SupportPhase::Out;
    phase_seconds_ = 0.0;
}

/** Acts on the row in focus: Continue leaves, a link row opens its page and stays. */
void SupportScreen::press() {
    if (selected_ == kSupportContinue) {
        sound(MenuCue::Back);
        dismiss();
        return;
    }
    sound(MenuCue::Change);
    if (open_url) {
        open_url(selected_ == kSupportLink ? copy_.support_url : copy_.more_work_url);
    }
}

void SupportScreen::step(OptionsKey key) {
    if (phase_ != SupportPhase::Rest) {
        return;
    }
    if (key == OptionsKey::Up || key == OptionsKey::Down) {
        selected_ = (selected_ + (key == OptionsKey::Up ? kSupportRows - 1 : 1)) % kSupportRows;
        sound(MenuCue::Move);
    } else if (key == OptionsKey::Confirm) {
        press();
    } else if (key == OptionsKey::Back) {
        selected_ = kSupportContinue;
        press();
    }
}

/** The row under a point, none while the screen moves. */
std::optional<size_t> SupportScreen::row_at(std::optional<MoTechPointerPoint> point,
                                            const MenuLayout &layout) const {
    if (phase_ != SupportPhase::Rest || !point) {
        return std::nullopt;
    }
    for (size_t row = 0; row < kSupportRows; ++row) {
        const SupportBox box = support_box(row);
        const bool across = point->x >= static_cast<float>(layout.x(box.x)) &&
                            point->x < static_cast<float>(layout.x(box.x + box.width));
        const bool down = point->y >= static_cast<float>(layout.y(box.line)) &&
                          point->y < static_cast<float>(layout.y(box.line + box.lines));
        if (across && down) {
            return row;
        }
    }
    return std::nullopt;
}

void SupportScreen::hover(std::optional<MoTechPointerPoint> point, const MenuLayout &layout) {
    const auto row = row_at(point, layout);
    if (row && *row != selected_) {
        selected_ = *row;
        sound(MenuCue::Move);
    }
}

void SupportScreen::touch(uint64_t finger, MoTechSupportTouchPhase phase,
                          std::optional<MoTechPointerPoint> point, const MenuLayout &layout) {
    if (phase_ != SupportPhase::Rest) {
        tap_ = {};
        return;
    }
    const auto rect = [&layout](size_t row) {
        const SupportBox box = support_box(row);
        const auto left = static_cast<float>(layout.x(box.x));
        const auto top = static_cast<float>(layout.y(box.line));
        return MoTechRect{left, top, static_cast<float>(layout.x(box.x + box.width)) - left,
                          static_cast<float>(layout.y(box.line + box.lines)) - top};
    };
    const MoTechSupportRows rows{rect(kSupportLink), rect(kSupportWork), rect(kSupportContinue)};
    // A finger off the layout lies in no row, so it starts no tap and ends one without a press.
    const MoTechPointerPoint at = point.value_or(MoTechPointerPoint{-1.0f, -1.0f});
    const MoTechSupportTouch sample{finger, phase, at.x, at.y};
    MoTechSupportTapped tapped{};
    if (motech_support_tap_step(&tap_, &copy_, &rows, &sample, &tapped) != MOTECH_OK) {
        throw std::logic_error("The support screen refused a touch");
    }
    if (tapped.row != MOTECH_SUPPORT_ROW_NONE) {
        selected_ = static_cast<size_t>(tapped.row) - MOTECH_SUPPORT_ROW_LINK;
        press();
    }
}

void SupportScreen::click(std::optional<MoTechPointerPoint> point, const MenuLayout &layout) {
    if (const auto row = row_at(point, layout)) {
        selected_ = *row;
        press();
    }
}
