// SPDX-License-Identifier: GPL-3.0-or-later
// The rules of the promoted manifest against a small registry held in memory. The build checks the
// committed manifest itself, since it generates the symbol table from it.
#include "df_check_promoted.h"
#include "dfs_check.h"
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

const std::string kVersions = R"({"versions":{"us-2.0":{},"us-1.1":{},"eu":{}}})";
const std::string kUnits = "id\tunit\tstart\tend\tkind\n"
                           "1\tboss/boss.c\t002000c0\t00201000\tgame\n"
                           "2\tgraphdev.c\t00300000\t00301000\tsdk\n"
                           "3\tboss/strings_e.c\t\t\tgame\n";
const std::string kHeader = "symbol\tunit\tus-2.0\tus-1.1\teu\tstatus\n";
const std::string kRow = "sample\tboss/boss.c\t0x002000c0\t0x002000c4\t0x002000c8\tmapped\n";
const std::string kSecond = "other\tboss/boss.c\t0x002000d0\t0x002000d4\t0x002000d8\tpromoted\n";

std::string replace_first(std::string text, const std::string &from, const std::string &to) {
    const size_t at = text.find(from);
    CHECK(at != std::string::npos);
    if (at != std::string::npos)
        text.replace(at, from.size(), to);
    return text;
}

/** The message of the defect that the manifest has, or nothing when it is accepted. */
std::string defect_of(const std::string &manifest) {
    try {
        (void)df::check_promoted({manifest, kVersions, kUnits});
    } catch (const std::exception &error) {
        return error.what();
    }
    return {};
}

void a_good_manifest_gives_its_table() {
    // A comment, a blank line and a carriage return are no rows.
    const auto table = df::check_promoted(
        {"# symbols\n\n" + kHeader + kRow.substr(0, kRow.size() - 1) + "\r\n" + kSecond, kVersions,
         kUnits});
    CHECK(table.symbol_count == 2 && table.version_count == 3);
    CHECK(table.source.find(R"(versions[] = {"us-2.0", "us-1.1", "eu"};)") != std::string::npos);
    CHECK(table.source.find("std::array<Symbol, 2> symbols") != std::string::npos);
    CHECK(
        table.source.find(R"({"sample", {0x002000c0, 0x002000c4, 0x002000c8}, nullptr, false},)") !=
        std::string::npos);
    CHECK(table.source.find("0x002000d8}, invoke<&Call::other>, false},") != std::string::npos);
    // A host service has a handler and is marked as one.
    const auto host = df::check_promoted(
        {kHeader + kRow.substr(0, kRow.find("mapped")) + "host\n", kVersions, kUnits});
    CHECK(host.source.find("invoke<&Call::sample>, true},") != std::string::npos);
}

void each_defect_is_named() {
    const std::vector<std::pair<std::string, std::string>> cases = {
        {replace_first(kRow, "boss/boss.c", "missing.c"), "invalid game unit"},
        {replace_first(kRow, "boss/boss.c", "graphdev.c"), "invalid game unit"},
        {replace_first(kRow, "boss/boss.c", "boss/strings_e.c"), "invalid game unit"},
        {replace_first(kRow, "sample", "1sample"), "invalid symbol"},
        {replace_first(kRow, "0x002000c0", "002000c0"), "invalid address"},
        {replace_first(kRow, "002000c0", "00201000"), "out of range"},
        {replace_first(kRow, "002000c0", "002000bc"), "out of range"},
        {replace_first(kRow, "002000c4", "002000c5"), "unaligned"},
        {replace_first(kRow, "002000c8", "02000000"), "out of range"},
        {replace_first(kRow, "mapped", "bad"), "invalid status"},
        {kRow + replace_first(kSecond, "other", "sample"), "duplicate symbol"},
        {kRow + replace_first(kSecond, "002000d8", "002000c8"), "duplicate address for eu"},
        {kRow.substr(0, kRow.size() - 1) + "\tpayload\n", "field count"},
    };
    for (const auto &[body, expected] : cases) {
        const std::string said = defect_of(kHeader + body);
        if (said.find(expected) == std::string::npos)
            std::fprintf(stderr, "expected %s, got '%s'\n", expected.c_str(), said.c_str());
        CHECK(said.find(expected) != std::string::npos);
    }
    CHECK(defect_of(kRow).find("expected header") != std::string::npos);
    CHECK(defect_of("").find("expected header") != std::string::npos);
}

} // namespace

int main() {
    test_begin();
    a_good_manifest_gives_its_table();
    each_defect_is_named();
    return test_finish();
}
