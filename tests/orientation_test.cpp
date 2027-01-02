// SPDX-License-Identifier: GPL-3.0-or-later
// Screen Orientation on a desktop, through the renderer of the player: the saved turn of a launch,
// each change from the console, and the pixels a turned show puts on the glass. The window calls
// are wrapped at the link and the presenter records, so no SDL window, driver or disc is needed.
#include "dfs_check.h"
#include "fakes/fake_diagnostics.h"
#include "fakes/fake_disk.h"
#include "qcommon/com_engine.h"
#include "renderer/r_public.h"
#include "sys/sys_gpu.h"
#include "sys/sys_presenter.h"
#include "sys/sys_public.h"
#include "sys/sys_software.h"
#include "ui/ui_options.h"
#include <memory>
#include <span>
#include <string>
#include <vector>

extern "C" {
#include <motech/orientation.h>
}

namespace sys = dfs::sys;
namespace renderer = dfs::renderer;

namespace {
/** The upright picture of the faked window. */
constexpr sys::Size kUpright{160, 90};

/** The faked window and what the renderer asked of it. */
struct Window {
    bool open = false;
    /** The turn in force at each change of the window mode. */
    std::vector<uint32_t> placed;
} g_window;

/** A presenter that keeps the placement of the last frame. */
class Recorder final : public sys::Presenter {
  public:
    sys::Presentation placement;
    int frames = 0;

    sys::NativeInput present(const sys::GpuDisplay &, sys::Presentation asked,
                             const sys::OverlayFrame *) override {
        placement = asked;
        ++frames;
        return {};
    }
    uint64_t await_turn(uint64_t) override {
        return sys::monotonic_ns();
    }
    sys::Size output() const override {
        return sys::turned_size(kUpright, sys::screen_turns());
    }
    uint64_t presented() const override {
        return 0;
    }
    uint64_t last_present_ns() const override {
        return 0;
    }
    std::optional<uint64_t> last_gpu_ns() const override {
        return std::nullopt;
    }
};
} // namespace

bool wrapped_window_open() __asm__("__wrap__ZN3dfs3sys11window_openEv");
bool wrapped_window_open() {
    return g_window.open;
}
void wrapped_open_window(sys::Size) __asm__("__wrap__ZN3dfs3sys11open_windowENS0_4SizeE");
void wrapped_open_window(sys::Size) {
    g_window.open = true;
}
std::string wrapped_set_mode(sys::Size, int,
                             bool) __asm__("__wrap__ZN3dfs3sys8set_modeB5cxx11ENS0_4SizeEib");
std::string wrapped_set_mode(sys::Size, int, bool) {
    g_window.placed.push_back(sys::screen_turns());
    return {};
}
sys::Display wrapped_display() __asm__("__wrap__ZN3dfs3sys7displayEv");
sys::Display wrapped_display() {
    return {kUpright, 0, false};
}
void wrapped_save_display() __asm__("__wrap__ZN3dfs3sys12save_displayEv");
void wrapped_save_display() {}
void wrapped_restore_display() __asm__("__wrap__ZN3dfs3sys15restore_displayEv");
void wrapped_restore_display() {}
bool wrapped_set_vsync(bool) __asm__("__wrap__ZN3dfs3sys9set_vsyncEb");
bool wrapped_set_vsync(bool) {
    return true;
}

