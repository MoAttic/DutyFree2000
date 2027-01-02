// SPDX-License-Identifier: GPL-3.0-or-later
// The cvars, the console and the settings file of the process, all on the one MoTech engine.
#include "com_engine.h"
#include "sys/sys_public.h"
#include <algorithm>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <utility>

namespace dfs {
namespace {
/** Seconds in one nanosecond. */
constexpr double kSecondsPerNs = 1e-9;
/** A console toggle source that no device sends. */
constexpr MoTechInputSource kNoConsoleKey{MOTECH_DEVICE_TOUCH, MOTECH_INPUT_BUTTON, UINT32_MAX};

/** Reads the host monotonic clock in seconds. */
double clock_seconds(void *) {
    return static_cast<double>(sys::monotonic_ns()) * kSecondsPerNs;
}

/** Creates the engine over a file table, or throws. */
MoTechEngine *create_engine(const MoTechFs *files) {
    MoTechEngineConfig config{};
    config.table = MOTECH_TABLE_HEADER(MoTechEngineConfig);
    config.clock = clock_seconds;
    // The table resolves names against the user folder itself, so the engine gets no folder here.
    config.fs = files;
    MoTechEngine *engine = motech_engine_create(&config);
    if (engine == nullptr) {
        throw std::runtime_error("Cannot create the engine");
    }
    // MoTech starts with the backtick, which stays off until a key and a renderer are there.
    motech_console_set_toggle_source(motech_engine_console(engine), kNoConsoleKey);
    return engine;
}
} // namespace

Engine::Engine(std::filesystem::path config_dir)
    : files_(std::move(config_dir)), engine_(create_engine(files_.table())) {}

Engine::~Engine() {
    motech_engine_destroy(engine_);
}

void Engine::bind_console_key(std::optional<MoTechInputSource> key) {
    console_key_ = key;
    apply_console_key();
}

void Engine::register_console_renderer() {
    console_drawn_ = true;
    apply_console_key();
}

/** Gives the console its toggle. A console that no key can close is closed here. */
void Engine::apply_console_key() {
    MoTechConsole *console = motech_engine_console(engine_);
    const bool on = console_drawn_ && console_key_.has_value();
    motech_console_set_toggle_source(console, on ? *console_key_ : kNoConsoleKey);
    if (!on) {
        motech_console_set_open(console, false);
    }
}

/** Asks the rule of a declared cvar and remembers a refusal, which the console only prints. */
bool Engine::validate(void *user, const char *value) {
    const auto &cvar = *static_cast<const Declared *>(user);
    const bool accepted = cvar.accepts(value);
    cvar.engine->refused_ = cvar.engine->refused_ || !accepted;
    return accepted;
}

void Engine::declare(const std::string &name, const std::string &initial, Accepts accepts,
                     Reader reader) {
    if (std::any_of(declared_.begin(), declared_.end(),
                    [&](const Declared &known) { return known.name == name; })) {
        return;
    }
    auto &cvar = declared_.emplace_back(Declared{this, name, std::move(accepts)});
    MoTechCvarRegistry *cvars = motech_engine_cvars(engine_);
    const uint32_t flags = reader == Reader::Tick
                               ? uint32_t{MOTECH_CVAR_ARCHIVE} | uint32_t{MOTECH_CVAR_SIMULATION}
                               : uint32_t{MOTECH_CVAR_ARCHIVE};
    if (motech_cvar_register(cvars, name.c_str(), initial.c_str(), flags) == nullptr ||
        motech_cvar_set_validator(cvars, name.c_str(), validate, &cvar) != MOTECH_OK) {
        throw std::logic_error("Cannot declare the setting " + name);
    }
}

bool Engine::set(const std::string &name, const std::string &value) {
    return motech_cvar_set(motech_engine_cvars(engine_), name.c_str(), value.c_str()) == MOTECH_OK;
}

const char *Engine::get(const std::string &name) const {
    const MoTechCvar *cvar = motech_cvar_find(motech_engine_cvars(engine_), name.c_str());
    if (cvar == nullptr) {
        throw std::logic_error("Unknown setting " + name);
    }
    return cvar->string;
}

bool Engine::exec(const std::string &text) {
    refused_ = false;
    return motech_console_exec(motech_engine_console(engine_), text.c_str()) == MOTECH_OK &&
           !refused_;
}

ConfigLoad Engine::load() {
    char *text = nullptr;
    const int status = motech_config_read_file(motech_engine_config(engine_), config_name, &text);
    if (status == MOTECH_ERR_NOT_FOUND) {
        return ConfigLoad::Missing;
    }
    if (status != MOTECH_OK) {
        return ConfigLoad::Unreadable;
    }
    const std::unique_ptr<char, decltype(&std::free)> owned(text, std::free);
    return exec(text) ? ConfigLoad::Ok : ConfigLoad::Invalid;
}

bool Engine::save() {
    return motech_config_save(motech_engine_config(engine_), config_name) == MOTECH_OK;
}

void Engine::add_plugin(MoTechPluginKind kind, const char *name, const void *api, uint32_t size) {
    MoTechPluginInfo plugin{};
    plugin.table = MOTECH_TABLE_HEADER(MoTechPluginInfo);
    plugin.kind = kind;
    plugin.api_size = size;
    plugin.name = name;
    plugin.api = api;
    if (const int status = motech_engine_register_plugin(engine_, &plugin); status != MOTECH_OK) {
        throw std::runtime_error(std::string("Cannot register ") + name + ": " +
                                 motech_status_name(status));
    }
}

void Engine::boot(const char *name, const MoTechGameModApi &game) {
    add_plugin(MOTECH_PLUGIN_GAMEMOD, name, game);
    if (motech_engine_boot(engine_) != MOTECH_OK) {
        throw std::runtime_error(std::string("Cannot boot the game: ") +
                                 motech_engine_contract_error(engine_));
    }
}

void Engine::pump_input() {
    if (const int status = motech_engine_pump_input(engine_); status < 0) {
        throw std::logic_error(std::string("Cannot read the input: ") + motech_status_name(status));
    }
}

bool Engine::step() {
    const int ran = motech_engine_advance(engine_, motech_engine_fixed_dt(engine_));
    if (ran < 0) {
        throw std::logic_error(std::string("Cannot step the engine: ") + motech_status_name(ran));
    }
    return ran > 0;
}

void Engine::set_tick_rate(MoTechTickRate rate) {
    if (motech_engine_set_tick_rate(engine_, rate) != MOTECH_OK) {
        throw std::logic_error("Cannot set the tick rate");
    }
}

void Engine::observe(MoTechCvarObserverFn heard, void *user) {
    if (motech_cvar_observe(motech_engine_cvars(engine_), nullptr, heard, user) != MOTECH_OK) {
        throw std::logic_error("Cannot observe the settings");
    }
}

void Engine::unobserve(MoTechCvarObserverFn heard, void *user) {
    (void)motech_cvar_unobserve(motech_engine_cvars(engine_), nullptr, heard, user);
}

void Engine::print(const std::string &line) {
    motech_console_print(motech_engine_console(engine_), line.c_str());
}
} // namespace dfs
