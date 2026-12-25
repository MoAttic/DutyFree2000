// SPDX-License-Identifier: GPL-3.0-or-later
#include "boot/game_demo.h"
#include "boot/game_sim.h"
#include "g_public.h"
#include "qcommon/com_demo.h"
#include "sys/sys_public.h"
#include "sys/sys_report.h"
#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

namespace dfs::demos {
namespace {
/** Reads the number of a demo cvar, which its rule has checked. */
uint32_t number(const Engine &engine, const char *name) {
    const char *text = engine.get(name);
    uint32_t value = 0;
    const char *end = text + std::strlen(text);
    const auto read = std::from_chars(text, end, value);
    if (read.ec != std::errc{} || read.ptr != end) {
        throw std::runtime_error(std::string(name) + " is not a number: " + text);
    }
    return value;
}

/** The rule of a demo cvar. */
bool demo_number(const char *text) {
    const std::string_view view(text);
    uint32_t value = 0;
    const auto read = std::from_chars(view.data(), view.data() + view.size(), value);
    return read.ec == std::errc{} && read.ptr == view.data() + view.size() &&
           value <= DemoLibrary::kLastNumber;
}

/** Tells whether the run steps the guest in a way that hooks which wait cannot take part in. */
bool stepped_by_ring(const Engine &engine) {
    return std::string_view(engine.get(sim::kTierCvar)) != "0" ||
           std::string_view(engine.get(sim::kNetModeCvar)) != "0";
}

/** Writes the recording in progress and reports a failure, for the ends of a run that cannot
 *  throw. */
void finish_recording() {
    try {
        game_finish_demo_recording();
    } catch (const std::exception &error) {
        dfs_write_text(stderr, "demo: %s\n", error.what());
    }
}

/** Builds the writer of a recording. Refuses a number whose file the user already has. */
std::function<void(const std::string &)> recorder(const Engine &engine,
                                                  const std::filesystem::path &file) {
    if (std::string_view(engine.get(MOTECH_CVAR_G_RNGSEED)) != "0") {
        throw std::runtime_error("g_demoRecord needs g_rngSeed 0, since playback seeds with 1");
    }
    if (std::filesystem::exists(file)) {
        throw std::runtime_error(file.string() +
                                 " exists. Move it or set g_demoRecord to another number.");
    }
    std::filesystem::create_directories(file.parent_path());
    return [file](const std::string &bytes) {
        const bool written = sys::write_atomic(file, bytes);
        dfs_write_text(stderr, written ? "demo: recorded %s\n" : "demo: cannot write %s\n",
                       file.string().c_str());
    };
}
} // namespace

void declare(Engine &engine) {
    engine.declare(kPlayCvar, "0", demo_number);
    engine.declare(kRecordCvar, "0", demo_number);
}

/** Writes the recording in progress when the run returns. */
Session::~Session() {
    finish_recording();
}

void install(const Engine &engine, const std::filesystem::path &user_root,
             std::optional<ModPack> mod) {
    const uint32_t play = number(engine, kPlayCvar);
    const uint32_t record = number(engine, kRecordCvar);
    const auto user_dir = user_root / "demos";
    const std::string stem = std::string_view(game_version()) == "eu" ? "paldemo" : "demo";
    const auto library = std::make_shared<const DemoLibrary>(stem, user_dir, std::move(mod));
    const bool plays = play != 0 || !library->found().empty();
    if (!plays && record == 0) {
        return;
    }
    if (stepped_by_ring(engine)) {
        if (play != 0 || record != 0) {
            throw std::runtime_error("Demo cvars need sim_tier 0 and net_mode 0");
        }
        dfs_write_text(stderr, "demo: a match plays the disc demos only\n");
        return;
    }
    if (play > DemoLibrary::kDiscDemos && !std::ranges::binary_search(library->found(), play)) {
        throw std::runtime_error("g_demoPlay names no file in a demos folder: " +
                                 library->file_name(play));
    }
    GameDemoHooks hooks;
    if (plays) {
        hooks.load = [library](uint32_t n) { return library->read(n); };
        hooks.cycle = library->cycle();
        hooks.play_first = play;
    }
    if (record != 0) {
        hooks.recorded = recorder(engine, user_dir / library->file_name(record));
        // A quit from the window leaves through exit, which runs no destructor of the boot.
        if (std::atexit(finish_recording) != 0) {
            throw std::runtime_error("Cannot keep a recording through a quit");
        }
    }
    if (!game_set_demo_hooks(hooks)) {
        throw std::runtime_error("This edition takes no demo hooks");
    }
}
} // namespace dfs::demos
