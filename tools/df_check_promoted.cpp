// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_check_promoted.h"
#include <cctype>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace df {

namespace {

std::vector<std::string> split_tabs(const std::string &line) {
    std::vector<std::string> fields;
    size_t pos = 0;
    while (true) {
        size_t tab = line.find('\t', pos);
        if (tab == std::string::npos) {
            fields.push_back(line.substr(pos));
            break;
        }
        fields.push_back(line.substr(pos, tab - pos));
        pos = tab + 1;
    }
    return fields;
}

std::vector<std::vector<std::string>> read_tsv(const fs::path &path) {
    std::ifstream in(path);
    if (!in)
        throw std::runtime_error("cannot open " + path.string());
    std::vector<std::vector<std::string>> rows;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty() || line[0] == '#')
            continue;
        rows.push_back(split_tabs(line));
    }
    return rows;
}

bool valid_symbol_name(const std::string &s) {
    if (s.empty())
        return false;
    auto is_alpha_us = [](unsigned char c) { return std::isalpha(c) || c == '_'; };
    auto is_alnum_us = [](unsigned char c) { return std::isalnum(c) || c == '_'; };
    if (!is_alpha_us(static_cast<unsigned char>(s[0])))
        return false;
    for (size_t i = 1; i < s.size(); ++i) {
        if (!is_alnum_us(static_cast<unsigned char>(s[i])))
            return false;
    }
    return true;
}

bool parse_hex_addr(const std::string &raw, uint32_t &out) {
    if (raw.size() != 10 || raw[0] != '0' || raw[1] != 'x')
        return false;
    uint32_t val = 0;
    for (size_t i = 2; i < 10; ++i) {
        char c = raw[i];
        uint32_t nib = 0;
        if (c >= '0' && c <= '9')
            nib = static_cast<uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f')
            nib = static_cast<uint32_t>(10 + c - 'a');
        else if (c >= 'A' && c <= 'F')
            nib = static_cast<uint32_t>(10 + c - 'A');
        else
            return false;
        val = (val << 4) | nib;
    }
    out = val;
    return true;
}

} // namespace

