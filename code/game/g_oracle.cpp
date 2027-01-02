// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_oracle.h"
#include "ps2_runtime.h"
#include <algorithm>
#include <charconv>
#include <cstring>
#include <format>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
constexpr int kV0 = 2, kV1 = 3, kFirstArg = 4, kArgCount = 8, kStackPointer = 29, kReturn = 31;
constexpr int kFirstFloatArg = 12, kFloatArgCount = 8;
/** The letters of 0x and eight hex digits. */
constexpr size_t kAddressLetters = 10;
constexpr int kAddressBase = 16;
/** The bytes compared at once. A run of equal bytes this long costs one comparison. */
constexpr uint32_t kCompareBytes = 4096;
constexpr uint64_t kHashStart = 0xcbf29ce484222325ull;
constexpr uint64_t kHashPrime = 0x100000001b3ull;
/** Where the scratchpad stands in guest addresses. */
constexpr uint32_t kScratchpadBase = 0x70000000u;

/** Writes text through to the record. A record with a hole would pass for a difference between the
 *  two runs, so a failed write ends the run. */
void write_record(std::FILE *record, const std::string &text) {
    if (std::fputs(text.c_str(), record) < 0 || std::fflush(record) != 0) {
        throw std::runtime_error("cannot write the oracle record");
    }
}

/** One function that is recorded, with the native handler that stood on it. */
struct Target {
    std::string name;
    game_native_fn native = nullptr;
    uint32_t calls = 0;
};

/** A call that is being recorded. A branch back to its first instruction is the same call. */
struct Open {
    uint32_t address, stack, ra;
    bool operator==(const Open &) const = default;
};

/** The memory and the scratchpad as a call found them. */
struct Before {
    std::vector<uint8_t> ram = std::vector<uint8_t>(PS2_RAM_SIZE);
    std::vector<uint8_t> scratchpad = std::vector<uint8_t>(kScratchpadSizeBytes);
};

/** The bytes a call changed. */
struct Changes {
    uint64_t bytes = 0, hash = kHashStart;

    void mix(uint64_t value) {
        hash = (hash ^ value) * kHashPrime;
    }
    /** Adds the bytes that differ, without those from skip to skip_end. */
    void add(const uint8_t *before, const uint8_t *after, uint32_t size, uint32_t base,
             uint32_t skip, uint32_t skip_end) {
        for (uint32_t at = 0; at < size; at += kCompareBytes) {
            const uint32_t end = std::min(size, at + kCompareBytes);
            if (std::memcmp(before + at, after + at, end - at) == 0) {
                continue;
            }
            for (uint32_t i = at; i < end; ++i) {
                const uint32_t address = base + i;
                const bool skipped = address >= skip && address < skip_end;
                if (before[i] == after[i] || skipped) {
                    continue;
                }
                ++bytes;
                mix(address);
                mix(after[i]);
            }
        }
    }
};

/** The record file, the recorded functions and the calls that are open. */
struct Oracle {
    std::unique_ptr<std::FILE, int (*)(std::FILE *)> record{nullptr, std::fclose};
    std::map<uint32_t, Target> targets;
    std::vector<Open> open;
    std::vector<std::unique_ptr<Before>> spare;
    uint64_t calls = 0;
    uint32_t calls_per_function = 0;
};
Oracle g_oracle;

/** Runs the function as it would run without a record. */
void run(const Target &target, uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime) {
    (target.native ? target.native : game_body_runner())(ram, ctx, runtime);
}

/** The 32 bits that hold a float. */
uint32_t float_bits(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof bits);
    return bits;
}

