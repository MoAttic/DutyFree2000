// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_ui_extract.h"
#include "chd.h"
#include "df_elf.h"
#include "df_recomp.h"
#include "df_versions.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <zlib.h>

namespace fs = std::filesystem;

namespace df {

namespace {

constexpr size_t kMaxEntry = 64UL * 1024UL * 1024UL;
constexpr size_t kMaxDirectory = 8UL * 1024UL * 1024UL;

/** The texture name and the symbol name of one font. */
struct FontName {
    const char *texture;
    const char *symbol;
};

constexpr std::array<FontName, 5> kFonts = {{{"font09", "h09font"},
                                             {"font07", "h07font"},
                                             {"newsfont", "newsfont"},
                                             {"squarefont", "squarefont"},
                                             {"itckabelfont", "itckabelfont"}}};
constexpr std::array<const char *, 5> kLanguages = {"english", "french", "italian", "german",
                                                    "spanish"};

constexpr const char *kQpmExtension = ".qpm";
constexpr const char *kBadPackDirectory = "Invalid P4CK directory";
constexpr const char *kBadQpmHeader = "Invalid QPM dimensions or type";
constexpr std::string_view kPackMagic = "P4CK";
constexpr std::string_view kArchiveMagic = "TSUI";
constexpr const char *kHeaderTerminator = "255";
constexpr const char *kDataKind = "data";

constexpr uint32_t kByteMask = 0xFFu;
constexpr uint32_t kByteBits = 8;
constexpr uint32_t kHalfBits = 16;
constexpr uint32_t kThreeByteBits = 24;
constexpr size_t kWordBytes = 4;
constexpr int kHexBase = 16;
constexpr int kHexNameDigits = 8;
constexpr int kGzipWrapperBits = 16;

constexpr uint32_t kKindTexture = 1;
constexpr uint32_t kKindFont = 2;
constexpr uint32_t kKindString = 3;
constexpr uint32_t kKindLayout = 4;

constexpr size_t kSymbolColumns = 5;

constexpr size_t kFontRecordBytes = 24;
constexpr size_t kGlyphBytes = 10;
constexpr uint32_t kFontExtraBytes = 0x480u;
constexpr uint32_t kFontGridBytes = 0x1E4u;
constexpr uint32_t kUnitsPerPair = 2;
constexpr uint32_t kLayoutHeaderBytes = 16;

constexpr uint8_t kFirstPrintable = 0x20;
constexpr uint8_t kDeleteCode = 0x7f;

constexpr size_t kWidgetBytes = 32;

constexpr size_t kQpmScanBytes = 128;
constexpr size_t kQpmLineCount = 3;
constexpr size_t kQpmDimensionDigits = 4;
constexpr size_t kQpmLevelDigits = 2;
constexpr uint32_t kQpmMaxDimension = 4096;
constexpr uint32_t kQpmPaletteColors = 256;
constexpr size_t kQpmIndexedOptions = 3;
constexpr size_t kQpmMippedOptions = 4;
constexpr size_t kQpmLevelOption = 3;
constexpr uint32_t kQpmPaletteEntryBytes = 4;
constexpr uint32_t kQpmDirectPixelBytes = 4;
constexpr size_t kQpmOutputHeaderBytes = 16;

constexpr size_t kPackHeaderBytes = 12;
constexpr size_t kPackEntryBytes = 60;
constexpr size_t kPackNameBytes = 48;

/** Where one widget field starts in a source widget and whether it is 32 bits wide. */
struct WidgetField {
    size_t offset;
    bool wide;
};

/** The fields of a widget that the archive keeps, in output order. */
constexpr std::array<WidgetField, 9> kWidgetFields = {{{0, true},
                                                       {6, false},
                                                       {8, false},
                                                       {10, false},
                                                       {12, true},
                                                       {16, false},
                                                       {18, false},
                                                       {20, false},
                                                       {22, false}}};

/** Word positions in a font table record. */
enum FontWord { kFontGlyphs, kFontExtra, kFontGrid, kFontHeight, kFontUnused, kFontLineHeight };

/** Column positions in a row of the UI symbol file. */
enum SymbolColumn { kColVersion, kColKind, kColName, kColAddr, kColSize };

/** Byte positions of the fields in the pack header and in a pack directory entry. */
enum PackOffset {
    kDirStart = 4,
    kDirLength = 8,
    kEntryOffset = 48,
    kEntryUnpacked = 52,
    kEntryCompressed = 56
};

/** One row of the UI symbol table: its kind, name, address and size. */
struct SymRow {
    std::string kind;
    std::string name;
    uint32_t addr;
    uint32_t size;
};

/** The data tables and the widget item tables that the symbol rows name. */
struct SymbolIndex {
    std::map<std::string, std::pair<uint32_t, uint32_t>> tables;
    std::map<uint32_t, uint32_t> items_at;
};

/** The parsed header of a QPM texture. */
struct QpmHeader {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t levels = 1;
    uint32_t colors = 0;
    size_t pixel_offset = 0;
};

/** One entry of a P4CK directory. */
struct PackEntry {
    std::string name;
    uint32_t offset;
    uint32_t unpacked;
    uint32_t compressed;
    uint32_t stored;
};

/** Appends a little endian 16 bit value. */
void append_u16_le(std::vector<uint8_t> &out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & kByteMask));
    out.push_back(static_cast<uint8_t>((v >> kByteBits) & kByteMask));
}

