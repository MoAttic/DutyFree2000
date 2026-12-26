// SPDX-License-Identifier: GPL-3.0-or-later
/* The generated sources exist only after a build from a disc. This test compiles the branch calls
 * they hold against ps2_runtime.h, and ties those calls to the format texts of the emitter patch. */
#include "df_recomp.h"
#include "fakes/scratch_folder.h"
#include "native_table.h"
#include <cassert>
#include <string>
#include <string_view>
#include <vector>

/* The fixture lines belong to one revision. A new pin needs them checked against its emitter. */
static_assert(std::string_view(df::kPs2RecompRef) == "a25c97a4284aab547cbf6f50758238c8cf4ac827");

/** The branch calls of one generated function. It has external linkage so that it must link. */
void generated_branches(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime) {
    const uint32_t jumpTarget = getRegU32(ctx, 2);
#include "generated_branches.inc"
}

namespace {

/** The text between the first and last quote of a patched literal, with its C escapes resolved. */
std::string literal_text(std::string_view source) {
    source = source.substr(source.find('"') + 1);
    source = source.substr(0, source.rfind('"'));
    std::string text;
    for (size_t i = 0; i < source.size(); ++i) {
        if (source[i] == '\\') {
            ++i;
            text.push_back(source[i] == 'n' ? '\n' : source[i]);
        } else {
            text.push_back(source[i]);
        }
    }
    return text;
}

/** Fills the format as the emitter does: each field takes the next value and braces unescape. */
std::string render(const std::string &format, const std::vector<std::string> &values) {
    std::string out;
    size_t next = 0;
    for (size_t i = 0; i < format.size(); ++i) {
        const std::string_view rest = std::string_view(format).substr(i);
        if (rest.starts_with("{{") || rest.starts_with("}}")) {
            out.push_back(format[i++]);
        } else if (format[i] == '{') {
            out += values.at(next++);
            i = format.find('}', i);
        } else {
            out.push_back(format[i]);
        }
    }
    assert(next == values.size());
    return out;
}

} // namespace

int main(int argc, char **argv) {
    assert(argc == 2);
    const std::string fixture = dfs::test::read_file(std::filesystem::path(argv[1]) /
                                                     "tests/generated_branches.inc");
    const std::string taken = literal_text(df::kBranchEdits[0].to);
    /* A hexadecimal field takes its digits only, because the format holds the 0x. */
    const std::vector<std::vector<std::string>> calls = {
        {"    ", "0x100008u", "200000", "200008", "DirectCall", "JAL"},
        {"    ", "0x100008u", "200000", "0", "DirectJump", "J"},
        {"    ", "jumpTarget", "200000", "200008", "IndirectCall", "JALR"},
        {"    ", "jumpTarget", "200000", "0", "IndirectJump", "JR"}};
    for (const auto &values : calls) {
        assert(fixture.find(render(taken, values)) != std::string::npos);
    }
    /* The return trace is streamed: its head, the target and the address, then its tail. */
    const std::string_view head = df::kBranchEdits[1].to;
    const std::string trace = literal_text(head.substr(0, head.find(" << "))) +
                              "jumpTarget, 0x200000" + literal_text(df::kBranchEdits[2].to);
    assert(fixture.find(trace) != std::string::npos);
    return 0;
}
