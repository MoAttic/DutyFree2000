// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace installer {

inline bool numeric(const std::string &part) {
    return part.find_first_not_of("0123456789") == std::string::npos;
}

// Core numbers followed by prerelease identifiers. Build metadata has no precedence.
inline std::vector<std::string> fields(const std::string &version) {
    static const std::regex pattern(
        R"((0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)(?:-([A-Za-z0-9-]+(?:\.[A-Za-z0-9-]+)*))?(?:\+[A-Za-z0-9-]+(?:\.[A-Za-z0-9-]+)*)?)");
    std::smatch match;
    if (!std::regex_match(version, match, pattern))
        return {};
    std::vector<std::string> parts{match[1].str(), match[2].str(), match[3].str()};
    std::istringstream pre(match[4].str());
    for (std::string part; std::getline(pre, part, '.');) {
        if (part.size() > 1 && part.front() == '0' && numeric(part))
            return {};
        parts.push_back(part);
    }
    return parts;
}

inline int compare(const std::string &left, const std::string &right) {
    auto a = fields(left), b = fields(right);
    if (a.empty() || b.empty())
        return 0;
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) {
        if (a[i] == b[i])
            continue;
        bool na = numeric(a[i]), nb = numeric(b[i]);
        if (na != nb)
            return na ? -1 : 1;
        if (na && a[i].size() != b[i].size())
            return a[i].size() < b[i].size() ? -1 : 1;
        return a[i] < b[i] ? -1 : 1;
    }
    if (a.size() == b.size())
        return 0;
    if (a.size() == 3 || b.size() == 3)
        return a.size() == 3 ? 1 : -1;
    return a.size() < b.size() ? -1 : 1;
}

struct Notice {
    std::string text;
    int order = 0;
};

inline std::string read_version(const std::filesystem::path &path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec))
        return {};
    char bytes[128];
    std::ifstream in(path, std::ios::binary);
    in.read(bytes, sizeof bytes);
    if (!in.eof())
        return {};
    std::string value(bytes, static_cast<size_t>(in.gcount()));
    if (value.ends_with('\n'))
        value.pop_back();
    if (value.ends_with('\r'))
        value.pop_back();
    static const std::regex nightly("nightly(-[0-9]{8})?");
    if (fields(value).empty() && !std::regex_match(value, nightly))
        return {};
    return value;
}

template <class Editions>
Notice detect(const std::filesystem::path &root, const Editions &editions, const char *binary,
              const std::string &incoming) {
    bool found = false;
    std::string best;
    for (const auto &edition : editions) {
        auto dir = root / edition.key;
        std::error_code ec;
        if (!std::filesystem::is_regular_file(dir / binary, ec) &&
            !std::filesystem::is_regular_file(dir / "version.json", ec))
            continue;
        found = true;
        auto value = read_version(dir / "version.txt");
        if (best.empty() || compare(value, best) > 0 ||
            (best.starts_with("nightly") && !fields(value).empty()))
            best = value;
    }
    if (!found)
        return {};
    auto label = [](const std::string &v) { return v.starts_with("nightly") ? v : "v" + v; };
    return {"Detected " + (best.empty() ? "unknown version" : label(best)) + ", installing " +
                label(incoming),
            compare(incoming, best)};
}

} // namespace installer
