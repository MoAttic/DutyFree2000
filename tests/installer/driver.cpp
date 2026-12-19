// SPDX-License-Identifier: GPL-3.0-or-later

#include "shimmy_wizard_internal.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <shimmy/wizard.h>
static int drive(const ShimmyGameDescriptor *game) {
    ShimmyWizardState state{};
    shimmy_wizard_init(&state, game);
    std::string path;
    std::getline(std::ifstream("image"), path);
    assert(game->edition_count == 3 && game->game_icon_png_size && game->installer_icon_png_size);
    assert(game->title_banner_png_size && game->launch_game);
    if (!shimmy_wizard_set_media(&state, path.c_str()))
        return 1;
    assert(shimmy_wizard_go_next(&state));
    assert(shimmy_wizard_parse_run(&state, nullptr, nullptr));
    assert(shimmy_wizard_go_next(&state));
    if (std::filesystem::exists("upgrade"))
        assert(state.version_summary.relation == SHIMMY_VER_UPGRADE);
    else
        assert(state.version_summary.relation == SHIMMY_VER_FRESH);
    std::ofstream log("progress");
    bool ok = shimmy_wizard_execute_install(
        &state,
        [](int percent, const char *text, void *data) {
            *static_cast<std::ofstream *>(data) << text << ' ' << percent << '\n';
        },
        &log);
    assert(state.step == SHIMMY_STEP_COMPLETE);
    shimmy_wizard_destroy(&state);
    return ok ? 0 : 1;
}
struct Register {
    Register() {
        shimmy_installer_set_gui_runner(drive);
    }
} registration;
