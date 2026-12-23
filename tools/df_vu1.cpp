// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_vu1.h"
#include <fstream>
#include <iomanip>
#include <map>
#include <sstream>
#include <stdexcept>

namespace fs = std::filesystem;

namespace df {

namespace {

constexpr uint64_t kFnvOffsetBasis = 1469598103934665603ULL;
constexpr uint64_t kFnvPrime = 1099511628211ULL;

constexpr size_t kWordBytes = 4;
constexpr size_t kPairBytes = 8; // One micro instruction: the lower word, then the upper word.
constexpr size_t kUploadTrailerBytes = 16;
constexpr uint32_t kByteBits = 8;
constexpr uint32_t kByteMask = 0xFFu;
constexpr uint32_t kMicroMemPairs = 2048;
constexpr size_t kProgramCount = 16;
constexpr uint32_t kUnitStartBias = 8;
constexpr int kHexBase = 16;

constexpr uint32_t kMpgOpcode = 0x4Au;
constexpr uint32_t kMpgOpcodeShift = 24;
constexpr uint32_t kMpgEntryMask = 0xFFFFu;
constexpr uint32_t kMpgCountShift = 16;
constexpr uint32_t kMpgCountZeroMeans = 256;

constexpr size_t kUnitFieldCount = 5;
constexpr size_t kUnitPathField = 1;
constexpr size_t kUnitStartField = 2;
constexpr size_t kUnitEndField = 3;
constexpr size_t kUnitKindField = 4;

constexpr uint32_t kUpperOpcodeMask = 0x3Fu;
constexpr uint32_t kUpperSpecialMin = 0x3Cu;
constexpr uint32_t kUpperFormShift = 6;
constexpr uint32_t kUpperFormMask = 0x1Fu;
constexpr uint32_t kUpperEndBit = 0x80000000u;
constexpr uint32_t kLowerOpcodeShift = 25;
constexpr uint32_t kLowerSpecialOpcode = 0x40u;
constexpr uint32_t kLowerSpecialMask = 0x7FFu;

constexpr int kHexWordDigits = 8;
constexpr int kHexQuadDigits = 16;
constexpr const char *kHexSeparator = ", 0x";

/** One dig range row of the units file that names a VU1 program. */
struct UnitRow {
    std::string name;
    uint32_t start;
    uint32_t end;
};

/** The reassembly state of an upload: the entry address and the payload gathered so far. */
struct UploadState {
    bool has_start = false;
    uint32_t start = 0;
    std::vector<uint8_t> payload;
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

/** Reads one MPG block at an offset into the state and returns the offset after the block. */
size_t append_mpg_block(std::span<const uint8_t> data, size_t offset, uint32_t word,
                        UploadState &up) {
    uint32_t entry = word & kMpgEntryMask;
    uint32_t count = (word >> kMpgCountShift) & kByteMask;
    if (count == 0) {
        count = kMpgCountZeroMeans;
    }
    uint32_t size = count * static_cast<uint32_t>(kPairBytes);
    if (offset + size > data.size()) {
        throw std::runtime_error("Truncated VU1 upload");
    }
    if (!up.has_start) {
        up.has_start = true;
        up.start = entry;
    }
    if (entry != up.start + up.payload.size() / kPairBytes ||
        entry + size / kPairBytes > kMicroMemPairs) {
        throw std::runtime_error("Noncontiguous VU1 upload");
    }
    up.payload.insert(up.payload.end(), data.begin() + static_cast<std::ptrdiff_t>(offset),
                      data.begin() + static_cast<std::ptrdiff_t>(offset + size));
    return offset + size;
}

/** Parses the units file into the dig ranges of the VU1 programs. */
std::vector<UnitRow> read_unit_rows(const fs::path &units_path) {
    std::vector<UnitRow> rows;
    std::ifstream in(units_path);
    if (!in) {
        throw std::runtime_error("cannot open units file: " + units_path.string());
    }
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        std::vector<std::string> fields = split_tabs(line);
        if (fields.size() != kUnitFieldCount || !fields[kUnitPathField].ends_with(".vsm") ||
            fields[kUnitKindField] != "vu") {
            continue;
        }
        uint32_t start =
            static_cast<uint32_t>(std::stoul(fields[kUnitStartField], nullptr, kHexBase)) -
            kUnitStartBias;
        uint32_t end = static_cast<uint32_t>(std::stoul(fields[kUnitEndField], nullptr, kHexBase));
        rows.push_back(UnitRow{fs::path(fields[kUnitPathField]).stem().string(), start, end});
    }
    if (rows.size() != kProgramCount) {
        throw std::runtime_error("Expected sixteen VU1 dig ranges");
    }
    return rows;
}

/** The shift that moves the dig ranges onto the ELF load addresses, checked against both ends. */
int64_t load_delta(const Elf &elf, const std::vector<UnitRow> &rows) {
    std::map<std::string, uint32_t> sym_map;
    for (const auto &s : elf.symbols()) {
        sym_map[s.name] = s.value;
    }
    auto it_start = sym_map.find("ucode_loadstart");
    auto it_end = sym_map.find("ucode_loadend");
    if (it_start == sym_map.end() || it_end == sym_map.end()) {
        throw std::runtime_error("Missing ucode_loadstart or ucode_loadend ELF symbols");
    }
    int64_t delta =
        static_cast<int64_t>(it_start->second) - static_cast<int64_t>(rows.front().start);
    if (static_cast<int64_t>(rows.back().end) + delta != static_cast<int64_t>(it_end->second)) {
        throw std::runtime_error("VU1 dig ranges disagree with ELF symbols");
    }
    return delta;
}

/** Lays the words of an ELF range out as little endian bytes. */
std::vector<uint8_t> range_bytes(const Elf &elf, uint32_t start, uint32_t end) {
    auto ws = elf.words(start, end);
    std::vector<uint8_t> data;
    data.reserve(ws.size() * kWordBytes);
    for (const auto &[addr, w] : ws) {
        (void)addr;
        for (size_t byte = 0; byte < kWordBytes; ++byte) {
            data.push_back(static_cast<uint8_t>((w >> (byte * kByteBits)) & kByteMask));
        }
    }
    return data;
}

/** Writes the hex words of one program and returns its instruction pairs. */
std::vector<std::pair<uint32_t, uint32_t>> emit_words(std::ostringstream &out,
                                                      const Vu1Program &prog, size_t index) {
    size_t nwords = prog.data.size() / kPairBytes;
    out << "// " << prog.name << "\n";
    out << "constexpr uint64_t words_" << index << "[] = {\n";
    std::vector<std::pair<uint32_t, uint32_t>> pairs;
    pairs.reserve(nwords);
    for (size_t i = 0; i < nwords; ++i) {
        uint32_t lo = read_u32_le(&prog.data[i * kPairBytes]);
        uint32_t hi = read_u32_le(&prog.data[i * kPairBytes + kWordBytes]);
        pairs.emplace_back(lo, hi);
        out << "    0x" << std::hex << std::setfill('0') << std::setw(kHexWordDigits) << hi
            << std::setw(kHexWordDigits) << lo << "ull,\n"
            << std::dec;
    }
    return pairs;
}

/** Writes the switch that runs one program, with one case label per address of each pair. */
void emit_step(std::ostringstream &out, const Vu1Program &prog, size_t index,
               const std::vector<std::pair<uint32_t, uint32_t>> &pairs) {
    out << "};\nvoid step_" << index << "(Ctx &c, uint32_t pc) {\n    switch (pc) {\n";

    // Group identical instruction pairs in first-seen order.
    std::vector<std::pair<uint32_t, uint32_t>> order;
    std::map<std::pair<uint32_t, uint32_t>, std::vector<uint32_t>> cases;
    for (size_t i = 0; i < pairs.size(); ++i) {
        uint32_t pc = prog.entry + static_cast<uint32_t>(i);
        auto it = cases.find(pairs[i]);
        if (it == cases.end()) {
            order.push_back(pairs[i]);
            cases[pairs[i]] = {pc};
        } else {
            it->second.push_back(pc);
        }
    }
    for (const auto &key : order) {
        const auto &addrs = cases[key];
        auto ops = vu1_decode_pair(key.first, key.second);
        for (size_t i = 0; i + 1 < addrs.size(); ++i) {
            out << "        case " << addrs[i] << ":\n";
        }
        out << "        case " << addrs.back() << ": return pair<true, 0x" << std::hex
            << std::setfill('0') << std::setw(kHexWordDigits) << key.first << kHexSeparator
            << std::setw(kHexWordDigits) << key.second;
        for (uint32_t op : ops) {
            out << kHexSeparator << op;
        }
        out << ">(c, pc);\n" << std::dec;
    }
    out << "    }\n}\n\n";
}

/** The table line of one program: its entry, hash, words and step function. */
std::string table_entry(const Vu1Program &prog, size_t index) {
    std::ostringstream ent;
    ent << "    {" << prog.entry << ", 0x" << std::hex << std::setfill('0')
        << std::setw(kHexQuadDigits) << vu1_micro_hash(prog.data) << "ull, words_" << std::dec
        << index << ", step_" << index << "},";
    return ent.str();
}

} // namespace

uint64_t vu1_micro_hash(std::span<const uint8_t> data) {
    uint64_t value = kFnvOffsetBasis;
    for (uint8_t byte : data) {
        value = (value ^ byte) * kFnvPrime;
    }
    return value;
}

std::pair<uint32_t, std::vector<uint8_t>> vu1_unpack_upload(std::span<const uint8_t> data) {
    UploadState up;
    size_t offset = 0;
    while (offset + kWordBytes <= data.size()) {
        uint32_t word = read_u32_le(&data[offset]);
        offset += kWordBytes;
        if (word == 0) {
            continue;
        }
        if ((word >> kMpgOpcodeShift) != kMpgOpcode) {
            if (up.has_start && data.size() - offset < kUploadTrailerBytes) {
                break;
            }
            throw std::runtime_error("Expected VU1 MPG command");
        }
        offset = append_mpg_block(data, offset, word, up);
    }
    if (!up.has_start) {
        throw std::runtime_error("Missing VU1 MPG command");
    }
    return {up.start, std::move(up.payload)};
}

std::vector<Vu1Program> vu1_extract(const Elf &elf, const fs::path &units_path) {
    std::vector<UnitRow> rows = read_unit_rows(units_path);
    int64_t delta = load_delta(elf, rows);
    std::vector<Vu1Program> out;
    out.reserve(rows.size());
    for (const auto &r : rows) {
        uint32_t s = static_cast<uint32_t>(static_cast<int64_t>(r.start) + delta);
        uint32_t e = static_cast<uint32_t>(static_cast<int64_t>(r.end) + delta);
        std::vector<uint8_t> data = range_bytes(elf, s, e);
        if (data.size() != static_cast<size_t>(r.end - r.start)) {
            throw std::runtime_error("Incomplete ELF range for " + r.name);
        }
        auto [entry, payload] = vu1_unpack_upload(data);
        out.push_back(Vu1Program{r.name, entry, std::move(payload)});
    }
    return out;
}

std::array<uint32_t, kVu1DecodedFields> vu1_decode_pair(uint32_t lo, uint32_t hi) {
    uint32_t upper = hi & kUpperOpcodeMask;
    uint32_t form = (upper >= kUpperSpecialMin) ? ((hi >> kUpperFormShift) & kUpperFormMask) : 0u;
    if (hi & kUpperEndBit) {
        return {upper, form, 0u, 0u};
    }
    uint32_t lower = lo >> kLowerOpcodeShift;
    uint32_t special = (lower == kLowerSpecialOpcode) ? (lo & kLowerSpecialMask) : 0u;
    return {upper, form, lower, special};
}

std::string vu1_generate(const std::vector<Vu1Program> &programs) {
    if (programs.empty()) {
        throw std::runtime_error("Missing VU1 programs");
    }
    std::ostringstream out;
    out << "// Generated from VU1 uploads. Do not commit.\nnamespace {\n";
    std::vector<std::string> entries;
    for (size_t index = 0; index < programs.size(); ++index) {
        const auto &prog = programs[index];
        if (prog.data.empty() || (prog.data.size() % kPairBytes) != 0 ||
            prog.entry > kMicroMemPairs - prog.data.size() / kPairBytes) {
            throw std::runtime_error("Invalid VU1 program range for " + prog.name);
        }
        emit_step(out, prog, index, emit_words(out, prog, index));
        entries.push_back(table_entry(prog, index));
    }
    out << "constexpr VU1CompiledProgram programs[] = {\n";
    for (const auto &e : entries) {
        out << e << "\n";
    }
    out << "};\n}\nconst std::span<const VU1CompiledProgram> vu1_compiled_programs = programs;\n";
    return out.str();
}

} // namespace df
