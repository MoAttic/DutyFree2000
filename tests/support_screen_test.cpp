// SPDX-License-Identifier: GPL-3.0-or-later
// The support screen of the third boot: the boot count on a fake disk, the copy and the links, the
// swipe it comes and goes with, its keys and its pointer, and where it draws.
#include "dfs_check.h"
#include "fakes/fake_disk.h"
#include "menu_art_fake.h"
#include "sys/sys_tap.h"
#include "ui/ui_public.h"
#include "ui/ui_support.h"
#include <algorithm>
#include <cmath>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
namespace sys = dfs::sys;
using dfs::test::fake_disk;

constexpr const char *kFolder = "/home/player/user";
constexpr const char *kCount = "/home/player/user/boot_count";
constexpr int kWide = 1280, kHigh = 720;

/** Keeps the left edge of everything the screen draws. */
struct Edges final : dfs::ui::QuadSink {
    std::vector<float> lefts;
    bool use_icons(std::span<const uint32_t>, sys::Size) override {
        return true;
    }
    bool icons_ready() const override {
        return true;
    }
    void clip(const sys::Rect *) override {}
    void fill(sys::Rect rect, uint32_t) override {
        lefts.push_back(static_cast<float>(rect.x));
    }
    void shape(const sys::MenuRect &, const sys::MenuRect &dest, uint32_t) override {
        lefts.push_back(dest.x);
    }
    void picture(const sys::MenuImage &, const sys::MenuRect &, sys::Rect dest, uint32_t) override {
        lefts.push_back(static_cast<float>(dest.x));
    }
    void icon(sys::Rect, sys::Rect dest, uint32_t) override {
        lefts.push_back(static_cast<float>(dest.x));
    }
};

/** A screen with the copy of the third boot, with what it played and opened. */
struct Rig {
    std::vector<MenuCue> played;
    std::vector<std::string> opened;
    SupportScreen screen;
    explicit Rig(const MoTechSupportSplash &copy) : screen(copy) {
        screen.play = [this](MenuCue cue) { played.push_back(cue); };
        screen.open_url = [this](const char *url) { opened.emplace_back(url); };
    }
};

MoTechSupportSplash third_boot() {
    fake_disk().clear();
    fake_disk().put(kCount, "2");
    const auto copy = support_on_boot(kFolder, support_run(false, nullptr));
    CHECK(copy.has_value());
    return *copy;
}

void the_screen_opens_on_the_third_boot_alone() {
    fake_disk().clear();
    for (int boot = 1; boot <= 4; ++boot) {
        const auto copy = support_on_boot(kFolder, support_run(false, nullptr));
        CHECK(copy.has_value() == (boot == 3));
        CHECK(fake_disk().text(kCount) == std::to_string(boot));
    }
}

void a_headless_or_testbench_run_counts_no_boot() {
    fake_disk().clear();
    fake_disk().put(kCount, "2");
    CHECK(!support_on_boot(kFolder, support_run(true, nullptr)));
    CHECK(!support_on_boot(kFolder, support_run(false, "1")));
    CHECK(fake_disk().text(kCount) == "2");
    CHECK(support_on_boot(kFolder, support_run(false, nullptr)).has_value());
}

void a_count_that_cannot_be_read_is_refused() {
    for (const std::string_view bytes : {"", "0", "two", "2 ", "-1"}) {
        fake_disk().clear();
        fake_disk().put(kCount, bytes);
        bool refused = false;
        try {
            (void)support_on_boot(kFolder, support_run(false, nullptr));
        } catch (const std::runtime_error &) {
            refused = true;
        }
        CHECK(refused);
    }
}

void the_copy_is_that_of_the_port() {
    const MoTechSupportSplash copy = third_boot();
    CHECK(std::string_view(copy.heading) == "I hope you're enjoying DutyFree2000!");
    CHECK(std::string_view(copy.link_label) == "Support appreciated");
    CHECK(std::string_view(copy.support_url) == "https://itsmo.me/support");
    CHECK(std::string_view(copy.more_work_label) == "Check out my other work");
    CHECK(std::string_view(copy.more_work_url) == "https://itsmo.me/attic");
    CHECK(std::string_view(copy.continue_label) == "Continue");
    CHECK(std::string_view(copy.footer) == "This screen will not show again.");
    CHECK(copy.badge_asset == nullptr);
    for (const std::string_view text : {std::string_view(copy.heading),
                                        {copy.link_label},
                                        {copy.support_url},
                                        {copy.more_work_url}}) {
        CHECK(text.find("ko-fi") == std::string_view::npos);
        CHECK(text.find("Ko-fi") == std::string_view::npos);
    }
}

