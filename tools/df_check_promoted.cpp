// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_check_promoted.h"
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace df {

namespace {

constexpr size_t kUnitMinColumns = 5;
constexpr size_t kUnitNameColumn = 1;
constexpr size_t kUnitStartColumn = 2;
constexpr size_t kUnitEndColumn = 3;
constexpr size_t kUnitKindColumn = 4;
constexpr size_t kFirstVersionColumn = 2;
constexpr int kHexBase = 16;

constexpr size_t kAddressChars = 10;
constexpr size_t kAddressDigitsStart = 2;
constexpr uint32_t kNibbleBits = 4;
constexpr uint32_t kHexLetterBase = 10;
constexpr uint32_t kInstructionAlign = 4;
constexpr uint32_t kMaxAddress = 33554432;

constexpr const char *kStatusMapped = "mapped";
constexpr const char *kStatusPromoted = "promoted";
/** A native routine that stays with promotion off, since the guest code needs what only a disc
 *  has. */
constexpr const char *kStatusHost = "host";
constexpr const char *kRangeVersion = "us-2.0";

/** One checked manifest row: the symbol, its address text per version and its status. */
struct Entry {
    std::string name;
    std::vector<std::string> addrs;
    std::string status;
};

/** The address range of one game unit. */
struct UnitRange {
    uint32_t start;
    uint32_t end;
};

/** Splits a line at its tab characters, keeping empty fields. */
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

/** Reads a tab separated text into rows and skips the blank lines and the comment lines. */
std::vector<std::vector<std::string>> read_tsv(std::string_view text) {
    std::istringstream in{std::string(text)};
    std::vector<std::vector<std::string>> rows;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty() || line[0] == '#') {
            continue;
        }
        rows.push_back(split_tabs(line));
    }
    return rows;
}

/** True when the character may sit in a C identifier, and a digit only after the first place. */
bool is_identifier_char(char c, bool allow_digit) {
    unsigned char u = static_cast<unsigned char>(c);
    const bool digit = allow_digit && std::isdigit(u);
    return u == '_' || std::isalpha(u) || digit;
}

/** True when the text is a C identifier. */
bool valid_symbol_name(const std::string &s) {
    if (s.empty() || !is_identifier_char(s[0], false)) {
        return false;
    }
    for (size_t i = 1; i < s.size(); ++i) {
        if (!is_identifier_char(s[i], true)) {
            return false;
        }
    }
    return true;
}

/** Reads one hex digit. Returns false when the character is not one. */
bool hex_nibble(char c, uint32_t &nib) {
    if (c >= '0' && c <= '9') {
        nib = static_cast<uint32_t>(c - '0');
    } else if (c >= 'a' && c <= 'f') {
        nib = kHexLetterBase + static_cast<uint32_t>(c - 'a');
    } else if (c >= 'A' && c <= 'F') {
        nib = kHexLetterBase + static_cast<uint32_t>(c - 'A');
    } else {
        return false;
    }
    return true;
}

/** Reads an address written as 0x and eight hex digits. Returns false when it is not one. */
bool parse_hex_addr(const std::string &raw, uint32_t &out) {
    if (raw.size() != kAddressChars || raw[0] != '0' || raw[1] != 'x') {
        return false;
    }
    uint32_t val = 0;
    for (size_t i = kAddressDigitsStart; i < raw.size(); ++i) {
        uint32_t nib = 0;
        if (!hex_nibble(raw[i], nib)) {
            return false;
        }
        val = (val << kNibbleBits) | nib;
    }
    out = val;
    return true;
}

/** The version ids of the versions registry in file order. */
std::vector<std::string> load_version_ids(std::string_view registry) {
    nlohmann::ordered_json vjson = nlohmann::ordered_json::parse(registry);
    std::vector<std::string> versions;
    for (auto it = vjson.at("versions").begin(); it != vjson.at("versions").end(); ++it) {
        versions.push_back(it.key());
    }
    return versions;
}

