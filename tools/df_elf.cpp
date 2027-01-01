// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_elf.h"
#include <algorithm>
#include <cstring>
#include <sstream>
#include <stdexcept>

namespace df {

namespace {

constexpr uint32_t kByteBits = 8;
constexpr uint32_t kHalfBits = 16;
constexpr uint32_t kThreeByteBits = 24;
constexpr size_t kThirdByte = 3;
constexpr size_t kWordBytes = 4;

constexpr size_t kHeaderBytes = 52;
constexpr uint8_t kMagicByte = 0x7f;
constexpr uint8_t kClass32 = 1;
constexpr uint8_t kDataLittleEndian = 1;
constexpr size_t kClassIndex = 4;
constexpr size_t kDataIndex = 5;
constexpr size_t kEntryOffset = 24;
constexpr size_t kPhoffOffset = 28;
constexpr size_t kShoffOffset = 32;
constexpr size_t kPhentsizeOffset = 42;
constexpr size_t kPhnumOffset = 44;
constexpr size_t kShentsizeOffset = 46;
constexpr size_t kShnumOffset = 48;
constexpr size_t kShstrndxOffset = 50;

constexpr uint32_t kProgramHeaderBytes = 32;
constexpr uint32_t kSectionHeaderBytes = 40;
constexpr uint32_t kLoadSegment = 1;

constexpr size_t kSymbolBytes = 16;
constexpr size_t kSymbolInfoOffset = 12;
constexpr size_t kSymbolShndxOffset = 14;
constexpr uint32_t kSymbolTypeMask = 15u;
constexpr uint32_t kSymbolBindShift = 4;
constexpr uint8_t kFunctionSymbol = 2;

constexpr size_t kMdebugBytes = 96;
constexpr size_t kMdebugSsOffset = 60;
constexpr size_t kMdebugFdMaxOffset = 72;
constexpr size_t kMdebugFdOffset = 76;
constexpr size_t kFdrBytes = 72;
constexpr size_t kFdrRssOffset = 4;
constexpr size_t kFdrIssBaseOffset = 8;

constexpr uint8_t kFirstPrintable = 0x20;
constexpr uint8_t kDeleteCode = 0x7f;

constexpr uint32_t kSyscallWord = 0x0Cu;
constexpr size_t kSyscallLookback = 4;
constexpr uint32_t kOpcodeShift = 26;
constexpr uint32_t kOpcodeAddiu = 9;
constexpr uint32_t kRegisterMask = 31u;
constexpr uint32_t kRsShift = 21;
constexpr uint32_t kRtShift = 16;
constexpr uint32_t kRegisterV1 = 3;
constexpr uint32_t kImmediateMask = 0xFFFFu;
constexpr int kImmediateSignBit = 0x8000;
constexpr int kImmediateRange = 0x10000;

/** True when the byte may start a printable string. */
bool can_open_string(uint8_t c) {
    return c >= kFirstPrintable && c != kDeleteCode;
}

/** True when the byte may continue a printable string. */
bool can_continue_string(uint8_t c) {
    const bool spacing = c == '\t' || c == '\r' || c == '\n';
    return can_open_string(c) || spacing;
}

/** Finds the end of the terminated string that starts at the index, or returns none. */
std::optional<size_t> string_end_at(std::span<const uint8_t> bytes, size_t index) {
    if (index != 0 && bytes[index - 1] != 0) {
        return std::nullopt;
    }
    if (!can_open_string(bytes[index])) {
        return std::nullopt;
    }
    size_t end = index + 1;
    while (end < bytes.size() && can_continue_string(bytes[end])) {
        ++end;
    }
    if (end < bytes.size() && bytes[end] == 0) {
        return end;
    }
    return std::nullopt;
}

/** Field positions of a program header, counted in 32 bit words. */
enum SegmentField {
    kSegType,
    kSegOffset,
    kSegVaddr,
    kSegPaddr,
    kSegFilesz,
    kSegMemsz,
    kSegFlags,
    kSegAlign
};

/** Field positions of a section header, counted in 32 bit words. */
enum SectionField {
    kSecName,
    kSecType,
    kSecFlags,
    kSecAddr,
    kSecOffset,
    kSecSize,
    kSecLink,
    kSecInfo,
    kSecAlign,
    kSecEntsize
};

/** The table locations and counts that the ELF header names. */
struct ElfHeader {
    uint32_t entry;
    uint32_t phoff;
    uint32_t shoff;
    uint16_t phentsize;
    uint16_t phnum;
    uint16_t shentsize;
    uint16_t shnum;
    uint16_t shstrndx;
};

/** The unit name and start address of one mdebug file descriptor. */
using UnitStart = std::pair<std::string, uint32_t>;

/** Reads the word at a word position of a header record. */
uint32_t field_at(const uint8_t *record, size_t index) {
    return read_u32_le(record + index * kWordBytes);
}

/** Reads the zero terminated string at a file offset. Throws when no terminator follows. */
std::string cstr_at(const std::vector<uint8_t> &data, size_t offset) {
    if (offset >= data.size()) {
        throw std::runtime_error("Unterminated ELF string");
    }
    size_t end = offset;
    while (end < data.size() && data[end] != 0) {
        ++end;
    }
    if (end >= data.size()) {
        throw std::runtime_error("Unterminated ELF string");
    }
    return std::string(reinterpret_cast<const char *>(&data[offset]), end - offset);
}

/** Throws unless the bytes start with an ELF32 little endian header. */
void check_identity(const std::vector<uint8_t> &data) {
    bool ok = data.size() >= kHeaderBytes && data[0] == kMagicByte && data[1] == 'E';
    ok = ok && data[2] == 'L' && data[kThirdByte] == 'F';
    ok = ok && data[kClassIndex] == kClass32 && data[kDataIndex] == kDataLittleEndian;
    if (!ok) {
        throw std::runtime_error("not an ELF32 little endian file");
    }
}

/** Reads the table locations and counts of the ELF header. */
ElfHeader read_header(const std::vector<uint8_t> &data) {
    ElfHeader hdr{};
    hdr.entry = read_u32_le(&data[kEntryOffset]);
    hdr.phoff = read_u32_le(&data[kPhoffOffset]);
    hdr.shoff = read_u32_le(&data[kShoffOffset]);
    hdr.phentsize = read_u16_le(&data[kPhentsizeOffset]);
    hdr.phnum = read_u16_le(&data[kPhnumOffset]);
    hdr.shentsize = read_u16_le(&data[kShentsizeOffset]);
    hdr.shnum = read_u16_le(&data[kShnumOffset]);
    hdr.shstrndx = read_u16_le(&data[kShstrndxOffset]);
    return hdr;
}

/** True when a table of fixed size records does not fit in the file. */
bool table_overflows(uint32_t offset, uint32_t count, uint32_t entry_size, size_t file_size) {
    return static_cast<uint64_t>(offset) + static_cast<uint64_t>(count) * entry_size > file_size;
}

/** Reads one program header and checks that a loadable one fits the file. */
ElfSegment read_segment(const uint8_t *p, size_t file_size) {
    ElfSegment seg;
    seg.type = field_at(p, kSegType);
    seg.offset = field_at(p, kSegOffset);
    seg.vaddr = field_at(p, kSegVaddr);
    seg.paddr = field_at(p, kSegPaddr);
    seg.filesz = field_at(p, kSegFilesz);
    seg.memsz = field_at(p, kSegMemsz);
    seg.flags = field_at(p, kSegFlags);
    seg.align = field_at(p, kSegAlign);
    bool load_overflows =
        seg.filesz > seg.memsz || static_cast<uint64_t>(seg.offset) + seg.filesz > file_size;
    if (seg.type == kLoadSegment && load_overflows) {
        throw std::runtime_error("Invalid ELF load extent");
    }
    return seg;
}

/** Reads the program header table. */
std::vector<ElfSegment> read_segments(const std::vector<uint8_t> &data, const ElfHeader &hdr) {
    std::vector<ElfSegment> segments;
    if (hdr.phnum == 0) {
        return segments;
    }
    if (hdr.phentsize < kProgramHeaderBytes ||
        table_overflows(hdr.phoff, hdr.phnum, hdr.phentsize, data.size())) {
        throw std::runtime_error("Invalid ELF program header table");
    }
    segments.reserve(hdr.phnum);
    for (uint16_t i = 0; i < hdr.phnum; ++i) {
        const uint8_t *p = &data[hdr.phoff + static_cast<size_t>(i) * hdr.phentsize];
        segments.push_back(read_segment(p, data.size()));
    }
    return segments;
}

/** Reads one section header without its name. */
ElfSection read_section(const uint8_t *p) {
    ElfSection sec;
    sec.nameoff = field_at(p, kSecName);
    sec.type = field_at(p, kSecType);
    sec.flags = field_at(p, kSecFlags);
    sec.addr = field_at(p, kSecAddr);
    sec.offset = field_at(p, kSecOffset);
    sec.size = field_at(p, kSecSize);
    sec.link = field_at(p, kSecLink);
    sec.info = field_at(p, kSecInfo);
    sec.align = field_at(p, kSecAlign);
    sec.entsize = field_at(p, kSecEntsize);
    return sec;
}

/** Reads the section header table and resolves every section name. */
std::vector<ElfSection> read_sections(const std::vector<uint8_t> &data, const ElfHeader &hdr) {
    std::vector<ElfSection> sections;
    if (hdr.shnum == 0) {
        return sections;
    }
    if (hdr.shentsize < kSectionHeaderBytes ||
        table_overflows(hdr.shoff, hdr.shnum, hdr.shentsize, data.size())) {
        throw std::runtime_error("Invalid ELF section header table");
    }
    sections.reserve(hdr.shnum);
    for (uint16_t i = 0; i < hdr.shnum; ++i) {
        sections.push_back(read_section(&data[hdr.shoff + static_cast<size_t>(i) * hdr.shentsize]));
    }
    if (hdr.shstrndx >= sections.size()) {
        throw std::runtime_error("Invalid ELF shstrndx");
    }
    const uint32_t names_offset = sections[hdr.shstrndx].offset;
    for (ElfSection &sec : sections) {
        sec.name = cstr_at(data, static_cast<size_t>(names_offset) + sec.nameoff);
    }
    return sections;
}

/** Reads one symbol table entry and resolves its name in the string table. */
ElfSymbol read_symbol(const std::vector<uint8_t> &data, const uint8_t *p, uint32_t strings_offset) {
    ElfSymbol sym;
    sym.name = cstr_at(data, static_cast<size_t>(strings_offset) + field_at(p, 0));
    sym.value = field_at(p, 1);
    sym.size = field_at(p, 2);
    uint8_t info = p[kSymbolInfoOffset];
    sym.type = info & kSymbolTypeMask;
    sym.bind = info >> kSymbolBindShift;
    sym.shndx = read_u16_le(p + kSymbolShndxOffset);
    return sym;
}

/** True when a loadable segment backs the address with file data. */
bool segment_backs(const ElfSegment &seg, uint32_t address) {
    return seg.type == kLoadSegment && seg.vaddr <= address && address < seg.vaddr + seg.filesz;
}

/** Reads the name of one mdebug file descriptor, or an empty name when it has none. */
std::string fdr_name(const std::vector<uint8_t> &data, uint32_t ss_offset, uint32_t iss_base,
                     int32_t rss) {
    if (rss < 0) {
        return {};
    }
    uint64_t start = static_cast<uint64_t>(ss_offset) + iss_base + static_cast<uint32_t>(rss);
    if (start >= data.size()) {
        return {};
    }
    size_t end = static_cast<size_t>(start);
    while (end < data.size() && data[end] != 0) {
        ++end;
    }
    if (end >= data.size()) {
        return {};
    }
    return std::string(reinterpret_cast<const char *>(&data[static_cast<size_t>(start)]),
                       end - static_cast<size_t>(start));
}

/** Reads every file descriptor of the mdebug section as a name and start address. */
std::vector<UnitStart> read_fdrs(const std::vector<uint8_t> &data, const ElfSection &md) {
    const uint8_t *h = &data[md.offset];
    uint32_t ss_offset = read_u32_le(h + kMdebugSsOffset);
    uint32_t fd_count = read_u32_le(h + kMdebugFdMaxOffset);
    uint32_t fd_offset = read_u32_le(h + kMdebugFdOffset);
    std::vector<UnitStart> fdrs;
    fdrs.reserve(fd_count);
    for (uint32_t i = 0; i < fd_count; ++i) {
        uint64_t off = static_cast<uint64_t>(fd_offset) + static_cast<uint64_t>(i) * kFdrBytes;
        if (off + kFdrBytes > data.size()) {
            break;
        }
        const uint8_t *p = &data[static_cast<size_t>(off)];
        int32_t rss = read_i32_le(p + kFdrRssOffset);
        uint32_t iss_base = read_u32_le(p + kFdrIssBaseOffset);
        fdrs.emplace_back(fdr_name(data, ss_offset, iss_base, rss), read_u32_le(p));
    }
    return fdrs;
}

/** True when the name ends with the suffix. */
bool ends_with(const std::string &name, std::string_view suffix) {
    return name.size() >= suffix.size() &&
           name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0;
}

/** The start of the next unit that begins after the address, or the fallback end. */
uint32_t unit_end(const std::vector<UnitStart> &fdrs, size_t index, uint32_t fallback) {
    uint32_t adr = fdrs[index].second;
    for (size_t j = index + 1; j < fdrs.size(); ++j) {
        if (fdrs[j].second > adr) {
            return fdrs[j].second;
        }
    }
    return fallback;
}

/** Decodes the load immediate into register v1 and returns its value, or none for other words. */
std::optional<int> load_v1_value(uint32_t insn) {
    bool is_load = (insn >> kOpcodeShift) == kOpcodeAddiu &&
                   ((insn >> kRsShift) & kRegisterMask) == 0u &&
                   ((insn >> kRtShift) & kRegisterMask) == kRegisterV1;
    if (!is_load) {
        return std::nullopt;
    }
    int imm = static_cast<int>(insn & kImmediateMask);
    if (imm & kImmediateSignBit) {
        imm -= kImmediateRange;
    }
    return imm;
}

/** Finds the last syscall number loaded in the words that precede the syscall at an index. */
std::optional<int> syscall_number(const std::vector<std::pair<uint32_t, uint32_t>> &ws,
                                  size_t index) {
    std::optional<int> found;
    size_t lo = (index > kSyscallLookback) ? (index - kSyscallLookback) : 0;
    for (size_t j = lo; j < index; ++j) {
        if (auto value = load_v1_value(ws[j].second)) {
            found = value;
        }
    }
    return found;
}

/** Lists the function symbols with an address, sorted by address. */
std::vector<std::pair<uint32_t, std::string>>
function_table(const std::vector<ElfSymbol> &symbols) {
    std::vector<std::pair<uint32_t, std::string>> funcs;
    for (const auto &s : symbols) {
        if (s.type == kFunctionSymbol && s.value != 0) {
            funcs.emplace_back(s.value, s.name);
        }
    }
    std::sort(funcs.begin(), funcs.end(),
              [](const auto &a, const auto &b) { return a.first < b.first; });
    return funcs;
}

/** The name of the function that holds the address, or a question mark when none does. */
std::string owner_name(const std::vector<std::pair<uint32_t, std::string>> &funcs,
                       uint32_t address) {
    auto it = std::upper_bound(funcs.begin(), funcs.end(), address,
                               [](uint32_t addr, const auto &f) { return addr < f.first; });
    return (it != funcs.begin()) ? std::prev(it)->second : "?";
}

} // namespace

uint16_t read_u16_le(const uint8_t *p) {
    return static_cast<uint16_t>(p[0]) |
           static_cast<uint16_t>(static_cast<uint16_t>(p[1]) << kByteBits);
}

uint32_t read_u32_le(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << kByteBits) |
           (static_cast<uint32_t>(p[2]) << kHalfBits) |
           (static_cast<uint32_t>(p[kThirdByte]) << kThreeByteBits);
}

