// SPDX-License-Identifier: GPL-3.0-or-later
// Host demos of a launch: the files of the mod and of the user, playing one on demand and recording
// the next played level.
#pragma once
#include "qcommon/com_engine.h"
#include "qcommon/com_mod.h"
#include <filesystem>
#include <optional>

namespace dfs::demos {
/** The cvar with a demo to play once the title screen shows, or 0. */
inline constexpr const char *kPlayCvar = "g_demoPlay";
/** The cvar with the number the next played level is recorded as, or 0. */
inline constexpr const char *kRecordCvar = "g_demoRecord";

/** Declares the cvars of demos. Call it before the settings file runs. */
void declare(Engine &engine);

/** Holds the demo hooks of a run and writes a recording that no later level ended. */
struct Session {
    Session() = default;
    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;
    ~Session();
};

/** Installs the demo hooks the cvars and the demo files ask for. With no file and no cvar the game
 *  is left as it is. Call it after GetGameAPI. Throws when a cvar asks for what the run cannot
 *  give. */
void install(const Engine &engine, const std::filesystem::path &user_root,
             std::optional<ModPack> mod);
} // namespace dfs::demos
