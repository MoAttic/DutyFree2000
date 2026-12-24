// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_recomp.h"
#include "fakes/scratch_folder.h"
#include <cassert>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;
using dfs::test::read_file;
using dfs::test::write_file;

int main() {
    const dfs::test::ScratchFolder scratch("df-recomp");
    const fs::path &tmp = scratch.path();

    // Test explicit SIF selector generation.
    {
        fs::path cfg = tmp / "gen.toml";
        struct Case {
            std::vector<std::string> names;
            std::vector<std::string> expected;
        };
        std::vector<Case> cases = {
            {{"memcpy", "sceSifLoadModuleBuffer"}, {}},
            {{"sceSifCallRpc", "memcpy", "sceSifInitRpc", "sceSifCallRpc"},
             {"sceSifInitRpc", "sceSifCallRpc"}},
        };
        for (const auto &tc : cases) {
            std::vector<df::ElfSymbol> syms;
            for (const auto &n : tc.names) {
                df::ElfSymbol s;
                s.name = n;
                s.type = 2;
                syms.push_back(s);
            }
            df::ElfSymbol non_fn;
            non_fn.name = "sceSifInitCmd";
            non_fn.type = 1;
            syms.push_back(non_fn);

            auto [total, over, rec] = df::generate_config_from_symbols(syms, "input", "gen", cfg);
            size_t unique = (tc.names.size() == 2) ? 2 : 3;
            assert(total == unique && over == tc.expected.size() &&
                   rec == unique - tc.expected.size());
            std::string body = read_file(cfg);
            std::string want = "stubs = [";
            for (size_t i = 0; i < tc.expected.size(); ++i) {
                if (i)
                    want += ", ";
                want += "\"" + tc.expected[i] + "\"";
            }
            want += "]";
            assert(body.find(want) != std::string::npos);
            assert(body.find("\nrecompile") == std::string::npos);
        }
    }

    // Test PS2Recomp fallback patch and safe reuse.
    {
        fs::path repo = tmp / "ps2recomp";
        fs::path src = repo / df::kPs2RecompSource;
        fs::create_directories(src.parent_path());
        const std::string exp = "if (selected) return true;\n";
        const std::string fallback = "return ps2_runtime_calls::isStubName(function.name);";
        const std::string original = exp + fallback;
        write_file(src, original);
        std::vector<std::string> responses = {
            df::kPs2RecompRef, original, df::kPs2RecompRef, original, df::kPs2RecompRef, original};
        size_t idx = 0;
        df::GitRunner mock_git = [&](const fs::path &, const std::vector<std::string> &) {
            assert(idx < responses.size());
            return responses[idx++];
        };
        for (int i = 0; i < 2; ++i) {
            df::prepare_recomp(repo, "unused", mock_git);
            assert(read_file(src) == exp + "return false;");
        }
        write_file(src, std::string_view("local edit"));
        bool threw = false;
        try {
            df::prepare_recomp(repo, "unused", mock_git);
        } catch (const std::exception &e) {
            threw = true;
            assert(std::string(e.what()).find("Unexpected edits") != std::string::npos);
        }
        assert(threw);
        assert(read_file(src) == "local edit");
    }

    // Test wrong revision or changed selector stops before writing.
    {
        fs::path repo = tmp / "ps2recomp";
        std::vector<std::string> responses = {"other", df::kPs2RecompRef, "changed"};
        size_t idx = 0;
        df::GitRunner mock_git = [&](const fs::path &, const std::vector<std::string> &) {
            assert(idx < responses.size());
            return responses[idx++];
        };
        for (const char *err : {"Wrong PS2Recomp revision", "stub selector changed"}) {
            bool threw = false;
            try {
                df::prepare_recomp(repo, "unused", mock_git);
            } catch (const std::exception &e) {
                threw = true;
                assert(std::string(e.what()).find(err) != std::string::npos);
            }
            assert(threw);
        }
    }

    return 0;
}