int32_t read_i32_le(const uint8_t *p) {
    uint32_t u = read_u32_le(p);
    int32_t s = 0;
    std::memcpy(&s, &u, sizeof s);
    return s;
}

uint32_t read_u32_be(const uint8_t *p) {
    return (static_cast<uint32_t>(p[0]) << kThreeByteBits) |
           (static_cast<uint32_t>(p[1]) << kHalfBits) | (static_cast<uint32_t>(p[2]) << kByteBits) |
           static_cast<uint32_t>(p[kThirdByte]);
}

Elf::Elf(std::vector<uint8_t> bytes) : data_(std::move(bytes)) {
    check_identity(data_);
    const ElfHeader hdr = read_header(data_);
    entry_ = hdr.entry;
    segments_ = read_segments(data_, hdr);
    sections_ = read_sections(data_, hdr);
}

const ElfSection *Elf::section(std::string_view name) const {
    for (const ElfSection &s : sections_) {
        if (s.name == name) {
            return &s;
        }
    }
    return nullptr;
}

std::vector<ElfSymbol> Elf::symbols() const {
    const ElfSection *st = section(".symtab");
    if (!st || st->link >= sections_.size()) {
        return {};
    }
    const uint32_t strings_offset = sections_[st->link].offset;
    std::vector<ElfSymbol> out;
    if (static_cast<uint64_t>(st->offset) + st->size > data_.size()) {
        throw std::runtime_error("Truncated ELF .symtab");
    }
    const size_t table_end = static_cast<size_t>(st->offset) + st->size;
    for (size_t off = st->offset; off + kSymbolBytes <= table_end; off += kSymbolBytes) {
        out.push_back(read_symbol(data_, &data_[off], strings_offset));
    }
    return out;
}

