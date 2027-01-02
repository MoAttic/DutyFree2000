// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The one MoTech engine of the process: every setting is a cvar of it, every command runs on its
// console and the settings file is its config script.
#include "sys/sys_motech.h"
#include <deque>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>

namespace dfs {
/** The name of the settings file inside the user folder, a console script. */
inline constexpr const char *config_name = "config.cfg";

/** How a load of the settings file ended. */
enum class ConfigLoad { Ok, Missing, Unreadable, Invalid };

/** Owns the MoTech engine with its cvars, its console and its settings file. */
class Engine {
  public:
    /** Decides whether a cvar takes a value. */
    using Accepts = std::function<bool(const char *)>;

    /** Creates the engine. The settings file lives in the folder, which may not exist yet. */
    explicit Engine(std::filesystem::path config_dir);
    /** Shuts the game down and frees every cvar and command. */
    ~Engine();
    Engine(const Engine &) = delete;
    Engine &operator=(const Engine &) = delete;

    /** Who reads a cvar: the host alone, or a tick, whose saved state then holds it. */
    enum class Reader { Host, Tick };
    /** Registers a saved cvar with its first value and its rule. A second call changes nothing. A
     *  cvar that a tick reads changes at the top of a tick once the game runs. */
    void declare(const std::string &name, const std::string &initial, Accepts accepts,
                 Reader reader = Reader::Host);
    /** Sets a cvar. False leaves it alone, because its rule refuses the value. */
    [[nodiscard]] bool set(const std::string &name, const std::string &value);
    /** The value of a cvar. Throws for a name that nobody declared. */
    const char *get(const std::string &name) const;
    /** Runs console text. False when a command is unknown or a cvar refuses its value. */
    [[nodiscard]] bool exec(const std::string &text);
    /** Runs the settings file. */
    [[nodiscard]] ConfigLoad load();
    /** Writes every saved cvar and every key bind to the settings file. */
    [[nodiscard]] bool save();
    /** The cvars, for a part that registers its own and reads them at every use. */
    MoTechCvarRegistry *cvars() const {
        return motech_engine_cvars(engine_);
    }
    /** Registers the table of one plugin kind, which must outlive the engine. Call it before the
     *  boot. Throws when MoTech refuses it. */
    template <class Api> void add_plugin(MoTechPluginKind kind, const char *name, const Api &api) {
        add_plugin(kind, name, &api, sizeof(Api));
    }
    /** Boots the game module, which seeds every random sequence. Throws when MoTech refuses it. */
    void boot(const char *name, const MoTechGameModApi &game);
    /** Selects the key that opens and closes the console, or none. */
    void bind_console_key(std::optional<MoTechInputSource> key);
    /** Says that a renderer draws the console. Without one the console key stays off and goes to
     * the game, since a console that nobody sees would swallow every input. */
    void register_console_renderer();
    /** The console, for the view that edits and draws it. It lives as long as the engine. */
    MoTechConsole *console() const {
        return motech_engine_console(engine_);
    }
    /** True while the console is open. */
    bool console_open() const {
        return motech_console_is_open(console());
    }
    /** Hands every pending event of the Input plugin to the console binds, and the rest to the game
     *  at the top of the next tick. Call it between two ticks, since the engine drops what arrives
     *  inside one. Throws before the boot. */
    void pump_input();
    /** Runs one fixed tick of the game and then its draw hook. False while the console command
     *  pause holds the game, which then runs no tick. Throws before the boot. */
    [[nodiscard]] bool step();
    /** Sets the length of a tick. Throws for a rate that MoTech does not take. */
    void set_tick_rate(MoTechTickRate rate);
    /** Adds a function that hears every cvar change. */
    void observe(MoTechCvarObserverFn heard, void *user);
    /** Removes a function that observe added. */
    void unobserve(MoTechCvarObserverFn heard, void *user);
    /** Prints a line on the console. */
    void print(const std::string &line);

  private:
    /** One declared cvar with its rule. MoTech keeps a pointer to it, so it never moves. */
    struct Declared {
        Engine *engine;
        std::string name;
        Accepts accepts;
    };
    static bool validate(void *user, const char *value);
    void apply_console_key();
    void add_plugin(MoTechPluginKind kind, const char *name, const void *api, uint32_t size);

    sys::HostFs files_;
    MoTechEngine *engine_;
    std::deque<Declared> declared_;
    bool refused_ = false;
    std::optional<MoTechInputSource> console_key_;
    bool console_drawn_ = false;
};
} // namespace dfs