/** The address range of every game unit of the units file by unit name. */
std::map<std::string, UnitRange> load_game_ranges(std::string_view units) {
    auto unit_rows = read_tsv(units);
    std::map<std::string, UnitRange> ranges;
    for (size_t i = 1; i < unit_rows.size(); ++i) {
        const auto &r = unit_rows[i];
        const bool game_row = r.size() >= kUnitMinColumns && r[kUnitKindColumn] == "game";
        if (game_row && !r[kUnitStartColumn].empty() && !r[kUnitEndColumn].empty()) {
            uint32_t start =
                static_cast<uint32_t>(std::stoul(r[kUnitStartColumn], nullptr, kHexBase));
            uint32_t end = static_cast<uint32_t>(std::stoul(r[kUnitEndColumn], nullptr, kHexBase));
            ranges[r[kUnitNameColumn]] = UnitRange{start, end};
        }
    }
    return ranges;
}

/** Throws unless the manifest starts with the header of the symbol, unit, versions and status. */
void check_header(const std::vector<std::vector<std::string>> &manifest_rows,
                  const std::vector<std::string> &versions) {
    std::vector<std::string> expected_header;
    expected_header.push_back("symbol");
    expected_header.push_back("unit");
    for (const auto &v : versions) {
        expected_header.push_back(v);
    }
    expected_header.push_back("status");
    if (!manifest_rows.empty() && manifest_rows[0] == expected_header) {
        return;
    }
    std::ostringstream os;
    os << "expected header ";
    for (size_t i = 0; i < expected_header.size(); ++i) {
        if (i) {
            os << '\t';
        }
        os << expected_header[i];
    }
    throw std::runtime_error(os.str());
}

/** Checks the rows of the manifest against the registry and keeps what it has seen so far. */
class RowChecker {
  public:
    /** Starts a check over the versions and the game unit ranges. */
    RowChecker(const std::vector<std::string> &versions,
               const std::map<std::string, UnitRange> &ranges)
        : versions_(versions), ranges_(ranges), seen_(versions.size()) {}

    /** Validates one manifest row and returns its entry. Throws on the first defect. */
    Entry check(const std::vector<std::string> &row) {
        if (row.size() != versions_.size() + kFirstVersionColumn + 1) {
            throw std::runtime_error("unexpected field count");
        }
        const std::string &symbol = row[0];
        const std::string &status = row.back();
        if (!valid_symbol_name(symbol)) {
            throw std::runtime_error("invalid symbol " + symbol);
        }
        if (!seen_symbols_.insert(symbol).second) {
            throw std::runtime_error("duplicate symbol " + symbol);
        }
        auto uit = ranges_.find(row[1]);
        if (uit == ranges_.end()) {
            throw std::runtime_error("invalid game unit " + row[1]);
        }
        if (status != kStatusMapped && status != kStatusPromoted && status != kStatusHost) {
            throw std::runtime_error(symbol + ": invalid status " + status);
        }
        std::vector<std::string> addrs;
        addrs.reserve(versions_.size());
        for (size_t vi = 0; vi < versions_.size(); ++vi) {
            const std::string &raw = row[kFirstVersionColumn + vi];
            check_address(symbol, vi, raw, uit->second);
            addrs.push_back(raw);
        }
        return Entry{symbol, std::move(addrs), status};
    }

  private:
    /** Validates the address of a symbol in one version and records it as seen. */
    void check_address(const std::string &symbol, size_t vi, const std::string &raw,
                       const UnitRange &range) {
        uint32_t addr = 0;
        if (!parse_hex_addr(raw, addr)) {
            throw std::runtime_error(symbol + ": invalid address " + raw);
        }
        if (addr % kInstructionAlign != 0) {
            throw std::runtime_error(symbol + ": unaligned address " + raw);
        }
        const bool outside = addr < range.start || addr >= range.end;
        const bool out_of_range = versions_[vi] == kRangeVersion && outside;
        if (addr == 0 || addr >= kMaxAddress || out_of_range) {
            throw std::runtime_error(symbol + ": address out of range for " + versions_[vi]);
        }
        if (!seen_[vi].insert(addr).second) {
            throw std::runtime_error(symbol + ": duplicate address for " + versions_[vi]);
        }
    }

