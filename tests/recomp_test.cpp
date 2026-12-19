// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_recomp.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static std::string read_text(const fs::path &p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

int main() {
    fs::path tmp = fs::temp_directory_path() / "df-recomp-test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);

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
            std::string body = read_text(cfg);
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
        {
            std::ofstream out(src, std::ios::binary);
            out << original;
        }
        std::vector<std::string> responses = {
            df::kPs2RecompRef, original, df::kPs2RecompRef, original, df::kPs2RecompRef, original};
        size_t idx = 0;
        df::GitRunner mock_git = [&](const fs::path &, const std::vector<std::string> &) {
            assert(idx < responses.size());
            return responses[idx++];
        };
        for (int i = 0; i < 2; ++i) {
            df::prepare_recomp(repo, "unused", mock_git);
            assert(read_text(src) == exp + "return false;");
        }
        {
            std::ofstream out(src, std::ios::binary);
            out << "local edit";
        }
        bool threw = false;
        try {
            df::prepare_recomp(repo, "unused", mock_git);
        } catch (const std::exception &e) {
            threw = true;
            assert(std::string(e.what()).find("Unexpected edits") != std::string::npos);
        }
        assert(threw);
        assert(read_text(src) == "local edit");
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

    fs::remove_all(tmp);
    return 0;
}
