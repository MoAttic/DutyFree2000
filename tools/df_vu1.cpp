// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_vu1.h"
#include <fstream>
#include <iomanip>
#include <map>
#include <sstream>
#include <stdexcept>

namespace fs = std::filesystem;

namespace df {

uint64_t vu1_micro_hash(std::span<const uint8_t> data) {
    uint64_t value = 1469598103934665603ULL;
    for (uint8_t byte : data) {
        value = (value ^ byte) * 1099511628211ULL;
    }
    return value;
}

std::pair<uint32_t, std::vector<uint8_t>> vu1_unpack_upload(std::span<const uint8_t> data) {
    bool has_start = false;
    uint32_t start = 0;
    std::vector<uint8_t> payload;
    size_t offset = 0;
    while (offset + 4 <= data.size()) {
        uint32_t word = read_u32_le(&data[offset]);
        offset += 4;
        if (word == 0)
            continue;
        if ((word >> 24) != 0x4Au) {
            if (has_start && data.size() - offset < 16)
                break;
            throw std::runtime_error("Expected VU1 MPG command");
        }
        uint32_t entry = word & 0xFFFFu;
        uint32_t count = (word >> 16) & 0xFFu;
        if (count == 0)
            count = 256;
        uint32_t size = count * 8u;
        if (offset + size > data.size()) {
            throw std::runtime_error("Truncated VU1 upload");
        }
        if (!has_start) {
            has_start = true;
            start = entry;
        }
        if (entry != start + payload.size() / 8u || entry + size / 8u > 2048u) {
            throw std::runtime_error("Noncontiguous VU1 upload");
        }
        payload.insert(payload.end(), data.begin() + static_cast<std::ptrdiff_t>(offset),
                       data.begin() + static_cast<std::ptrdiff_t>(offset + size));
        offset += size;
    }
    if (!has_start)
        throw std::runtime_error("Missing VU1 MPG command");
    return {start, std::move(payload)};
}

std::vector<Vu1Program> vu1_extract(const Elf &elf, const fs::path &units_path) {
    std::map<std::string, uint32_t> sym_map;
    for (const auto &s : elf.symbols()) {
        sym_map[s.name] = s.value;
    }
    struct Row {
        std::string name;
        uint32_t start;
        uint32_t end;
    };
    std::vector<Row> rows;
    std::ifstream in(units_path);
    if (!in)
        throw std::runtime_error("cannot open units file: " + units_path.string());
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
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
        if (fields.size() == 5 && fields[1].size() >= 4 &&
            fields[1].compare(fields[1].size() - 4, 4, ".vsm") == 0 && fields[4] == "vu") {
            uint32_t start = static_cast<uint32_t>(std::stoul(fields[2], nullptr, 16)) - 8u;
            uint32_t end = static_cast<uint32_t>(std::stoul(fields[3], nullptr, 16));
            rows.push_back(Row{fs::path(fields[1]).stem().string(), start, end});
        }
    }
    if (rows.size() != 16)
        throw std::runtime_error("Expected sixteen VU1 dig ranges");
    auto it_start = sym_map.find("ucode_loadstart");
    auto it_end = sym_map.find("ucode_loadend");
    if (it_start == sym_map.end() || it_end == sym_map.end()) {
        throw std::runtime_error("Missing ucode_loadstart or ucode_loadend ELF symbols");
    }
    uint32_t base = it_start->second;
    int64_t delta = static_cast<int64_t>(base) - static_cast<int64_t>(rows.front().start);
    if (static_cast<int64_t>(rows.back().end) + delta != static_cast<int64_t>(it_end->second)) {
        throw std::runtime_error("VU1 dig ranges disagree with ELF symbols");
    }

    std::vector<Vu1Program> out;
    out.reserve(rows.size());
    for (const auto &r : rows) {
        uint32_t s = static_cast<uint32_t>(static_cast<int64_t>(r.start) + delta);
        uint32_t e = static_cast<uint32_t>(static_cast<int64_t>(r.end) + delta);
        auto ws = elf.words(s, e);
        std::vector<uint8_t> data;
        data.reserve(ws.size() * 4);
        for (const auto &[addr, w] : ws) {
            (void)addr;
            data.push_back(static_cast<uint8_t>(w & 0xFFu));
            data.push_back(static_cast<uint8_t>((w >> 8) & 0xFFu));
            data.push_back(static_cast<uint8_t>((w >> 16) & 0xFFu));
            data.push_back(static_cast<uint8_t>((w >> 24) & 0xFFu));
        }
        if (data.size() != static_cast<size_t>(r.end - r.start)) {
            throw std::runtime_error("Incomplete ELF range for " + r.name);
        }
        auto [entry, payload] = vu1_unpack_upload(data);
        out.push_back(Vu1Program{r.name, entry, std::move(payload)});
    }
    return out;
}

std::array<uint32_t, 4> vu1_decode_pair(uint32_t lo, uint32_t hi) {
    uint32_t upper = hi & 0x3Fu;
    uint32_t form = (upper >= 0x3Cu) ? ((hi >> 6) & 0x1Fu) : 0u;
    if (hi & 0x80000000u) {
        return {upper, form, 0u, 0u};
    }
    uint32_t lower = lo >> 25;
    uint32_t special = (lower == 0x40u) ? (lo & 0x7FFu) : 0u;
    return {upper, form, lower, special};
}

std::string vu1_generate(const std::vector<Vu1Program> &programs) {
    if (programs.empty())
        throw std::runtime_error("Missing VU1 programs");
    std::ostringstream out;
    out << "// Generated from VU1 uploads. Do not commit.\nnamespace {\n";
    std::vector<std::string> entries;
    for (size_t index = 0; index < programs.size(); ++index) {
        const auto &prog = programs[index];
        if (prog.data.empty() || (prog.data.size() % 8) != 0 ||
            prog.entry > 2048u - prog.data.size() / 8u) {
            throw std::runtime_error("Invalid VU1 program range for " + prog.name);
        }
        size_t nwords = prog.data.size() / 8u;
        out << "// " << prog.name << "\n";
        out << "constexpr uint64_t words_" << index << "[] = {\n";
        std::vector<std::pair<uint32_t, uint32_t>> pairs;
        pairs.reserve(nwords);
        for (size_t i = 0; i < nwords; ++i) {
            uint32_t lo = read_u32_le(&prog.data[i * 8]);
            uint32_t hi = read_u32_le(&prog.data[i * 8 + 4]);
            pairs.emplace_back(lo, hi);
            out << "    0x" << std::hex << std::setfill('0') << std::setw(8) << hi << std::setw(8)
                << lo << "ull,\n"
                << std::dec;
        }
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
                << std::setfill('0') << std::setw(8) << key.first << ", 0x" << std::setw(8)
                << key.second << ", 0x" << ops[0] << ", 0x" << ops[1] << ", 0x" << ops[2] << ", 0x"
                << ops[3] << ">(c, pc);\n"
                << std::dec;
        }
        out << "    }\n}\n\n";

        std::ostringstream ent;
        ent << "    {" << prog.entry << ", 0x" << std::hex << std::setfill('0') << std::setw(16)
            << vu1_micro_hash(prog.data) << "ull, words_" << std::dec << index << ", step_" << index
            << "},";
        entries.push_back(ent.str());
    }
    out << "constexpr VU1CompiledProgram programs[] = {\n";
    for (const auto &e : entries)
        out << e << "\n";
    out << "};\n}\nconst std::span<const VU1CompiledProgram> vu1_compiled_programs = programs;\n";
    return out.str();
}

} // namespace df