/** Appends a little endian 32 bit value. */
void append_u32_le(std::vector<uint8_t> &out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & kByteMask));
    out.push_back(static_cast<uint8_t>((v >> kByteBits) & kByteMask));
    out.push_back(static_cast<uint8_t>((v >> kHalfBits) & kByteMask));
    out.push_back(static_cast<uint8_t>((v >> kThreeByteBits) & kByteMask));
}

/** Appends the bytes of a view. */
void append_bytes(std::vector<uint8_t> &out, std::span<const uint8_t> bytes) {
    out.insert(out.end(), bytes.begin(), bytes.end());
}

/** Reads the 32 bit word at a word position of a record. */
uint32_t word_at(const uint8_t *record, size_t index) {
    return read_u32_le(record + index * kWordBytes);
}

/** Names a record by a prefix and an address in eight hex digits. */
std::string hex_name(const std::string &prefix, uint32_t addr) {
    std::ostringstream nm;
    nm << prefix << std::hex << std::setfill('0') << std::setw(kHexNameDigits) << addr;
    return nm.str();
}

/** Inflates a gzip stream and checks that it yields exactly the expected byte count. */
std::vector<uint8_t> inflate_gzip_exact(std::span<const uint8_t> src, size_t expected) {
    z_stream zs{};
    if (inflateInit2(&zs, kGzipWrapperBits + MAX_WBITS) != Z_OK) {
        throw std::runtime_error("zlib init failed");
    }
    std::vector<uint8_t> out(expected + 1);
    zs.next_in = const_cast<Bytef *>(src.data());
    zs.avail_in = static_cast<uInt>(src.size());
    zs.next_out = out.data();
    zs.avail_out = static_cast<uInt>(out.size());
    int ret = inflate(&zs, Z_FINISH);
    size_t produced = zs.total_out;
    uInt leftover = zs.avail_in;
    inflateEnd(&zs);
    if (ret != Z_STREAM_END || leftover != 0 || produced != expected) {
        throw std::runtime_error("Invalid compressed P4CK texture");
    }
    out.resize(expected);
    return out;
}

/** The number of bits that the value needs, zero for zero. */
unsigned bit_length_u32(uint32_t x) {
    unsigned n = 0;
    while (x > 0) {
        x >>= 1;
        ++n;
    }
    return n;
}

/** Encodes strings as a count followed by a length and the bytes of each string. */
std::vector<uint8_t> encode_string_table(const std::vector<std::string> &strings) {
    std::vector<uint8_t> out;
    append_u32_le(out, static_cast<uint32_t>(strings.size()));
    for (const auto &s : strings) {
        append_u32_le(out, static_cast<uint32_t>(s.size()));
        out.insert(out.end(), s.begin(), s.end());
    }
    return out;
}

/** Encodes widgets from their packed source form into the archive form. */
std::vector<uint8_t> encode_widget_table(std::span<const uint8_t> items) {
    if ((items.size() % kWidgetBytes) != 0) {
        throw std::runtime_error("Invalid widget table size");
    }
    size_t count = items.size() / kWidgetBytes;
    std::vector<uint8_t> out;
    append_u32_le(out, static_cast<uint32_t>(count));
    for (size_t i = 0; i < count; ++i) {
        const uint8_t *p = &items[i * kWidgetBytes];
        for (const WidgetField &field : kWidgetFields) {
            if (field.wide) {
                append_u32_le(out, read_u32_le(p + field.offset));
            } else {
                append_u16_le(out, read_u16_le(p + field.offset));
            }
        }
    }
    return out;
}