    const std::vector<std::string> &versions_;
    const std::map<std::string, UnitRange> &ranges_;
    std::vector<std::set<uint32_t>> seen_;
    std::set<std::string> seen_symbols_;
};

/** Writes the versions list and the symbol table of the checked entries as source text. */
std::string symbol_source(const std::vector<std::string> &versions,
                          const std::vector<Entry> &entries) {
    std::ostringstream out;
    out << "constexpr std::string_view versions[] = {";
    for (size_t i = 0; i < versions.size(); ++i) {
        if (i) {
            out << ", ";
        }
        out << nlohmann::json(versions[i]).dump();
    }
    out << "};\n";
    out << "struct Symbol { std::string_view name; uint32_t address[std::size(versions)]; "
           "game_native_fn handler; bool host; };\n";
    out << "constexpr std::array<Symbol, " << entries.size() << "> symbols = {{\n";
    for (const auto &e : entries) {
        out << "    {\"" << e.name << "\", {";
        for (size_t i = 0; i < e.addrs.size(); ++i) {
            if (i) {
                out << ", ";
            }
            out << e.addrs[i];
        }
        out << "}, "
            << (e.status == kStatusMapped ? "nullptr" : "invoke<&Call::" + e.name + ">") << ", "
            << (e.status == kStatusHost ? "true" : "false") << "},\n";
    }
    out << "}};\n";
    return out.str();
}

} // namespace

PromotedTable check_promoted(const PromotedSources &sources) {
    std::vector<std::string> versions = load_version_ids(sources.versions);
    auto ranges = load_game_ranges(sources.units);
    auto manifest_rows = read_tsv(sources.manifest);
    check_header(manifest_rows, versions);

    RowChecker checker(versions, ranges);
    std::vector<Entry> entries;
    for (size_t ri = 1; ri < manifest_rows.size(); ++ri) {
        entries.push_back(checker.check(manifest_rows[ri]));
    }
    return PromotedTable{entries.size(), versions.size(), symbol_source(versions, entries)};
}

} // namespace df

#ifdef DF_CHECK_PROMOTED_MAIN
namespace {
/** The text of a file. Throws when it cannot be opened. */
std::string load_text(const fs::path &path) {
    std::ifstream in(path);
    if (!in) {
        throw std::runtime_error("cannot open " + path.string());
    }
    std::string text;
    std::getline(in, text, '\0');
    return text;
}

/** Checks the manifest of the files and writes the symbol table when a path asks for it. */
df::PromotedTable check_files(const fs::path &manifest, const fs::path &data_dir,
                              const std::optional<fs::path> &emit) {
    const std::string rows = load_text(manifest);
    const std::string versions = load_text(data_dir / "versions.json");
    const std::string units = load_text(data_dir / "units.tsv");
    auto table = df::check_promoted({rows, versions, units});
    if (emit) {
        std::ofstream out(*emit);
        if (!(out << table.source)) {
            throw std::runtime_error("cannot write " + emit->string());
        }
    }
    return table;
}
} // namespace

/** Checks the promoted manifest and writes the symbol table when asked. Exits 1 on a defect. */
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
    if (manifest.empty()) {
        manifest = data_dir / "promoted.tsv";
    }
    try {
        const auto summary = check_files(manifest, data_dir, emit);
        std::cout << "check_promoted: " << summary.symbol_count << " symbols across "
                  << summary.version_count << " versions\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << manifest.string() << ": " << e.what() << "\n";
        return 1;
    }
}
#endif