/** Stands on every recorded function. */
void record_call(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime) {
    const uint32_t address = ctx->pc & kPhysicalAddressMask;
    Target &target = g_oracle.targets.at(address);
    const Open call{address, getRegU32(ctx, kStackPointer), getRegU32(ctx, kReturn)};
    const bool again = std::ranges::find(g_oracle.open, call) != g_oracle.open.end();
    if (!g_oracle.record || again || target.calls >= g_oracle.calls_per_function) {
        return run(target, ram, ctx, runtime);
    }
    ++target.calls;
    const uint64_t number = ++g_oracle.calls;
    auto before =
        g_oracle.spare.empty() ? std::make_unique<Before>() : std::move(g_oracle.spare.back());
    if (!g_oracle.spare.empty()) {
        g_oracle.spare.pop_back();
    }
    std::memcpy(before->ram.data(), ram, PS2_RAM_SIZE);
    std::memcpy(before->scratchpad.data(), PS2Runtime::scratchpad(), kScratchpadSizeBytes);
    uint32_t args[kArgCount], floats[kFloatArgCount];
    for (int i = 0; i < kArgCount; ++i) {
        args[i] = getRegU32(ctx, kFirstArg + i);
    }
    for (int i = 0; i < kFloatArgCount; ++i) {
        floats[i] = float_bits(ctx->f[kFirstFloatArg + i]);
    }
    g_oracle.open.push_back(call);
    run(target, ram, ctx, runtime);
    // Another guest thread may have opened a call of its own meanwhile.
    std::erase(g_oracle.open, call);
    // The stack may stand in the scratchpad, whose addresses lie far from those of memory.
    const bool scratch_stack = call.stack >= kScratchpadBase;
    const uint32_t stack = scratch_stack ? call.stack : call.stack & kPhysicalAddressMask;
    const uint32_t dead = stack > kOracleDeadStackBytes ? stack - kOracleDeadStackBytes : 0;
    Changes changes;
    changes.add(before->ram.data(), ram, PS2_RAM_SIZE, 0, dead, stack);
    changes.add(before->scratchpad.data(), PS2Runtime::scratchpad(), kScratchpadSizeBytes,
                kScratchpadBase, dead, stack);
    g_oracle.spare.push_back(std::move(before));
    std::FILE *out = g_oracle.record.get();
    if (!out) {
        return;
    }
    std::string line = std::format("{}\t{}\t{:08x}\t", number, target.name, address);
    for (int i = 0; i < kArgCount; ++i) {
        line += std::format("{}{:08x}", i ? "," : "", args[i]);
    }
    for (int i = 0; i < kFloatArgCount; ++i) {
        line += std::format("{}{:08x}", i ? "," : "\t", floats[i]);
    }
    line += std::format("\t{:08x}\t{:08x}\t{:08x}\t{}\t{:016x}\n", getRegU32(ctx, kV0),
                        getRegU32(ctx, kV1), float_bits(ctx->f[0]), changes.bytes, changes.hash);
    write_record(out, line);
}

/** Reads the address and the name of one line of the list. */
std::pair<uint32_t, std::string> parse_function(std::string_view line) {
    uint32_t address = 0;
    const bool shaped = line.size() > kAddressLetters + 1 && line.starts_with("0x") &&
                        line[kAddressLetters] == '\t';
    const char *end = line.data() + kAddressLetters;
    const bool read =
        shaped && std::from_chars(line.data() + 2, end, address, kAddressBase).ptr == end;
    if (!read) {
        throw std::runtime_error("bad oracle function line: " + std::string(line));
    }
    return {address, std::string(line.substr(kAddressLetters + 1))};
}
} // namespace

void game_oracle_start(std::string_view functions, std::FILE *record, uint32_t calls_per_function) {
    game_oracle_stop();
    g_oracle.record.reset(record);
    g_oracle.calls_per_function = calls_per_function;
    g_oracle.targets.clear();
    g_oracle.open.clear();
    g_oracle.calls = 0;
    if (!record) {
        throw std::runtime_error("no oracle record file");
    }
    while (!functions.empty()) {
        const size_t end = functions.find('\n');
        std::string_view line = functions.substr(0, end);
        functions.remove_prefix(end == std::string_view::npos ? functions.size() : end + 1);
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        if (line.empty() || line.starts_with('#')) {
            continue;
        }
        auto [address, name] = parse_function(line);
        Target target{std::move(name)};
        if (g_oracle.targets.contains(address) ||
            !game_promote_wrap(address, record_call, &target.native)) {
            throw std::runtime_error("oracle cannot record " + std::string(line));
        }
        g_oracle.targets.emplace(address, std::move(target));
    }
    if (g_oracle.targets.empty()) {
        throw std::runtime_error("the oracle function list is empty");
    }
    write_record(record, "# call\tname\taddress\ta0-a3,t0-t3\tf12-f19\tv0\tv1\tf0\tbytes\thash\n");
}

void game_oracle_stop() {
    g_oracle.record.reset();
    g_oracle.spare.clear();
}
