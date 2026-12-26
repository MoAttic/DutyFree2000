// SPDX-License-Identifier: GPL-3.0-or-later
// The launch arguments. They become the console commands mod and boot, and a MoTech console runs
// them, so the command line follows the same rules as every other command.
#include "com_public.h"
#include "sys/sys_motech.h"
#include <memory>

namespace dfs {
namespace {
/** The most words of a boot command: its name, the program, the syscall names and the disc. */
constexpr int kBootWords = 4;

/** What the launch commands fill in. A command that is used wrongly clears valid. */
struct Parse {
    Launch launch;
    bool valid = true;
};

/** The command mod: selects one mod by name. */
void cmd_mod(MoTechConsole *, void *user, int argc, const char *const *argv) {
    auto &parse = *static_cast<Parse *>(user);
    const bool wrong_form = argc != 2 || !parse.launch.mod.empty();
    if (wrong_form || argv[1][0] == '-' || !valid_mod_name(argv[1])) {
        parse.valid = false;
        return;
    }
    parse.launch.mod = argv[1];
}

/** The command boot: names the program, then the syscall names, then the disc. */
void cmd_boot(MoTechConsole *, void *user, int argc, const char *const *argv) {
    auto &parse = *static_cast<Parse *>(user);
    if (argc < 2 || argc > kBootWords) {
        parse.valid = false;
        return;
    }
    std::string *const slots[] = {&parse.launch.elf, &parse.launch.names, &parse.launch.disc};
    for (int i = 1; i < argc; ++i) {
        *slots[i - 1] = argv[i];
    }
}

/** True for an argument that a quoted console word can hold. */
bool quotable(std::string_view text) {
    return !text.empty() && text.find_first_of("\"\r\n") == text.npos;
}

/** Turns the arguments into console text. Empty when one is unknown or cannot be quoted. */
std::string launch_script(std::span<char *const> args) {
    std::string mods;
    std::string boot = "boot";
    bool takes_mod = false;
    for (const char *arg : args) {
        const std::string_view text(arg != nullptr ? arg : "");
        if (!quotable(text)) {
            return {};
        }
        const std::string word = " \"" + std::string(text) + "\"";
        if (takes_mod) {
            mods += "mod" + word + "\n";
            takes_mod = false;
        } else if (text == "--mod") {
            takes_mod = true;
        } else if (text.starts_with("--")) {
            return {};
        } else {
            boot += word;
        }
    }
    return takes_mod ? std::string() : mods + boot;
}

using Cvars = std::unique_ptr<MoTechCvarRegistry, decltype(&motech_cvar_registry_destroy)>;
using Console = std::unique_ptr<MoTechConsole, decltype(&motech_console_destroy)>;
} // namespace

std::optional<Launch> parse_command(std::span<char *const> args) {
    const Cvars cvars(motech_cvar_registry_create(), motech_cvar_registry_destroy);
    const Console console(motech_console_create(cvars.get()), motech_console_destroy);
    Parse parse;
    if (motech_console_register(console.get(), "mod", cmd_mod, &parse, "mod <name>") != MOTECH_OK ||
        motech_console_register(console.get(), "boot", cmd_boot, &parse,
                                "boot <program> [names] [disc]") != MOTECH_OK) {
        throw std::runtime_error("Cannot create the launch console");
    }
    const auto script = launch_script(args);
    if (script.empty() || motech_console_exec(console.get(), script.c_str()) != MOTECH_OK ||
        !parse.valid) {
        return {};
    }
    return parse.launch;
}
} // namespace dfs
