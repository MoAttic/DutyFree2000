// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_recomp.h"
#include "fakes/scratch_folder.h"
#include <cassert>
#include <filesystem>
#include <map>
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

    // Test that every patched file is edited once and reused as it is.
    {
        fs::path repo = tmp / "ps2recomp";
        std::map<std::string, std::string> pinned;
        std::map<std::string, std::string> patched;
        for (const df::RecompPatch &patch : df::kPs2RecompPatches) {
            std::string &before = pinned[patch.source];
            std::string &after = patched[patch.source];
            for (const df::RecompEdit &edit : patch.edits) {
                before += std::string(edit.from) + "\n";
                after += std::string(edit.to) + "\n";
            }
            fs::create_directories((repo / patch.source).parent_path());
            write_file(repo / patch.source, before);
        }
        df::GitRunner mock_git = [&](const fs::path &, const std::vector<std::string> &args) {
            if (args.front() == "rev-parse") {
                return std::string(df::kPs2RecompRef);
            }
            return pinned.at(args.back().substr(std::string_view("HEAD:").size()));
        };
        for (int i = 0; i < 2; ++i) {
            df::prepare_recomp(repo, "unused", mock_git);
            for (const auto &[source, text] : patched) {
                assert(read_file(repo / source) == text);
            }
        }

        // A local edit of the last file, a wrong revision or a changed text stop before any write.
        const std::string first = df::kPs2RecompPatches[0].source;
        const std::string last = df::kPs2RecompPatches[1].source;
        write_file(repo / first, pinned.at(first));
        write_file(repo / last, std::string_view("local edit"));
        auto refuses = [&](const df::GitRunner &git, std::string_view why) {
            try {
                df::prepare_recomp(repo, "unused", git);
            } catch (const std::exception &e) {
                return std::string_view(e.what()).find(why) != std::string_view::npos &&
                       read_file(repo / first) == pinned.at(first);
            }
            return false;
        };
        assert(refuses(mock_git, "Unexpected edits"));
        assert(read_file(repo / last) == "local edit");
        assert(refuses([](const fs::path &,
                          const std::vector<std::string> &) { return std::string("other"); },
                       "Wrong PS2Recomp revision"));
        assert(refuses(
            [&](const fs::path &root, const std::vector<std::string> &args) {
                return args.back() == "HEAD:" + last ? std::string("changed")
                                                     : mock_git(root, args);
            },
            "patched text changed"));
    }

    return 0;
}