std::vector<std::pair<uint32_t, uint32_t>> Elf::words(uint32_t start, uint32_t end) const {
    std::vector<std::pair<uint32_t, uint32_t>> out;
    if (end <= start) {
        return out;
    }
    out.reserve((end - start) / kWordBytes);
    for (uint32_t a = start; a < end; a += kWordBytes) {
        for (const ElfSegment &g : segments_) {
            if (segment_backs(g, a) && a + kWordBytes <= g.vaddr + g.filesz) {
                out.emplace_back(a, read_u32_le(&data_[g.offset + (a - g.vaddr)]));
                break;
            }
        }
    }
    return out;
}

std::optional<std::pair<uint32_t, uint32_t>> Elf::mdebug_unit_range(std::string_view suffix) const {
    const ElfSection *md = section(".mdebug");
    if (!md || md->size < kMdebugBytes ||
        static_cast<uint64_t>(md->offset) + kMdebugBytes > data_.size()) {
        return std::nullopt;
    }
    const std::vector<UnitStart> fdrs = read_fdrs(data_, *md);
    const ElfSection *text = section(".text");
    const uint32_t text_end = text ? text->addr + text->size : 0;
    for (size_t i = 0; i < fdrs.size(); ++i) {
        const auto &[fname, adr] = fdrs[i];
        if (adr != 0 && ends_with(fname, suffix)) {
            return std::make_pair(adr, unit_end(fdrs, i, text_end));
        }
    }
    return std::nullopt;
}