/** Reads the symbol rows of one version from the symbols file. */
std::vector<SymRow> read_symbol_rows(const fs::path &symbols_path, const std::string &version) {
    std::vector<SymRow> symbols;
    std::ifstream in(symbols_path);
    if (!in) {
        throw std::runtime_error("cannot open " + symbols_path.string());
    }
    std::string line;
    const std::string prefix = version + "\t";
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.rfind(prefix, 0) != 0) {
            continue;
        }
        std::vector<std::string> f = split_tab_fields(line);
        if (f.size() != kSymbolColumns) {
            continue;
        }
        symbols.push_back(
            SymRow{f[kColKind], f[kColName],
                   static_cast<uint32_t>(std::stoul(f[kColAddr], nullptr, kHexBase)),
                   static_cast<uint32_t>(std::stoul(f[kColSize], nullptr, kHexBase))});
    }
    return symbols;
}

/** Collects the data tables and the item tables of the symbol rows by name and address. */
SymbolIndex index_symbols(const std::vector<SymRow> &symbols) {
    SymbolIndex index;
    for (const auto &s : symbols) {
        if (s.kind == kDataKind) {
            index.tables[s.name] = {s.addr, s.size};
        } else if (s.kind == "items") {
            index.items_at[s.addr] = s.size;
        }
    }
    return index;
}

/** Builds the record of one font from its table row. Throws when its glyph table differs. */
UiRecord build_font(const Elf &elf, const SymbolIndex &index, const uint8_t *p, size_t font) {
    uint32_t glyphs = word_at(p, kFontGlyphs);
    uint32_t extra = word_at(p, kFontExtra);
    uint32_t grid = word_at(p, kFontGrid);
    auto [addr, sz] = index.tables.at(kFonts[font].symbol);
    if (addr != glyphs || (sz % kGlyphBytes) != 0) {
        throw std::runtime_error("Unexpected font glyph table");
    }
    std::vector<uint8_t> metrics;
    append_u32_le(metrics, word_at(p, kFontHeight));
    append_u32_le(metrics, word_at(p, kFontLineHeight));
    append_u32_le(metrics, sz / static_cast<uint32_t>(kGlyphBytes));
    append_bytes(metrics, elf.view(glyphs, sz));
    append_u32_le(metrics, kFontExtraBytes / kUnitsPerPair);
    append_bytes(metrics, elf.view(extra, kFontExtraBytes));
    append_u32_le(metrics, kFontGridBytes / kUnitsPerPair);
    append_bytes(metrics, elf.view(grid, kFontGridBytes));
    return UiRecord{kKindFont, std::string("font/") + kFonts[font].texture, std::move(metrics)};
}

/** Builds the records of the fonts from the font table. */
std::vector<UiRecord> collect_fonts(const Elf &elf, const SymbolIndex &index) {
    auto [f_addr, f_size] = index.tables.at("fonts");
    auto font_table = elf.view(f_addr, f_size);
    std::vector<UiRecord> out;
    for (size_t i = 0; i < kFonts.size() && (i + 1) * kFontRecordBytes <= font_table.size(); ++i) {
        out.push_back(build_font(elf, index, &font_table[i * kFontRecordBytes], i));
    }
    return out;
}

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
std::optional<size_t> string_end_at(std::span<const uint8_t> rod, size_t index) {
    if (index != 0 && rod[index - 1] != 0) {
        return std::nullopt;
    }
    if (!can_open_string(rod[index])) {
        return std::nullopt;
    }
    size_t end = index + 1;
    while (end < rod.size() && can_continue_string(rod[end])) {
        ++end;
    }
    if (end < rod.size() && rod[end] == 0) {
        return end;
    }
    return std::nullopt;
}