PromotedSummary check_and_emit_promoted(const fs::path &manifest_path, const fs::path &data_dir,
                                        const std::optional<fs::path> &emit_path) {
    std::ifstream vstream(data_dir / "versions.json");
    if (!vstream)
        throw std::runtime_error("cannot open versions.json");
    nlohmann::ordered_json vjson = nlohmann::ordered_json::parse(vstream);
    std::vector<std::string> versions;
    for (auto it = vjson.at("versions").begin(); it != vjson.at("versions").end(); ++it) {
        versions.push_back(it.key());
    }

    auto unit_rows = read_tsv(data_dir / "units.tsv");
    std::map<std::string, std::pair<uint32_t, uint32_t>> ranges;
    for (size_t i = 1; i < unit_rows.size(); ++i) {
        const auto &r = unit_rows[i];
        if (r.size() >= 5 && r[4] == "game" && !r[2].empty() && !r[3].empty()) {
            uint32_t start = static_cast<uint32_t>(std::stoul(r[2], nullptr, 16));
            uint32_t end = static_cast<uint32_t>(std::stoul(r[3], nullptr, 16));
            ranges[r[1]] = {start, end};
        }
    }

    auto manifest_rows = read_tsv(manifest_path);
    std::vector<std::string> expected_header;
    expected_header.push_back("symbol");
    expected_header.push_back("unit");
    for (const auto &v : versions)
        expected_header.push_back(v);
    expected_header.push_back("status");
    if (manifest_rows.empty() || manifest_rows[0] != expected_header) {
        std::ostringstream os;
        os << "expected header ";
        for (size_t i = 0; i < expected_header.size(); ++i) {
            if (i)
                os << '\t';
            os << expected_header[i];
        }
        throw std::runtime_error(os.str());
    }

    std::vector<std::set<uint32_t>> seen(versions.size());
    std::set<std::string> seen_symbols;
    struct Entry {
        std::string name;
        std::vector<std::string> addrs;
        std::string status;
    };
    std::vector<Entry> entries;

    for (size_t ri = 1; ri < manifest_rows.size(); ++ri) {
        const auto &row = manifest_rows[ri];
        if (row.size() != expected_header.size())
            throw std::runtime_error("unexpected field count");
        const std::string &symbol = row[0];
        const std::string &unit = row[1];
        const std::string &status = row.back();

        if (!valid_symbol_name(symbol))
            throw std::runtime_error("invalid symbol " + symbol);
        if (!seen_symbols.insert(symbol).second)
            throw std::runtime_error("duplicate symbol " + symbol);
        auto uit = ranges.find(unit);
        if (uit == ranges.end())
            throw std::runtime_error("invalid game unit " + unit);
        if (status != "mapped" && status != "promoted")
            throw std::runtime_error(symbol + ": invalid status " + status);

        auto [start, end] = uit->second;
        std::vector<std::string> addrs;
        addrs.reserve(versions.size());
        for (size_t vi = 0; vi < versions.size(); ++vi) {
            const std::string &raw = row[2 + vi];
            uint32_t addr = 0;
            if (!parse_hex_addr(raw, addr))
                throw std::runtime_error(symbol + ": invalid address " + raw);
            if (addr % 4 != 0)
                throw std::runtime_error(symbol + ": unaligned address " + raw);
            if (addr == 0 || addr >= 32u * 1024u * 1024u ||
                (versions[vi] == "us-2.0" && (addr < start || addr >= end))) {
                throw std::runtime_error(symbol + ": address out of range for " + versions[vi]);
            }
            if (!seen[vi].insert(addr).second) {
                throw std::runtime_error(symbol + ": duplicate address for " + versions[vi]);
            }
            addrs.push_back(raw);
        }
        entries.push_back(Entry{symbol, std::move(addrs), status});
    }

    if (emit_path) {
        std::ofstream out(*emit_path);
        if (!out)
            throw std::runtime_error("cannot write " + emit_path->string());
        out << "constexpr std::string_view versions[] = {";
        for (size_t i = 0; i < versions.size(); ++i) {
            if (i)
                out << ", ";
            out << nlohmann::json(versions[i]).dump();
        }
        out << "};\n";
        out << "struct Symbol { std::string_view name; uint32_t address[std::size(versions)]; "
               "game_native_fn handler; };\n";
        out << "constexpr std::array<Symbol, " << entries.size() << "> symbols = {{\n";
        for (const auto &e : entries) {
            out << "    {\"" << e.name << "\", {";
            for (size_t i = 0; i < e.addrs.size(); ++i) {
                if (i)
                    out << ", ";
                out << e.addrs[i];
            }
            out << "}, " << (e.status == "promoted" ? ("invoke<&Call::" + e.name + ">") : "nullptr")
                << "},\n";
        }
        out << "}};\n";
    }
    return PromotedSummary{entries.size(), versions.size()};
}

} // namespace df

#ifdef DF_CHECK_PROMOTED_MAIN
int main(int argc, char **argv) {
    fs::path manifest;
    fs::path data_dir;
    std::optional<fs::path> emit;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--emit" && i + 1 < argc) {
            emit = argv[++i];
        } else if (arg == "--data-dir" && i + 1 < argc) {
            data_dir = argv[++i];
        } else if (manifest.empty()) {
            manifest = arg;
        } else {
            std::cerr << "usage: df_check_promoted [manifest] [--data-dir dir] [--emit out]\n";
            return 2;
        }
    }
    if (data_dir.empty()) {
        data_dir = manifest.empty() ? fs::path("data") : manifest.parent_path();
    }
    if (manifest.empty())
        manifest = data_dir / "promoted.tsv";
    try {
        auto summary = df::check_and_emit_promoted(manifest, data_dir, emit);
        std::cout << "check_promoted: " << summary.symbol_count << " symbols across "
                  << summary.version_count << " versions\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << manifest.string() << ": " << e.what() << "\n";
        return 1;
    }
}
#endif