std::span<const uint8_t> Elf::view(uint32_t address, std::optional<size_t> size) const {
    for (const ElfSegment &g : segments_) {
        if (!segment_backs(g, address)) {
            continue;
        }
        size_t local = address - g.vaddr;
        size_t avail = g.filesz - local;
        size_t count = size.value_or(avail);
        if (count <= avail && static_cast<uint64_t>(g.offset) + local + count <= data_.size()) {
            return std::span<const uint8_t>(&data_[g.offset + local], count);
        }
    }
    std::ostringstream os;
    os << "ELF address is outside file-backed data: 0x" << std::hex << address;
    throw std::runtime_error(os.str());
}

std::vector<std::pair<uint32_t, std::string>>
Elf::terminated_strings(const ElfSection &section) const {
    if (static_cast<uint64_t>(section.offset) + section.size > data_.size()) {
        throw std::runtime_error("Invalid " + section.name + " bounds");
    }
    const std::span<const uint8_t> bytes(data_.data() + section.offset, section.size);
    std::vector<std::pair<uint32_t, std::string>> out;
    size_t i = 0;
    while (i < bytes.size()) {
        const std::optional<size_t> end = string_end_at(bytes, i);
        if (!end) {
            ++i;
            continue;
        }
        out.emplace_back(section.addr + static_cast<uint32_t>(i),
                         std::string(reinterpret_cast<const char *>(&bytes[i]), *end - i));
        i = *end + 1;
    }
    return out;
}