/** Builds one string record for every terminated printable string of the read-only data. */
std::vector<UiRecord> collect_rodata_strings(const std::vector<uint8_t> &elf_bytes,
                                             const ElfSection &rodata) {
    if (static_cast<uint64_t>(rodata.offset) + rodata.size > elf_bytes.size()) {
        throw std::runtime_error("Invalid .rodata bounds");
    }
    std::span<const uint8_t> rod(elf_bytes.data() + rodata.offset, rodata.size);
    std::vector<UiRecord> out;
    size_t i = 0;
    while (i < rod.size()) {
        std::optional<size_t> end = string_end_at(rod, i);
        if (!end) {
            ++i;
            continue;
        }
        std::string text(reinterpret_cast<const char *>(&rod[i]), *end - i);
        out.push_back(UiRecord{kKindString,
                               hex_name("string/en/", rodata.addr + static_cast<uint32_t>(i)),
                               encode_string_table({text})});
        i = *end + 1;
    }
    return out;
}

/** Builds the string record of one language, or returns none when its table is all zero. */
std::optional<UiRecord> build_language(const Elf &elf, const SymbolIndex &index, const char *lang) {
    auto [addr, size] = index.tables.at(lang);
    auto view = elf.view(addr, size);
    std::vector<uint32_t> ptrs;
    for (size_t i = 0; i + kWordBytes <= view.size(); i += kWordBytes) {
        ptrs.push_back(read_u32_le(&view[i]));
    }
    if (std::all_of(ptrs.begin(), ptrs.end(), [](uint32_t p) { return p == 0; })) {
        return std::nullopt;
    }
    std::vector<std::string> strings;
    strings.reserve(ptrs.size());
    for (uint32_t p : ptrs) {
        strings.push_back(elf.string_at(p));
    }
    return UiRecord{kKindString, std::string("language/") + lang, encode_string_table(strings)};
}

/** Builds the string records of the program: the rodata strings or the language tables. */
std::vector<UiRecord> collect_strings(const Elf &elf, const std::vector<uint8_t> &elf_bytes,
                                      const std::string &version, const SymbolIndex &index) {
    const ElfSection *rodata = elf.section(".rodata");
    if (!rodata) {
        throw std::runtime_error("Missing ELF read-only data");
    }
    if (version == "us-1.1") {
        return collect_rodata_strings(elf_bytes, *rodata);
    }
    std::vector<UiRecord> out;
    for (const char *lang : kLanguages) {
        if (auto record = build_language(elf, index, lang)) {
            out.push_back(std::move(*record));
        }
    }
    return out;
}

/** Builds the record of a static layout and the widget table that follows its header. */
UiRecord build_layout(const Elf &elf, const SymbolIndex &index, const SymRow &s) {
    if (s.size != kLayoutHeaderBytes) {
        throw std::runtime_error("Unexpected static layout header");
    }
    auto hdr = elf.view(s.addr, s.size);
    uint32_t waddr = s.addr + s.size;
    std::vector<uint8_t> payload(hdr.begin(), hdr.end());
    std::span<const uint8_t> witems;
    if (s.name.find("_menu") != std::string::npos) {
        if (auto it = index.items_at.find(waddr); it != index.items_at.end()) {
            witems = elf.view(waddr, it->second);
        }
    }
    append_bytes(payload, encode_widget_table(witems));
    return UiRecord{kKindLayout, hex_name("layout/" + s.name + "/", s.addr), std::move(payload)};
}

/** Builds the record of an item table with an empty layout header before its widgets. */
UiRecord build_items(const Elf &elf, const SymRow &s) {
    std::vector<uint8_t> payload(kLayoutHeaderBytes, 0);
    append_bytes(payload, encode_widget_table(elf.view(s.addr, s.size)));
    return UiRecord{kKindLayout, hex_name("layout/" + s.name + "/", s.addr), std::move(payload)};
}

/** Builds the layout records of every layout and item table in symbol order. */
std::vector<UiRecord> collect_layouts(const Elf &elf, const SymbolIndex &index,
                                      const std::vector<SymRow> &symbols) {
    std::vector<UiRecord> out;
    for (const auto &s : symbols) {
        if (s.kind == "layout") {
            out.push_back(build_layout(elf, index, s));
        } else if (s.kind == "items") {
            out.push_back(build_items(elf, s));
        }
    }
    return out;
}

/** Moves the records of a list to the end of another list. */
void append_records(std::vector<UiRecord> &out, std::vector<UiRecord> &&more) {
    out.insert(out.end(), std::make_move_iterator(more.begin()),
               std::make_move_iterator(more.end()));
}

