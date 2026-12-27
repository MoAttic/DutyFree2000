// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "df_elf.h"
#include "df_versions.h"
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>
#ifndef _WIN32
#include <sys/types.h>
#endif

namespace df {

/** The pinned PS2Recomp commit that the setup builds. */
inline constexpr const char *kPs2RecompRef = "a25c97a4284aab547cbf6f50758238c8cf4ac827";
/** One text of a pinned PS2Recomp source file and the text the setup puts in its place. */
struct RecompEdit {
    std::string_view from;
    std::string_view to;
};

/** A pinned PS2Recomp source file and the edits the setup makes to it. */
struct RecompPatch {
    const char *source;
    std::span<const RecompEdit> edits;
};

/** Recompiles the functions that the upstream selector would stub out. */
inline constexpr RecompEdit kStubEdits[] = {
    {"return ps2_runtime_calls::isStubName(function.name);", "return false;"}};

/* The emitter writes each branch with the one PS2Runtime::GuestBranch argument of ps2_runtime.h.
 * The first edit is the format text of every taken branch, the other two are the return trace. */
inline constexpr RecompEdit kBranchEdits[] = {
    {"\"{}if (!runtime->dispatchGuestBranch(rdram, ctx, {}, 0x{:X}u, 0x{:X}u, "
     "PS2Runtime::GuestBranchKind::{}, \\\"{}\\\")) {{\\n\",",
     "\"{}if (!runtime->dispatchGuestBranch(rdram, ctx, {{{}, 0x{:X}u, 0x{:X}u, "
     "PS2Runtime::GuestBranchKind::{}, \\\"{}\\\"}})) {{\\n\","},
    {"\"(void)runtime->dispatchGuestBranch(rdram, ctx, \" << jumpTargetExpression",
     "\"(void)runtime->dispatchGuestBranch(rdram, ctx, {\" << jumpTargetExpression"},
    {"\"u, 0u, PS2Runtime::GuestBranchKind::Return, \\\"JR $ra\\\");\\n\";",
     "\"u, 0u, PS2Runtime::GuestBranchKind::Return, \\\"JR $ra\\\"});\\n\";"}};

/** Every change the setup makes to the pinned PS2Recomp source. */
inline constexpr RecompPatch kPs2RecompPatches[] = {
    {"ps2xRecomp/src/lib/ps2_recompiler.cpp", kStubEdits},
    {"ps2xRecomp/src/lib/control_flow_emitter.cpp", kBranchEdits}};

/** The exit code and the captured output of a finished child process. */
struct ProcessResult {
    int exit_code = 0;
    std::string stdout_data;
    std::string stderr_data;
};

/** Splits a line at its tab characters and keeps the empty fields. */
std::vector<std::string> split_tab_fields(const std::string &line);

/** Runs a child process and waits for it. Captures its output unless it inherits the console. */
ProcessResult collect_output(const std::vector<std::string> &args,
                             const std::optional<std::filesystem::path> &cwd = std::nullopt,
                             bool inherit_stdio = false);

#ifndef _WIN32
/** Reads both pipes of a started child until each one ends, closes them and waits for the child. */
ProcessResult drain_child(pid_t pid, int out_fd, int err_fd);
#endif

/** Writes the PS2Recomp config for a symbol list. Returns the symbol, stub and kept counts. */
std::tuple<size_t, size_t, size_t>
generate_config_from_symbols(const std::vector<ElfSymbol> &symbols, const std::string &elf_path,
                             const std::string &outdir, const std::filesystem::path &toml_path);
/** Reads an ELF file and writes its PS2Recomp config. Returns the symbol, stub and kept counts. */
std::tuple<size_t, size_t, size_t> generate_config(const std::filesystem::path &elf_path,
                                                   const std::filesystem::path &outdir,
                                                   const std::filesystem::path &toml_path);

/** Writes the syscall table of an ELF file as tab separated rows. Returns the row count. */
size_t extract_syscalls(const std::filesystem::path &elf_path,
                        const std::filesystem::path &out_path,
                        const std::optional<std::filesystem::path> &units_path = std::nullopt);

/** Runs git in a folder with the arguments and returns what it prints. */
using GitRunner =
    std::function<std::string(const std::filesystem::path &, const std::vector<std::string> &)>;
/** Fetches the pinned PS2Recomp source into the root and patches it. */
void prepare_recomp(const std::filesystem::path &root, const std::string &repo,
                    const GitRunner &git_runner = nullptr);

/** Checks the program against the registry and writes it with its metadata and disc file list. */
std::pair<std::string, nlohmann::ordered_json>
verify_and_write_program(const std::vector<uint8_t> &data, const std::filesystem::path &out_dir,
                         const std::optional<std::string> &want_version,
                         const std::vector<VersionInfo> &versions,
                         const std::optional<std::vector<IsoFile>> &disc_files = std::nullopt);

/** Finds the boot ELF in a disc or ELF input, verifies it and writes the setup files. */
void run_setup(const std::filesystem::path &input_path, const std::filesystem::path &out_dir,
               const std::optional<std::string> &want_version,
               const std::optional<std::filesystem::path> &disc_out,
               const std::filesystem::path &data_dir);

/** Builds the recompiled runtime from a disc or ELF and runs it. Returns the game exit code. */
int run_full_build(const std::filesystem::path &repo_root, const std::filesystem::path &disc_or_elf,
                   const std::filesystem::path &work_dir,
                   const std::optional<std::string> &want_version);

} // namespace df
