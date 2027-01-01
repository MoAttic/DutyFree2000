// SPDX-License-Identifier: GPL-3.0-or-later
// The Lighting of a headless run. It never presents a frame, so the first take of the rooms has to
// put the saved choice in force. The options open once in a process, so every choice runs as its
// own unit test.
#include "dfs_check.h"
#include "fakes/fake_diagnostics.h"
#include "fakes/fake_disk.h"
#include "fakes/room_level.h"
#include "qcommon/com_public.h"
#include "renderer/r_gs_gpu.h"
#include "renderer/r_public.h"
#include <memory>
#include <string_view>

using namespace dfs::renderer;
using namespace dfs::test::room;

namespace {
/** The level in play, none at the first tick as at the boot of the game. */
std::optional<uint32_t> g_level;
bool g_networked = false;

std::optional<LightSite> light_site() {
    return LightSite{g_level, "/data", g_networked};
}

/** A saved Lighting choice and the draws one pass of the room then takes: one lit at the vertices,
 *  and one more for the lightmap in Baked. */
struct Choice {
    std::string_view name;
    int mode;
    size_t draws;
};
constexpr Choice kChoices[] = {{"authentic", MOTECH_LIGHT_BACKEND_AUTHENTIC, 1},
                               {"baked", MOTECH_LIGHT_BACKEND_BAKED, 2},
                               {"dynamic", MOTECH_LIGHT_BACKEND_TRACED, 1}};

/** A headless run draws the saved choice from the first level on, although the settings also ask
 *  for a Sync and a Display mode that there is no window to take. */
void a_headless_run_draws(const Choice &choice) {
    auto &disk = dfs::test::fake_disk();
    const MoTechLightSceneLight lights[] = {{sun(0.5f), 0}};
    for (const auto &[name, bytes] : files_of({.lights = lights})) {
        disk.put("/data/" + name, bytes);
    }
    disk.put("/user/config.cfg", "seta lighting_mode \"" + std::to_string(choice.mode) +
                                     "\"\nseta display_mode \"2\"\nseta sync \"1\"\n");
    dfs::sys::fake_diagnostics().headless = true;
    Host host{};
    host.light_site = light_site;
    configure(host);
    use_engine(std::make_shared<dfs::Engine>("/user"));

    CHECK(!rooms_take(false)); // no level yet
    g_level = kLevel;
    CHECK(rooms_take(false));
    constexpr float kIdentity[] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    rooms_view(kIdentity, {});
    const uint64_t id = rooms_draw(kRoom, kOpaquePass);
    CHECK(draw(id) && draw(id)->meshes.size() == choice.draws);
    // What goes into guest memory is a name, and never an id that this process counts.
    const uint64_t still = world_rests();
    CHECK((id & kDrawNameBit) && (still & kDrawNameBit) && still != id);
    CHECK(draw(still) && draw(still)->kind == DrawKind::Mark);
    // The host draws no fog, so the game keeps the rooms that Authentic shows with fog.
    CHECK(rooms_take(true) == (choice.mode != MOTECH_LIGHT_BACKEND_AUTHENTIC));
    // Every machine of a match holds the same guest memory, so nothing is named there.
    g_networked = true;
    CHECK(!rooms_take(false) && world_rests() == 0);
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