/** Builds the font, string and layout records of a program from its symbol rows. */
std::vector<UiRecord> extract_program_assets(const std::vector<uint8_t> &elf_bytes,
                                             const std::string &version,
                                             const fs::path &symbols_path) {
    Elf elf(elf_bytes);
    if (!elf.section(".rodata")) {
        throw std::runtime_error("Missing ELF read-only data");
    }
    const std::vector<SymRow> symbols = read_symbol_rows(symbols_path, version);
    const SymbolIndex index = index_symbols(symbols);
    std::vector<UiRecord> out = collect_fonts(elf, index);
    append_records(out, collect_strings(elf, elf_bytes, version, index));
    append_records(out, collect_layouts(elf, index, symbols));
    return out;
}

/** Reads the three header lines of a QPM texture and moves the position past them. */
std::array<std::string, kQpmLineCount> read_qpm_lines(std::span<const uint8_t> data, size_t &pos) {
    size_t scan_limit = std::min<size_t>(data.size(), kQpmScanBytes);
    std::array<std::string, kQpmLineCount> lines;
    for (std::string &line : lines) {
        size_t nl = pos;
        while (nl < scan_limit && data[nl] != '\n') {
            ++nl;
        }
        if (nl >= scan_limit) {
            throw std::runtime_error("Truncated QPM header");
        }
        line.assign(reinterpret_cast<const char *>(&data[pos]), nl - pos);
        pos = nl + 1;
    }
    return lines;
}

/** True when the text is one to the given count of decimal digits. */
bool only_decimal(const std::string &s, size_t max_len) {
    return !s.empty() && s.size() <= max_len &&
           std::all_of(s.begin(), s.end(), [](unsigned char c) { return c >= '0' && c <= '9'; });
}

/** Reads the width and height of the dimensions line. Throws on any other shape. */
void parse_qpm_dimensions(const std::string &line, QpmHeader &header) {
    std::istringstream ds(line);
    std::string w_str, h_str, extra;
    if (!(ds >> w_str >> h_str) || (ds >> extra)) {
        throw std::runtime_error(kBadQpmHeader);
    }
    if (!only_decimal(w_str, kQpmDimensionDigits) || !only_decimal(h_str, kQpmDimensionDigits)) {
        throw std::runtime_error(kBadQpmHeader);
    }
    header.width = static_cast<uint32_t>(std::stoul(w_str));
    header.height = static_cast<uint32_t>(std::stoul(h_str));
    const bool bad_width = header.width == 0 || header.width > kQpmMaxDimension;
    const bool bad_height = header.height == 0 || header.height > kQpmMaxDimension;
    if (bad_width || bad_height) {
        throw std::runtime_error("QPM dimensions exceed archive limits");
    }
}

/** Splits the options line at its blanks. */
std::vector<std::string> split_words(const std::string &line) {
    std::istringstream ls(line);
    std::vector<std::string> words;
    std::string tok;
    while (ls >> tok) {
        words.push_back(tok);
    }
    return words;
}

/** Reads the level and color counts from the options line of a texture of the given type. */
void parse_qpm_options(const std::string &magic, const std::vector<std::string> &opts,
                       QpmHeader &header) {
    if (magic == "Q6") {
        if (opts.size() != 1 || opts[0] != kHeaderTerminator) {
            throw std::runtime_error("Invalid Q6 header");
        }
        return;
    }
    size_t want_len = (magic == "M8") ? kQpmMippedOptions : kQpmIndexedOptions;
    const bool malformed =
        opts.size() != want_len || opts[0] != kHeaderTerminator || opts[1] != "v";
    if (malformed || opts[2] != std::to_string(kQpmPaletteColors)) {
        throw std::runtime_error("Invalid indexed QPM header");
    }
    header.colors = kQpmPaletteColors;
    if (magic != "M8") {
        return;
    }
    if (!only_decimal(opts[kQpmLevelOption], kQpmLevelDigits)) {
        throw std::runtime_error("Invalid M8 level count");
    }
    header.levels = static_cast<uint32_t>(std::stoul(opts[kQpmLevelOption]));
}

