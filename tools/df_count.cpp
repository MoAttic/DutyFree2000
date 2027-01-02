// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_count.h"
#include "df_recomp.h"
#include <algorithm>
#include <cstdio>
#include <map>
#include <sstream>
#include <stdexcept>

namespace df {
namespace {

constexpr uint8_t kFunctionSymbol = 2;
constexpr size_t kUnitColumns = 5;
constexpr size_t kUnitName = 1, kUnitStart = 2, kUnitEnd = 3, kUnitSide = 4;
constexpr size_t kManifestColumns = 6;
constexpr size_t kManifestAddress = 2;
constexpr int kHex = 16;
constexpr size_t kAddressLetters = 11;

/** The fields of every line that is no comment, no blank and not the header. */
std::vector<std::vector<std::string>> rows_of(std::string_view text, size_t columns,
                                              std::string_view header) {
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
        auto fields = split_tab_fields(line);
        if (fields[0] == header) {
            continue;
        }
        if (fields.size() < columns) {
            throw std::runtime_error("short row: " + line);
        }
        rows.push_back(std::move(fields));
    }
    return rows;
}

/** The address that a hexadecimal field names. */
uint32_t address_of(const std::string &text) {
    return static_cast<uint32_t>(std::stoul(text, nullptr, kHex));
}

/** The function symbol at each start address. */
using Starts = std::map<uint32_t, const ElfSymbol *>;
/** The manifest status of each listed address. */
using Listed = std::map<uint32_t, std::string>;

/** Adds the functions inside the unit of the row. Returns how many the manifest lists. */
size_t add_unit_functions(const std::vector<std::string> &row, const Starts &starts,
                          const Listed &listed, std::vector<UnitFunction> &found) {
    size_t matched = 0;
    const uint32_t end = address_of(row[kUnitEnd]);
    for (auto at = starts.lower_bound(address_of(row[kUnitStart]));
         at != starts.end() && at->first < end; ++at) {
        const auto status = listed.find(at->first);
        matched += status != listed.end();
        found.push_back({at->first, at->second->size, at->second->name, row[kUnitName],
                         status == listed.end() ? std::string() : status->second});
    }
    return matched;
}

} // namespace

std::vector<UnitFunction> unit_functions(const std::vector<ElfSymbol> &symbols,
                                         std::string_view units, std::string_view manifest) {
    // Several symbols may stand on one address. The first name stays.
    Starts starts;
    for (const auto &symbol : symbols) {
        if (symbol.type == kFunctionSymbol && !symbol.name.empty()) {
            starts.try_emplace(symbol.value, &symbol);
        }
    }
    Listed listed;
    for (const auto &row : rows_of(manifest, kManifestColumns, "symbol")) {
        listed.emplace(address_of(row[kManifestAddress]), row.back());
    }
    std::vector<UnitFunction> found;
    size_t matched = 0;
    for (const auto &row : rows_of(units, kUnitColumns, "order")) {
        if (row[kUnitSide] != "game" || row[kUnitStart].empty() || row[kUnitEnd].empty()) {
            continue;
        }
        matched += add_unit_functions(row, starts, listed, found);
    }
    if (found.empty()) {
        throw std::runtime_error("the program has no function symbol in a game unit");
    }
    if (matched != listed.size()) {
        throw std::runtime_error(std::to_string(listed.size() - matched) +
                                 " manifest rows start no function. Is this the us-2.0 program?");
    }
    return found;
}

std::vector<UnitCount> count_units(const std::vector<UnitFunction> &functions) {
    std::vector<UnitCount> counts;
    for (const auto &function : functions) {
        if (counts.empty() || counts.back().unit != function.unit) {
            counts.push_back({function.unit});
        }
        UnitCount &count = counts.back();
        ++count.functions;
        count.bytes += function.size;
        if (function.status == "promoted") {
            ++count.promoted;
            count.promoted_bytes += function.size;
        } else if (function.status == "host") {
            ++count.host;
        } else if (function.status == "mapped") {
            ++count.mapped;
        } else {
            ++count.unlisted;
        }
    }
    return counts;
}

std::string count_report(const std::vector<UnitCount> &counts) {
    std::ostringstream out;
    out << "unit\tfunctions\tpromoted\thost\tmapped\tunlisted\tbytes\tpromoted_bytes\n";
    const auto line = [&out](const UnitCount &c) {
        out << c.unit << '\t' << c.functions << '\t' << c.promoted << '\t' << c.host << '\t'
            << c.mapped << '\t' << c.unlisted << '\t' << c.bytes << '\t' << c.promoted_bytes
            << '\n';
    };
    UnitCount total{"TOTAL"};
    for (const auto &c : counts) {
        line(c);
        total.functions += c.functions;
        total.promoted += c.promoted;
        total.host += c.host;
        total.mapped += c.mapped;
        total.unlisted += c.unlisted;
        total.bytes += c.bytes;
        total.promoted_bytes += c.promoted_bytes;
    }
    line(total);
    return out.str();
}

std::string oracle_list(const std::vector<UnitFunction> &functions, std::string_view unit) {
    std::string out;
    for (const auto &function : functions) {
        if (function.unit != unit) {
            continue;
        }
        char address[kAddressLetters];
        std::snprintf(address, sizeof address, "0x%08x", function.address);
        out += std::string(address) + '\t' + function.name + '\n';
    }
    if (out.empty()) {
        throw std::runtime_error("no function in unit " + std::string(unit));
    }
    return out;
}

} // namespace df
