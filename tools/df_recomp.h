// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "df_elf.h"
#include "df_versions.h"
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace df {

inline constexpr const char *kPs2RecompRef = "a25c97a4284aab547cbf6f50758238c8cf4ac827";
inline constexpr const char *kPs2RecompSource = "ps2xRecomp/src/lib/ps2_recompiler.cpp";

struct ProcessResult {
    int exit_code = 0;
    std::string stdout_data;
    std::string stderr_data;
};

ProcessResult run_process(const std::vector<std::string> &args,
                          const std::optional<std::filesystem::path> &cwd = std::nullopt,
                          bool inherit_stdio = false);

std::tuple<size_t, size_t, size_t> generate_config_from_symbols(const std::vector<ElfSymbol> &symbols,
                                                                const std::string &elf_path,
                                                                const std::string &outdir,
                                                                const std::filesystem::path &toml_path);
std::tuple<size_t, size_t, size_t> generate_config(const std::filesystem::path &elf_path,
                                                   const std::filesystem::path &outdir,
                                                   const std::filesystem::path &toml_path);

size_t extract_syscalls(const std::filesystem::path &elf_path,
                        const std::filesystem::path &out_path,
                        const std::optional<std::filesystem::path> &units_path = std::nullopt);

using GitRunner = std::function<std::string(const std::filesystem::path &, const std::vector<std::string> &)>;
void prepare_recomp(const std::filesystem::path &root,
                    const std::string &repo,
                    const GitRunner &git_runner = nullptr);

std::pair<std::string, nlohmann::ordered_json> verify_and_write_program(
    const std::vector<uint8_t> &data,
    const std::filesystem::path &out_dir,
    const std::optional<std::string> &want_version,
    const std::vector<VersionInfo> &versions,
    const std::optional<std::vector<IsoFile>> &disc_files = std::nullopt);

void run_setup(const std::filesystem::path &input_path,
               const std::filesystem::path &out_dir,
               const std::optional<std::string> &want_version,
               const std::optional<std::filesystem::path> &disc_out,
               const std::filesystem::path &data_dir);

int run_full_build(const std::filesystem::path &repo_root,
                   const std::filesystem::path &disc_or_elf,
                   const std::filesystem::path &work_dir,
                   const std::optional<std::string> &want_version);

} // namespace df
