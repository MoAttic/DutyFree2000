// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_check_promoted.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace {

std::string replace_first(std::string s, const std::string &from, const std::string &to) {
    size_t pos = s.find(from);
    assert(pos != std::string::npos);
    s.replace(pos, from.size(), to);
    return s;
}

} // namespace

int main(int argc, char **argv) {
    fs::path root = (argc > 1) ? fs::path(argv[1]) : fs::current_path();
    fs::path data_dir = root / "data";

    auto summary = df::check_and_emit_promoted(data_dir / "promoted.tsv", data_dir);
    assert(summary.symbol_count > 0 && summary.version_count == 3);

    const std::string header = "symbol\tunit\tus-2.0\tus-1.1\teu\tstatus\n";
    const std::string row = "sample\tboss/boss.c\t0x002000c0\t0x002000c4\t0x002000c8\tmapped\n";
    const std::string second = "other\tboss/boss.c\t0x002000d0\t0x002000d4\t0x002000d8\tpromoted\n";

    std::vector<std::pair<std::string, std::string>> cases = {
        {replace_first(row, "boss/boss.c", "missing.c"), "invalid game unit"},
        {replace_first(row, "boss/boss.c", "graphdev.c"), "invalid game unit"},
        {replace_first(row, "boss/boss.c", "boss/strings_e.c"), "invalid game unit"},
        {replace_first(row, "002000c0", "00201a5c"), "out of range"},
        {replace_first(row, "002000c0", "002000bc"), "out of range"},
        {replace_first(row, "002000c4", "002000c5"), "unaligned"},
        {replace_first(row, "002000c8", "02000000"), "out of range"},
        {replace_first(row, "mapped", "bad"), "invalid status"},
        {row + replace_first(second, "other", "sample"), "duplicate symbol"},
        {row + replace_first(second, "002000d8", "002000c8"), "duplicate address for eu"},
        {row.substr(0, row.size() - 1) + "\tpayload\n", "field count"},
    };

    fs::path tmp = fs::temp_directory_path() / "df-promoted-manifest-test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    fs::path manifest = tmp / "promoted.tsv";
    for (const auto &[body, expected_err] : cases) {
        std::ofstream out(manifest);
        out << header << body;
        out.close();
        bool threw = false;
        try {
            (void)df::check_and_emit_promoted(manifest, data_dir);
        } catch (const std::exception &e) {
            threw = true;
            assert(std::string(e.what()).find(expected_err) != std::string::npos);
        }
        assert(threw);
    }
    fs::remove_all(tmp);
    return 0;
}
