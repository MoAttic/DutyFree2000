// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_elf.h"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace df {

uint16_t read_u16_le(const uint8_t *p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t read_u32_le(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

int32_t read_i32_le(const uint8_t *p) {
    uint32_t u = read_u32_le(p);
    int32_t s = 0;
    std::memcpy(&s, &u, sizeof s);
    return s;
}

uint32_t read_u32_be(const uint8_t *p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

Elf Elf::from_file(const std::filesystem::path &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("cannot open ELF: " + path.string());
    std::vector<uint8_t> buf((std::istreambuf_iterator<char>(in)),
                             std::istreambuf_iterator<char>());
    return Elf(std::move(buf));
}

Elf::Elf(std::vector<uint8_t> bytes) : data_(std::move(bytes)) {
    if (data_.size() < 52 || data_[0] != 0x7f || data_[1] != 'E' || data_[2] != 'L' ||
        data_[3] != 'F' || data_[4] != 1 || data_[5] != 1) {
        throw std::runtime_error("not an ELF32 little endian file");
    }
    entry_ = read_u32_le(&data_[24]);
    uint32_t phoff = read_u32_le(&data_[28]);
    uint32_t shoff = read_u32_le(&data_[32]);
    uint16_t phentsize = read_u16_le(&data_[42]);
    uint16_t phnum = read_u16_le(&data_[44]);
    uint16_t shentsize = read_u16_le(&data_[46]);
    uint16_t shnum = read_u16_le(&data_[48]);
    uint16_t shstrndx = read_u16_le(&data_[50]);

    if (phnum > 0) {
        if (phentsize < 32 ||
            static_cast<uint64_t>(phoff) + static_cast<uint64_t>(phnum) * phentsize >
                data_.size()) {
            throw std::runtime_error("Invalid ELF program header table");
        }
        segments_.reserve(phnum);
        for (uint16_t i = 0; i < phnum; ++i) {
            const uint8_t *p = &data_[phoff + static_cast<size_t>(i) * phentsize];
            ElfSegment seg;
            seg.type = read_u32_le(p + 0);
            seg.offset = read_u32_le(p + 4);
            seg.vaddr = read_u32_le(p + 8);
            seg.paddr = read_u32_le(p + 12);
            seg.filesz = read_u32_le(p + 16);
            seg.memsz = read_u32_le(p + 20);
            seg.flags = read_u32_le(p + 24);
            seg.align = read_u32_le(p + 28);
            if (seg.type == 1 && (seg.filesz > seg.memsz ||
                                  static_cast<uint64_t>(seg.offset) + seg.filesz > data_.size())) {
                throw std::runtime_error("Invalid ELF load extent");
            }
            segments_.push_back(seg);
        }
    }

    if (shnum > 0) {
        if (shentsize < 40 ||
            static_cast<uint64_t>(shoff) + static_cast<uint64_t>(shnum) * shentsize >
                data_.size()) {
            throw std::runtime_error("Invalid ELF section header table");
        }
        sections_.reserve(shnum);
        for (uint16_t i = 0; i < shnum; ++i) {
            const uint8_t *p = &data_[shoff + static_cast<size_t>(i) * shentsize];
            ElfSection sec;
            sec.nameoff = read_u32_le(p + 0);
            sec.type = read_u32_le(p + 4);
            sec.flags = read_u32_le(p + 8);
            sec.addr = read_u32_le(p + 12);
            sec.offset = read_u32_le(p + 16);
            sec.size = read_u32_le(p + 20);
            sec.link = read_u32_le(p + 24);
            sec.info = read_u32_le(p + 28);
            sec.align = read_u32_le(p + 32);
            sec.entsize = read_u32_le(p + 36);
            sections_.push_back(std::move(sec));
        }
        if (shstrndx >= sections_.size()) {
            throw std::runtime_error("Invalid ELF shstrndx");
        }
        const ElfSection &shs = sections_[shstrndx];
        for (ElfSection &sec : sections_) {
            sec.name = cstr_at(static_cast<size_t>(shs.offset) + sec.nameoff);
        }
    }
}

std::string Elf::cstr_at(size_t offset) const {
    if (offset >= data_.size())
        throw std::runtime_error("Unterminated ELF string");
    size_t end = offset;
    while (end < data_.size() && data_[end] != 0)
        ++end;
    if (end >= data_.size())
        throw std::runtime_error("Unterminated ELF string");
    return std::string(reinterpret_cast<const char *>(&data_[offset]), end - offset);
}

const ElfSection *Elf::section(std::string_view name) const {
    for (const ElfSection &s : sections_) {
        if (s.name == name)
            return &s;
    }
    return nullptr;
}

std::vector<ElfSymbol> Elf::symbols() const {
    const ElfSection *st = section(".symtab");
    if (!st || st->link >= sections_.size())
        return {};
    const ElfSection &strs = sections_[st->link];
    std::vector<ElfSymbol> out;
    if (static_cast<uint64_t>(st->offset) + st->size > data_.size()) {
        throw std::runtime_error("Truncated ELF .symtab");
    }
    for (size_t off = st->offset; off + 16 <= static_cast<size_t>(st->offset) + st->size;
         off += 16) {
        const uint8_t *p = &data_[off];
        ElfSymbol sym;
        uint32_t nameoff = read_u32_le(p + 0);
        sym.name = cstr_at(static_cast<size_t>(strs.offset) + nameoff);
        sym.value = read_u32_le(p + 4);
        sym.size = read_u32_le(p + 8);
        uint8_t info = p[12];
        sym.type = info & 15u;
        sym.bind = info >> 4;
        sym.shndx = read_u16_le(p + 14);
        out.push_back(std::move(sym));
    }
    return out;
}

std::vector<std::pair<uint32_t, uint32_t>> Elf::words(uint32_t start, uint32_t end) const {
    std::vector<std::pair<uint32_t, uint32_t>> out;
    if (end <= start)
        return out;
    out.reserve((end - start) / 4);
    for (uint32_t a = start; a < end; a += 4) {
        for (const ElfSegment &g : segments_) {
            if (g.type == 1 && g.vaddr <= a && a + 4 <= g.vaddr + g.filesz) {
                uint32_t w = read_u32_le(&data_[g.offset + (a - g.vaddr)]);
                out.emplace_back(a, w);
                break;
            }
        }
    }
    return out;
}

std::optional<std::pair<uint32_t, uint32_t>> Elf::mdebug_unit_range(std::string_view suffix) const {
    const ElfSection *md = section(".mdebug");
    if (!md || md->size < 96 || static_cast<uint64_t>(md->offset) + 96 > data_.size())
        return std::nullopt;
    // Symbolic header: <HH23I -> hdr[16] is cbSsOffset at byte 4 + 14*4 = 60,
    // hdr[19] is ifdMax at byte 4 + 17*4 = 72, hdr[20] is cbFdOffset at byte 4 + 18*4 = 76.
    const uint8_t *h = &data_[md->offset];
    uint32_t cb_ss_offset = read_u32_le(h + 4 + 14 * 4);
    uint32_t ifd_max = read_u32_le(h + 4 + 17 * 4);
    uint32_t cb_fd_offset = read_u32_le(h + 4 + 18 * 4);

    std::vector<std::pair<std::string, uint32_t>> fdrs;
    fdrs.reserve(ifd_max);
    for (uint32_t i = 0; i < ifd_max; ++i) {
        uint64_t off = static_cast<uint64_t>(cb_fd_offset) + static_cast<uint64_t>(i) * 72;
        if (off + 72 > data_.size())
            break;
        const uint8_t *p = &data_[off];
        uint32_t adr = read_u32_le(p + 0);
        int32_t rss = read_i32_le(p + 4);
        uint32_t iss_base = read_u32_le(p + 8);
        std::string fname;
        if (rss >= 0) {
            uint64_t s_start =
                static_cast<uint64_t>(cb_ss_offset) + iss_base + static_cast<uint32_t>(rss);
            if (s_start < data_.size()) {
                size_t s_end = static_cast<size_t>(s_start);
                while (s_end < data_.size() && data_[s_end] != 0)
                    ++s_end;
                if (s_end < data_.size()) {
                    fname.assign(reinterpret_cast<const char *>(&data_[s_start]),
                                 s_end - static_cast<size_t>(s_start));
                }
            }
        }
        fdrs.emplace_back(std::move(fname), adr);
    }
    const ElfSection *text = section(".text");
    uint32_t text_end = text ? text->addr + text->size : 0;
    for (size_t i = 0; i < fdrs.size(); ++i) {
        const auto &[fname, adr] = fdrs[i];
        if (adr != 0 && fname.size() >= suffix.size() &&
            fname.compare(fname.size() - suffix.size(), suffix.size(), suffix) == 0) {
            uint32_t end = text_end;
            for (size_t j = i + 1; j < fdrs.size(); ++j) {
                if (fdrs[j].second > adr) {
                    end = fdrs[j].second;
                    break;
                }
            }
            return std::make_pair(adr, end);
        }
    }
    return std::nullopt;
}

std::span<const uint8_t> Elf::view(uint32_t address, std::optional<size_t> size) const {
    for (const ElfSegment &g : segments_) {
        if (g.type == 1 && g.vaddr <= address && address < g.vaddr + g.filesz) {
            size_t local = address - g.vaddr;
            size_t avail = g.filesz - local;
            size_t count = size.value_or(avail);
            if (count <= avail && static_cast<uint64_t>(g.offset) + local + count <= data_.size()) {
                return std::span<const uint8_t>(&data_[g.offset + local], count);
            }
        }
    }
    std::ostringstream os;
    os << "ELF address is outside file-backed data: 0x" << std::hex << address;
    throw std::runtime_error(os.str());
}

std::string Elf::string_at(uint32_t address) const {
    if (address == 0)
        return {};
    for (const ElfSegment &g : segments_) {
        if (g.type == 1 && g.vaddr <= address && address < g.vaddr + g.filesz) {
            size_t begin = g.offset + (address - g.vaddr);
            size_t limit = g.offset + g.filesz;
            for (size_t p = begin; p < limit && p < data_.size(); ++p) {
                if (data_[p] == 0) {
                    return std::string(reinterpret_cast<const char *>(&data_[begin]), p - begin);
                }
            }
        }
    }
    std::ostringstream os;
    os << "Invalid ELF string pointer: 0x" << std::hex << address;
    throw std::runtime_error(os.str());
}

std::vector<Syscall> Elf::syscalls(std::pair<uint32_t, uint32_t> range,
                                   const std::vector<ElfSymbol> &symbols) const {
    std::vector<std::pair<uint32_t, std::string>> funcs;
    for (const auto &s : symbols) {
        if (s.type == 2 && s.value != 0)
            funcs.emplace_back(s.value, s.name);
    }
    std::sort(funcs.begin(), funcs.end(),
              [](const auto &a, const auto &b) { return a.first < b.first; });

    std::vector<Syscall> rows;
    auto ws = words(range.first, range.second);
    for (size_t i = 0; i < ws.size(); ++i) {
        auto [a, w] = ws[i];
        if (w == 0x0Cu) {
            bool has_n = false;
            int n = 0;
            size_t lo = (i > 4) ? (i - 4) : 0;
            for (size_t j = lo; j < i; ++j) {
                uint32_t x = ws[j].second;
                if ((x >> 26) == 9u && ((x >> 21) & 31u) == 0u && ((x >> 16) & 31u) == 3u) {
                    int imm = static_cast<int>(x & 0xFFFFu);
                    if (imm & 0x8000)
                        imm -= 0x10000;
                    n = imm;
                    has_n = true;
                }
            }
            auto it = std::upper_bound(funcs.begin(), funcs.end(), a,
                                       [](uint32_t addr, const auto &f) { return addr < f.first; });
            std::string fname = (it != funcs.begin()) ? std::prev(it)->second : "?";
            rows.push_back(Syscall{has_n, n, std::move(fname), a});
        }
    }

    std::stable_sort(rows.begin(), rows.end(), [](const Syscall &lhs, const Syscall &rhs) {
        if (lhs.has_num != rhs.has_num)
            return lhs.has_num > rhs.has_num;
        return lhs.num < rhs.num;
    });
    return rows;
}
} // namespace df
