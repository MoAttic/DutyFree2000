// SPDX-License-Identifier: GPL-3.0-or-later
// The Lighting of a headless run. Its frames never reach present(), so submit() has to put the
// saved choice in force. The options open once in a process, so every choice runs as its own unit
// test.
#include "dfs_check.h"
#include "fakes/fake_diagnostics.h"
#include "fakes/fake_disk.h"
#include "fakes/room_level.h"
#include "qcommon/com_public.h"
#include "renderer/r_gs_gpu.h"
#include "renderer/r_public.h"
#include "sys/sys_presenter.h"
#include <memory>
#include <string_view>

namespace sys = dfs::sys;
using namespace dfs::renderer;
using namespace dfs::test::room;

namespace {
/** A presenter that shows nothing. */
class NoPresenter final : public sys::Presenter {
  public:
    sys::NativeInput present(const sys::GpuDisplay &, sys::Presentation,
                             const sys::OverlayFrame *) override {
        return {};
    }
    sys::Size output() const override {
        return {};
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

/** The level in play, none at the first frame as at the boot of the game. */
std::optional<uint32_t> g_level;

std::optional<LightSite> light_site() {
    return LightSite{g_level, "/data", false};
}

/** A saved Lighting choice and the draws one pass of the room then takes: none when the guest draws
 *  it, one lit at the vertices in Dynamic and one more for the lightmap in Baked. */
struct Choice {
    std::string_view name;
    int mode;
    size_t draws;
};
constexpr Choice kChoices[] = {{"authentic", MOTECH_LIGHT_BACKEND_AUTHENTIC, 0},
                               {"baked", MOTECH_LIGHT_BACKEND_BAKED, 2},
                               {"dynamic", MOTECH_LIGHT_BACKEND_TRACED, 1}};

/** The first headless frame puts the saved choice in force, although the settings also ask for a
 *  Sync and a Display mode that there is no window to take. */
void a_headless_run_draws(const Choice &choice) {
    auto &disk = dfs::test::fake_disk();
    const MoTechLightSceneLight lights[] = {{sun(0.5f), 0}};
    for (const auto &[name, bytes] : files_of({.lights = lights})) {
        disk.put("/data/" + name, bytes);
    }
    disk.put("/user/config.cfg", "seta lighting_mode \"" + std::to_string(choice.mode) +
                                     "\"\nseta display_mode \"2\"\nseta sync \"1\"\n");
    sys::fake_diagnostics().headless = true;
    NoPresenter screen;
    sys::install_presenter(&screen);
    Host host{};
    host.light_site = light_site;
    configure(host);
    use_engine(std::make_shared<dfs::Engine>("/user"));

    Frame frame;
    frame.display.target = 1;
    frame.display.source = {0, 0, 1, 1};
    frame.size = {1, 1};
    CHECK(!submit(1, frame));

    g_level = kLevel;
    CHECK(rooms_take() == (choice.draws != 0));
    constexpr float kIdentity[] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    rooms_view(kIdentity, {});
    const uint64_t id = rooms_draw(kRoom, kOpaquePass);
    CHECK((id != 0) == (choice.draws != 0));
    CHECK(id == 0 || (draw(id) && draw(id)->meshes.size() == choice.draws));
    sys::install_presenter(nullptr);
}
} // namespace

int main(int argc, char **argv) {
    test_begin();
    const std::string_view asked = argc == 2 ? argv[1] : "";
    bool ran = false;
    for (const Choice &choice : kChoices) {
        if (choice.name == asked) {
            a_headless_run_draws(choice);
            ran = true;
        }
    }
    CHECK(ran);
    return test_finish() != 0 ? 1 : 0;
}