/** Parses and checks the three header lines of a QPM texture. */
QpmHeader parse_qpm_header(std::span<const uint8_t> data) {
    QpmHeader header;
    const auto lines = read_qpm_lines(data, header.pixel_offset);
    const std::string &magic = lines[0];
    if (magic != "Q8" && magic != "M8" && magic != "Q6") {
        throw std::runtime_error(kBadQpmHeader);
    }
    parse_qpm_dimensions(lines[1], header);
    parse_qpm_options(magic, split_words(lines[2]), header);
    if (header.levels == 0 ||
        header.levels > bit_length_u32(std::min(header.width, header.height))) {
        throw std::runtime_error("QPM mip levels exceed the image");
    }
    return header;
}

/** The byte count of the palette and every mip level that the header promises. */
size_t qpm_expected_bytes(const QpmHeader &header) {
    size_t expected = static_cast<size_t>(kQpmPaletteEntryBytes) * header.colors;
    const uint32_t pixel_bytes = header.colors ? 1u : kQpmDirectPixelBytes;
    for (uint32_t i = 0; i < header.levels; ++i) {
        expected += static_cast<size_t>(header.width >> i) *
                    static_cast<size_t>(header.height >> i) * pixel_bytes;
    }
    return expected;
}

/** Reads one directory entry of a P4CK pack and checks that its extent lies in the pack. */
PackEntry parse_pack_entry(const uint8_t *rec, uint32_t start) {
    const void *nul = std::memchr(rec, 0, kPackNameBytes);
    PackEntry entry{};
    entry.offset = read_u32_le(rec + kEntryOffset);
    entry.unpacked = read_u32_le(rec + kEntryUnpacked);
    entry.compressed = read_u32_le(rec + kEntryCompressed);
    entry.stored = entry.compressed ? entry.compressed : entry.unpacked;
    size_t nlen =
        nul ? static_cast<size_t>(static_cast<const uint8_t *>(nul) - rec) : kPackNameBytes;
    const bool unnamed = !nul || nlen == 0;
    const bool overlaps = entry.stored > 0 && entry.offset < kPackHeaderBytes;
    if (unnamed || static_cast<uint64_t>(entry.offset) + entry.stored > start || overlaps) {
        throw std::runtime_error("Invalid P4CK entry");
    }
    entry.name.assign(reinterpret_cast<const char *>(rec), nlen);
    return entry;
}

/** Reads the pack header and returns the start and the length of its directory. */
std::pair<uint32_t, uint32_t> read_pack_directory_extent(const PackReader &read, size_t size) {
    if (size < kPackHeaderBytes) {
        throw std::runtime_error(kBadPackDirectory);
    }
    auto hdr = read(0, kPackHeaderBytes);
    if (hdr.size() != kPackHeaderBytes ||
        std::memcmp(hdr.data(), kPackMagic.data(), kPackMagic.size()) != 0) {
        throw std::runtime_error(kBadPackDirectory);
    }
    uint32_t start = read_u32_le(&hdr[kDirStart]);
    uint32_t length = read_u32_le(&hdr[kDirLength]);
    const bool outside = start < kPackHeaderBytes || static_cast<uint64_t>(start) + length != size;
    const bool misshapen = length > kMaxDirectory || (length % kPackEntryBytes) != 0;
    if (outside || misshapen) {
        throw std::runtime_error(kBadPackDirectory);
    }
    return {start, length};
}

/** Reads and decodes the texture of one pack entry. Names the entry in any failure. */
std::vector<uint8_t> read_pack_texture(const PackReader &read, const PackEntry &entry) {
    auto raw = read(entry.offset, entry.stored);
    if (entry.compressed) {
        raw = inflate_gzip_exact(raw, entry.unpacked);
    }
    try {
        return decode_qpm_texture(raw);
    } catch (const std::exception &err) {
        throw std::runtime_error(entry.name + ": " + err.what());
    }
}

