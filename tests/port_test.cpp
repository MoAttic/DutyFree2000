// SPDX-License-Identifier: GPL-3.0-or-later
// The port manifest against the versions registry. The build compiles both committed files into
// the test, so it opens nothing.
#include "committed_files.h"
#include "dfs_check.h"
#include "qcommon/com_pack.h"
#include <algorithm>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

int main() {
    test_begin();
    const auto port = nlohmann::ordered_json::parse(dfs::test::kPortJson);
    CHECK(port.at("schema_version") == 3 && port.at("format") == 1);
    CHECK(port.at("name") == "dutyfree2000" && port.at("title") == "TimeSplitters");
    CHECK(port.at("license") == "GPL-3.0-or-later");
    // The build lists every source folder that holds the public header of a game.
    const std::string source = port.at("game").at("source").get<std::string>() + ";";
    CHECK(std::string_view(dfs::test::kGameHeaderFolders).find(source) != std::string_view::npos);
    CHECK(port.at("boot").at("entry") == "GetGameAPI");
    CHECK(std::stoull(port.at("boot").at("rdram_bytes").get<std::string>(), nullptr, 0) ==
          32ULL * 1024 * 1024);

    const auto &install = port.at("install");
    CHECK(install.at("title") == port.at("title") && install.at("product") == "DutyFree2000");
    for (const char *key : {"game", "package", "user_dir"}) {
        CHECK(install.at(key) == port.at("name"));
    }
    const std::string dumps = install.at("dumps").get<std::string>();
    const size_t hash = dumps.find('#');
    CHECK(hash != std::string::npos);
    CHECK(dumps.substr(0, hash) == "data/versions.json");

    const auto registry = nlohmann::ordered_json::parse(dfs::test::kVersionsJson);
    std::vector<std::string> registered;
    for (const auto &[version, entry] : registry.at(dumps.substr(hash + 1)).items()) {
        registered.push_back(version);
        // The game takes the region from the edition that pack.json names.
        CHECK(dfs::pack_region(version) == entry.at("region").get<std::string>());
    }
    CHECK(dfs::pack_region("").empty() && dfs::pack_region("jp").empty());
    const auto versions = port.at("game").at("versions").get<std::vector<std::string>>();
    CHECK(versions == registered);
    CHECK((versions == std::vector<std::string>{"us-2.0", "us-1.1", "eu"}));
    return test_finish();
}
