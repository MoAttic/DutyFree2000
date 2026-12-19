// SPDX-License-Identifier: GPL-3.0-or-later
#include <cassert>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace fs = std::filesystem;

int main(int argc, char **argv) {
    fs::path root = (argc > 1) ? fs::path(argv[1]) : fs::current_path();
    std::ifstream pf(root / "port.json");
    assert(pf.is_open());
    nlohmann::ordered_json port = nlohmann::ordered_json::parse(pf);
    assert(port.at("schema_version") == 3 && port.at("format") == 1);
    assert(port.at("name") == "dutyfree2000" && port.at("title") == "TimeSplitters");
    assert(port.at("license") == "GPL-3.0-or-later");
    assert(
        fs::is_regular_file(root / port.at("game").at("source").get<std::string>() / "g_public.h"));
    assert(port.at("boot").at("entry") == "GetGameAPI");
    assert(std::stoull(port.at("boot").at("rdram_bytes").get<std::string>(), nullptr, 0) ==
           32ULL * 1024 * 1024);

    const auto &install = port.at("install");
    assert(install.at("title") == port.at("title") && install.at("product") == "DutyFree2000");
    for (const char *k : {"game", "package", "user_dir"}) {
        assert(install.at(k) == port.at("name"));
    }
    std::string dumps = install.at("dumps").get<std::string>();
    size_t hash = dumps.find('#');
    assert(hash != std::string::npos);
    std::string path = dumps.substr(0, hash);
    std::string key = dumps.substr(hash + 1);

    std::ifstream vf(root / path);
    assert(vf.is_open());
    nlohmann::ordered_json vdoc = nlohmann::ordered_json::parse(vf);
    std::vector<std::string> reg_versions;
    for (auto it = vdoc.at(key).begin(); it != vdoc.at(key).end(); ++it) {
        reg_versions.push_back(it.key());
    }
    std::vector<std::string> game_versions =
        port.at("game").at("versions").get<std::vector<std::string>>();
    std::vector<std::string> expected = {"us-2.0", "us-1.1", "eu"};
    assert(game_versions == reg_versions);
    assert(game_versions == expected);
    return 0;
}