std::string Elf::string_at(uint32_t address) const {
    if (address == 0) {
        return {};
    }
    for (const ElfSegment &g : segments_) {
        if (!segment_backs(g, address)) {
            continue;
        }
        size_t begin = g.offset + (address - g.vaddr);
        size_t limit = g.offset + g.filesz;
        for (size_t p = begin; p < limit && p < data_.size(); ++p) {
            if (data_[p] == 0) {
                return std::string(reinterpret_cast<const char *>(&data_[begin]), p - begin);
            }
        }
    }
    std::ostringstream os;
    os << "Invalid ELF string pointer: 0x" << std::hex << address;
    throw std::runtime_error(os.str());
}

std::vector<Syscall> Elf::syscalls(std::pair<uint32_t, uint32_t> range,
                                   const std::vector<ElfSymbol> &symbols) const {
    const auto funcs = function_table(symbols);
    std::vector<Syscall> rows;
    const auto ws = words(range.first, range.second);
    for (size_t i = 0; i < ws.size(); ++i) {
        const auto [a, w] = ws[i];
        if (w != kSyscallWord) {
            continue;
        }
        std::optional<int> number = syscall_number(ws, i);
        rows.push_back(Syscall{number.has_value(), number.value_or(0), owner_name(funcs, a), a});
    }
    std::stable_sort(rows.begin(), rows.end(), [](const Syscall &lhs, const Syscall &rhs) {
        if (lhs.has_num != rhs.has_num) {
            return lhs.has_num > rhs.has_num;
        }
        return lhs.num < rhs.num;
    });
    return rows;
}

} // namespace df