bool near(float a, float b) {
    return std::abs(a - b) < 0.001f;
}

void it_swipes_in_from_the_right_and_out_to_the_left() {
    Rig rig(third_boot());
    rig.screen.begin();
    CHECK((rig.played == std::vector<MenuCue>{MenuCue::Unlock}));
    CHECK(rig.screen.phase() == SupportPhase::In && near(rig.screen.slide(), 1.0f));
    rig.screen.step(OptionsKey::Confirm);
    rig.screen.advance(kSupportSlideSeconds / 2);
    CHECK(near(rig.screen.slide(), 1.0f - std::sin(0.785398f)));
    rig.screen.advance(kSupportSlideSeconds);
    CHECK(rig.screen.phase() == SupportPhase::Rest && near(rig.screen.slide(), 0.0f));
    rig.screen.step(OptionsKey::Confirm);
    CHECK(rig.screen.phase() == SupportPhase::Out && near(rig.screen.slide(), 0.0f));
    rig.screen.advance(kSupportSlideSeconds / 2);
    CHECK(near(rig.screen.slide(), std::cos(0.785398f) - 1.0f));
    rig.screen.advance(kSupportSlideSeconds / 2);
    CHECK(rig.screen.done() && near(rig.screen.slide(), -1.0f));
    CHECK(rig.opened.empty());
}

void the_keys_open_the_links_and_back_continues() {
    Rig rig(third_boot());
    rig.screen.advance(kSupportSlideSeconds);
    CHECK(rig.screen.selected() == kSupportContinue);
    rig.screen.step(OptionsKey::Up);
    rig.screen.step(OptionsKey::Confirm);
    rig.screen.step(OptionsKey::Up);
    rig.screen.step(OptionsKey::Confirm);
    CHECK((rig.opened ==
           std::vector<std::string>{"https://itsmo.me/attic", "https://itsmo.me/support"}));
    CHECK(rig.screen.phase() == SupportPhase::Rest);
    rig.screen.step(OptionsKey::Back);
    CHECK(rig.screen.phase() == SupportPhase::Out);
}

/** The middle of a row in the pixels of the layout. */
MoTechPointerPoint middle_of(const MenuLayout &layout, size_t row) {
    const SupportBox box = support_box(row);
    return {static_cast<float>(layout.x(box.x + box.width / 2)),
            static_cast<float>(layout.y(box.line + box.lines / 2))};
}

void the_pointer_focuses_and_presses_a_row() {
    Rig rig(third_boot());
    const MenuLayout layout = support_layout(kWide, kHigh);
    rig.screen.click(middle_of(layout, kSupportLink), layout);
    CHECK(rig.opened.empty());
    rig.screen.advance(kSupportSlideSeconds);
    rig.screen.hover(middle_of(layout, kSupportWork), layout);
    CHECK(rig.screen.selected() == kSupportWork);
    rig.screen.click(middle_of(layout, kSupportLink), layout);
    CHECK((rig.opened == std::vector<std::string>{"https://itsmo.me/support"}));
    rig.screen.click(std::nullopt, layout);
    rig.screen.click(MoTechPointerPoint{0, 0}, layout);
    CHECK(rig.opened.size() == 1);
    rig.screen.click(middle_of(layout, kSupportContinue), layout);
    CHECK(rig.screen.phase() == SupportPhase::Out);
}

/** A finger that goes down on one point and comes up on another. */
void swipe(SupportScreen &screen, const MenuLayout &layout,
           std::optional<MoTechPointerPoint> down, std::optional<MoTechPointerPoint> up) {
    screen.touch(3, MOTECH_SUPPORT_TOUCH_DOWN, down, layout);
    screen.touch(3, MOTECH_SUPPORT_TOUCH_UP, up, layout);
}