/** Writes the archive: the magic, the record count, then each record with its name and payload. */
void write_archive_file(const fs::path &path, const std::vector<UiRecord> &records) {
    std::vector<uint8_t> header(kArchiveMagic.begin(), kArchiveMagic.end());
    append_u32_le(header, static_cast<uint32_t>(records.size()));
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char *>(header.data()),
              static_cast<std::streamsize>(header.size()));
    for (const auto &r : records) {
        std::vector<uint8_t> meta;
        append_u32_le(meta, r.kind);
        append_u32_le(meta, static_cast<uint32_t>(r.name.size()));
        append_u32_le(meta, static_cast<uint32_t>(r.payload.size()));
        out.write(reinterpret_cast<const char *>(meta.data()),
                  static_cast<std::streamsize>(meta.size()));
        out.write(r.name.data(), static_cast<std::streamsize>(r.name.size()));
        out.write(reinterpret_cast<const char *>(r.payload.data()),
                  static_cast<std::streamsize>(r.payload.size()));
    }
}

/** Removes a scratch folder when it goes out of scope. */
struct ScratchDir {
    fs::path dir;
    /** Deletes the folder and what it holds, ignoring any failure. */
    ~ScratchDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

/** A disc image opened for reading, with the CHD image that backs the reader when there is one. */
struct DiscImage {
    std::unique_ptr<chd::Image> chd;
    std::unique_ptr<IsoReader> iso;
};

/** Opens a CHD, cue or raw disc image. */
DiscImage open_disc_image(const fs::path &disc_path) {
    DiscImage disc;
    std::string ext = to_lower_ascii(disc_path.extension().string());
    if (ext == ".chd") {
        disc.chd = std::make_unique<chd::Image>(disc_path);
        if (!disc.chd->prepare()) {
            throw std::runtime_error("Invalid CHD image: " + disc_path.string());
        }
        disc.iso = std::make_unique<IsoReader>(*disc.chd);
        return disc;
    }
    fs::path source = (ext == ".cue") ? resolve_cue_bin(disc_path) : disc_path;
    disc.iso = std::make_unique<IsoReader>(source);
    return disc;
}

/** The start sector and the byte size of a disc file. */
using DiscExtent = std::pair<uint32_t, uint32_t>;

/** Maps the upper case path of every disc file to its extent. Throws on a duplicate path. */
std::map<std::string, DiscExtent> disc_entries(const IsoReader &iso) {
    std::map<std::string, DiscExtent> entries;
    for (const auto &f : iso.files()) {
        if (!entries.emplace(to_upper_ascii(f.path), DiscExtent{f.lba, f.size}).second) {
            throw std::runtime_error("Duplicate ISO file names");
        }
    }
    return entries;
}

/** The version id and the bytes of the boot program on a disc. */
struct DiscProgram {
    std::string version;
    std::vector<uint8_t> elf;
};

/** Finds the boot program of the disc that the version registry knows. Throws when none is. */
DiscProgram find_disc_program(IsoReader &iso, const std::map<std::string, DiscExtent> &entries,
                              const std::vector<VersionInfo> &versions) {
    for (const auto &v : versions) {
        auto it = entries.find(v.disc_id);
        if (it == entries.end() || it->second.second != v.elf_size) {
            continue;
        }
        auto candidate = iso.read_extent(it->second.first, it->second.second);
        const auto *matched =
            detect_version_by_sha256(versions, sha256_hex(candidate.data(), candidate.size()));
        if (matched) {
            return DiscProgram{matched->id, std::move(candidate)};
        }
    }
    throw std::runtime_error("Disc boot ELF does not match the version registry");
}

/** Reads a byte range of a pack file from the disc extent that holds it. */
std::vector<uint8_t> read_pak_range(IsoReader &iso, const DiscExtent &extent, size_t offset,
                                    size_t length) {
    if (offset + length > extent.second) {
        throw std::runtime_error("PAK read exceeds its ISO extent");
    }
    uint32_t block = static_cast<uint32_t>(offset / kIsoSectorBytes);
    uint32_t local = static_cast<uint32_t>(offset % kIsoSectorBytes);
    auto raw = iso.read_extent(extent.first + block, local + static_cast<uint32_t>(length));
    return std::vector<uint8_t>(raw.begin() + static_cast<std::ptrdiff_t>(local), raw.end());
}

/** Adds a texture record for every texture of every pack file and ticks off the font textures. */
void append_pack_records(IsoReader &iso, const std::map<std::string, DiscExtent> &entries,
                         std::set<std::string> &font_textures, std::vector<UiRecord> &records) {
    for (const auto &[path, extent] : entries) {
        if (!path.ends_with(".PAK")) {
            continue;
        }
        PackReader reader = [&iso, pak = extent](size_t offset, size_t length) {
            return read_pak_range(iso, pak, offset, length);
        };
        std::string lower_path = to_lower_ascii(path);
        for (auto &[name, pixels] : extract_pack_textures(reader, extent.second)) {
            font_textures.erase(name);
            records.push_back(UiRecord{kKindTexture, lower_path + "/" + name, std::move(pixels)});
        }
    }
}

/** The pack paths of the textures that every UI archive must hold for its fonts. */
std::set<std::string> font_texture_paths() {
    std::set<std::string> names;
    for (const FontName &font : kFonts) {
        names.insert(std::string("textures/misc/") + font.texture + kQpmExtension);
    }
    return names;
}

/** Throws unless the archive output path has the archive suffix and differs from the disc. */
void check_output_path(const fs::path &disc_path, const fs::path &output_path) {
    if (output_path.extension() != ".tsui") {
        throw std::runtime_error("Archive output must use the ignored .tsui suffix");
    }
    if (fs::weakly_canonical(output_path) == fs::weakly_canonical(disc_path)) {
        throw std::runtime_error("Archive output must differ from the input image");
    }
}

} // namespace