namespace {
/** Both host kinds take every choice of Screen Orientation, in both directions. */
void every_host_takes_every_choice() {
    const TsOptions base;
    for (const bool native : {false, true}) {
        for (int value = 0; value < static_cast<int>(MOTECH_ORIENTATION_COUNT); ++value) {
            TsOptions next = base;
            next.orientation = value;
            CHECK(renderer::unavailable_option(next, base, 1, native).empty());
            CHECK(renderer::unavailable_option(base, next, 1, native).empty());
        }
    }
}

/** Submits one guest field and returns the quarter turns the presenter was asked for. */
uint32_t shown_turns(Recorder &screen, uint64_t field) {
    renderer::Frame frame{};
    frame.display.target = 1;
    frame.display.source = {0, 0, 1, 1};
    frame.size = {1, 1};
    const int before = screen.frames;
    renderer::submit(field, frame);
    CHECK(screen.frames == before + 1);
    return screen.placement.turns;
}

/** Shows four colored quarters with the placement of the renderer on the software device and checks
 *  that a quarter turn clockwise reaches the glass: the bottom left quarter comes to the top left.
 */
void the_turn_reaches_the_pixels(const sys::Presentation &placement) {
    constexpr uint32_t kTarget = 9;
    constexpr uint32_t kRed = 0xFF0000FF, kGreen = 0xFF00FF00, kBlue = 0xFFFF0000,
                       kWhite = 0xFFFFFFFF;
    std::vector<uint32_t> glass;
    sys::Size size{};
    sys::SoftwareDevice device(
        [&](std::span<const uint32_t> pixels, sys::Size shown) {
            glass.assign(pixels.begin(), pixels.end());
            size = shown;
        },
        1);
    sys::GpuList list;
    list.create_target(kTarget, kUpright, false);
    const std::vector<uint32_t> quarters{kRed, kGreen, kBlue, kWhite};
    list.upload_target(kTarget, {0, 0, kUpright.w, kUpright.h}, {2, 2}, quarters);
    sys::gpu_enqueue(std::move(list));
    (void)sys::gpu_service(device.api());
    sys::GpuDisplay display;
    display.target = kTarget;
    display.source = {0, 0, kUpright.w, kUpright.h};
    device.show(display, kUpright, placement, nullptr);
    CHECK(size.w == kUpright.h && size.h == kUpright.w);
    const auto at = [&](int x, int y) { return glass.at(size_t(y) * size_t(size.w) + size_t(x)); };
    const int left = size.w / 4, right = size.w * 3 / 4, top = size.h / 4, low = size.h * 3 / 4;
    CHECK(at(left, top) == kBlue && at(right, top) == kRed);
    CHECK(at(left, low) == kWhite && at(right, low) == kGreen);
}
} // namespace

int main() {
    test_begin();
    every_host_takes_every_choice();
    // Unit tests start headless, where no display option is applied at all.
    sys::fake_diagnostics().headless = false;

    const std::filesystem::path folder = "/orientation";
    dfs::test::fake_disk().put(folder / "config.cfg", "seta r_orientation \"90\"\n");
    Recorder screen;
    sys::install_presenter(&screen);
    auto engine = std::make_shared<dfs::Engine>(folder);
    renderer::configure({});
    renderer::use_engine(engine);

    // A launch with a saved 90 turns the window and the picture.
    CHECK(shown_turns(screen, 1) == 1);
    CHECK(sys::screen_turns() == 1);
    CHECK(!g_window.placed.empty() && g_window.placed.back() == 1);
    CHECK(screen.placement.backdrop == sys::Backdrop::Around);
    // The quarters are judged as a match shows them, without the smoke of a menu.
    sys::Presentation match = screen.placement;
    match.backdrop = sys::Backdrop::None;
    the_turn_reaches_the_pixels(match);

    // Each later choice applies at once and is saved for the next launch.
    uint64_t field = 1;
    for (const auto &[text, turns] :
         {std::pair{"180", 2U}, std::pair{"auto", 0U}, std::pair{"270", 3U},
          std::pair{"system", 0U}, std::pair{"90", 1U}, std::pair{"landscape", 0U},
          std::pair{"0", 0U}}) {
        CHECK(engine->exec((std::string("seta r_orientation ") + text).c_str()));
        CHECK(shown_turns(screen, ++field) == turns);
        CHECK(sys::screen_turns() == turns && g_window.placed.back() == turns);
        // A menu turned on its side lies on smoke that fills the window.
        CHECK(screen.placement.backdrop ==
              (turns % 2 != 0 ? sys::Backdrop::Around : sys::Backdrop::None));
        CHECK(dfs::test::fake_disk()
                  .text((folder / "config.cfg").string())
                  .find(std::string("seta r_orientation \"") + text + "\"") != std::string::npos);
    }
    return test_finish() != 0 ? 1 : 0;
}