void a_tap_opens_a_link_and_continue_dismisses() {
    Rig rig(third_boot());
    const MenuLayout layout = support_layout(kWide, kHigh);
    const auto link = middle_of(layout, kSupportLink), work = middle_of(layout, kSupportWork);
    swipe(rig.screen, layout, link, link);
    CHECK(rig.opened.empty());
    rig.screen.advance(kSupportSlideSeconds);
    swipe(rig.screen, layout, link, link);
    swipe(rig.screen, layout, work, work);
    CHECK((rig.opened ==
           std::vector<std::string>{"https://itsmo.me/support", "https://itsmo.me/attic"}));
    CHECK(rig.screen.phase() == SupportPhase::Rest);
    const auto leave = middle_of(layout, kSupportContinue);
    swipe(rig.screen, layout, leave, leave);
    CHECK(rig.screen.phase() == SupportPhase::Out && rig.opened.size() == 2);
}

void a_finger_dragged_off_a_row_presses_nothing() {
    Rig rig(third_boot());
    rig.screen.advance(kSupportSlideSeconds);
    const MenuLayout layout = support_layout(kWide, kHigh);
    const auto link = middle_of(layout, kSupportLink), work = middle_of(layout, kSupportWork);
    const auto leave = middle_of(layout, kSupportContinue);
    swipe(rig.screen, layout, link, work);
    swipe(rig.screen, layout, link, std::nullopt);
    swipe(rig.screen, layout, std::nullopt, link);
    swipe(rig.screen, layout, leave, link);
    rig.screen.touch(3, MOTECH_SUPPORT_TOUCH_DOWN, link, layout);
    rig.screen.touch(3, MOTECH_SUPPORT_TOUCH_CANCEL, link, layout);
    rig.screen.touch(3, MOTECH_SUPPORT_TOUCH_UP, link, layout);
    CHECK(rig.opened.empty() && rig.screen.phase() == SupportPhase::Rest);
}

void a_point_of_the_window_maps_into_the_placed_picture() {
    const dfs::sys::Rect placed{100, 50, 800, 600};
    const dfs::sys::Size design{400, 300};
    const auto at = support_placed_point(placed, design, 500.0f, 350.0f);
    CHECK(at && near(at->x, 200.0f) && near(at->y, 150.0f));
    CHECK(!support_placed_point(placed, design, 99.0f, 350.0f));
    CHECK(!support_placed_point(placed, design, 500.0f, 650.0f));
}

void a_shut_tap_box_keeps_no_touch() {
    dfs::sys::TapBox box;
    dfs::sys::Event touch;
    CHECK(!box.post(touch) && !box.take(touch));
    box.open(true);
    CHECK(box.is_open() && box.post(touch) && box.take(touch) && !box.take(touch));
    CHECK(box.post(touch));
    box.open(false);
    box.open(true);
    CHECK(!box.take(touch));
    for (size_t i = 0; i < dfs::sys::TapBox::kMost; ++i) {
        CHECK(box.post(touch));
    }
    CHECK(!box.post(touch));
}

/** The left edges of all the screen draws now. */
std::vector<float> drawn(const SupportScreen &screen) {
    Edges edges;
    MenuRenderer{edges}.draw_support(screen, support_layout(kWide, kHigh));
    return edges.lefts;
}

void it_starts_off_the_right_edge_and_rests_inside_the_picture() {
    use_fake_art();
    Rig rig(third_boot());
    const auto before = drawn(rig.screen);
    CHECK(!before.empty() &&
          std::all_of(before.begin(), before.end(), [](float x) { return x >= kWide; }));
    rig.screen.advance(kSupportSlideSeconds);
    const auto rest = drawn(rig.screen);
    CHECK(rest.size() == before.size());
    CHECK(std::all_of(rest.begin(), rest.end(), [](float x) { return x >= 0 && x < kWide; }));
}

} // namespace

int main() {
    test_begin();
    the_screen_opens_on_the_third_boot_alone();
    a_headless_or_testbench_run_counts_no_boot();
    a_count_that_cannot_be_read_is_refused();
    the_copy_is_that_of_the_port();
    it_swipes_in_from_the_right_and_out_to_the_left();
    the_keys_open_the_links_and_back_continues();
    the_pointer_focuses_and_presses_a_row();
    a_tap_opens_a_link_and_continue_dismisses();
    a_finger_dragged_off_a_row_presses_nothing();
    a_point_of_the_window_maps_into_the_placed_picture();
    a_shut_tap_box_keeps_no_touch();
    it_starts_off_the_right_edge_and_rests_inside_the_picture();
    return test_finish();
}