std::vector<uint8_t> decode_qpm_texture(std::span<const uint8_t> data) {
    const QpmHeader header = parse_qpm_header(data);
    if (data.size() - header.pixel_offset != qpm_expected_bytes(header)) {
        throw std::runtime_error("QPM pixel or CLUT length differs from header");
    }
    std::vector<uint8_t> out;
    out.reserve(kQpmOutputHeaderBytes + data.size() - header.pixel_offset);
    append_u32_le(out, header.width);
    append_u32_le(out, header.height);
    append_u32_le(out, header.levels);
    append_u32_le(out, header.colors);
    out.insert(out.end(), data.begin() + static_cast<std::ptrdiff_t>(header.pixel_offset),
               data.end());
    return out;
}

std::vector<std::pair<std::string, std::vector<uint8_t>>>
extract_pack_textures(const PackReader &read, size_t size) {
    auto [start, length] = read_pack_directory_extent(read, size);
    auto directory = read(start, length);
    std::set<std::string> seen;
    std::vector<std::pair<std::string, std::vector<uint8_t>>> out;
    for (size_t off = 0; off < directory.size(); off += kPackEntryBytes) {
        PackEntry entry = parse_pack_entry(&directory[off], start);
        if (!entry.name.ends_with(kQpmExtension) || entry.unpacked == 0) {
            continue;
        }
        if (!seen.insert(entry.name).second || entry.unpacked > kMaxEntry ||
            entry.stored > kMaxEntry) {
            throw std::runtime_error("Invalid P4CK texture entry");
        }
        out.emplace_back(entry.name, read_pack_texture(read, entry));
    }
    return out;
}

size_t write_ui_archive(const fs::path &disc_path, const fs::path &output_path,
                        const std::optional<std::string> &expected_version,
                        const fs::path &data_dir) {
    check_output_path(disc_path, output_path);
    fs::path parent = fs::absolute(output_path).parent_path();
    fs::create_directories(parent);
    fs::path scratch = parent / (".tsui-tmp-" + std::to_string(std::random_device{}()));
    fs::create_directories(scratch);
    ScratchDir cleanup{scratch};

    DiscImage disc = open_disc_image(disc_path);
    IsoReader &iso = *disc.iso;
    const auto entries = disc_entries(iso);
    DiscProgram program =
        find_disc_program(iso, entries, load_versions(data_dir / "versions.json"));
    if (expected_version && *expected_version != program.version) {
        throw std::runtime_error("Expected " + *expected_version + " disc. Found " +
                                 program.version);
    }

    auto records =
        extract_program_assets(program.elf, program.version, data_dir / "ui_symbols.tsv");
    if (!entries.count("PAK/MISC.PAK")) {
        throw std::runtime_error("Missing UI texture bank PAK/MISC.PAK");
    }
    std::set<std::string> font_textures = font_texture_paths();
    append_pack_records(iso, entries, font_textures, records);
    if (!font_textures.empty()) {
        throw std::runtime_error("Missing UI font texture " + *font_textures.begin());
    }

    fs::path temp = scratch / output_path.filename();
    write_archive_file(temp, records);
    fs::rename(temp, output_path);
    return records.size();
}

} // namespace df
