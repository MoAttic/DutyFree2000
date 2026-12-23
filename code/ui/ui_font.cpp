// SPDX-License-Identifier: GPL-3.0-or-later
// The canonical game font: kerning, text measure, the QPM atlas decoder and the loader that reads
// the font tables out of the guest's RAM.
#include "ui_font.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <sstream>
#include <string>
#include <utility>

namespace dfs::ui {
namespace {
constexpr unsigned kFirstChar = 32;
constexpr size_t kHeaderLimit = 128;
constexpr int kHeaderLines = 3;
constexpr int kMaxImageSide = 1024;
constexpr size_t kBytesPerTexel = 4;
constexpr int kMaxPaletteColors = 256;
constexpr size_t kPackHeaderBytes = 12;
constexpr size_t kPackRecordBytes = 60;
constexpr size_t kPackNameBytes = 48;
constexpr uint32_t kPackDirectoryMax = 8u * 1024u * 1024u;
constexpr uint32_t kPackEntryMax = 4u * 1024u * 1024u;
constexpr int kMaxFontIndex = 5;
constexpr size_t kFontRecordBytes = 24;
constexpr size_t kGlyphRecordBytes = 10;
constexpr int kMaxLineHeight = 64;
constexpr uint32_t kRamMask = 0x1FFFFFFFu;
constexpr unsigned kBitsPerByte = 8;
constexpr size_t kWordBytes = 4;
constexpr size_t kPackMagicBytes = 4;
constexpr int kMaxChannelValue = 255;
constexpr size_t kPackEntryFields = 3;
constexpr size_t kGlyphX2At = 4;
constexpr size_t kGlyphY2At = 6;
constexpr size_t kGlyphYOffsetAt = 8;
constexpr size_t kFontExtraAt = 4;
constexpr size_t kFontGridAt = 8;
constexpr size_t kFontHeightAt = 12;

/** The offset, unpacked size and packed size of one pack entry. */
using PackEntry = std::array<uint32_t, kPackEntryFields>;

/** Reads a little endian 16 bit value. */
uint16_t rd16(const uint8_t *p) {
    return static_cast<uint16_t>(uint16_t(p[0]) | (uint16_t(p[1]) << kBitsPerByte));
}

/** Reads a little endian 32 bit value. */
uint32_t rd32(const uint8_t *p) {
    uint32_t value = 0;
    for (size_t i = kWordBytes; i-- > 0;) {
        value = (value << kBitsPerByte) | p[i];
    }
    return value;
}

/** Maps a guest address to a RAM offset and checks that len bytes fit there. */
bool ram_range(size_t ram_size, uint32_t addr, size_t len, uint32_t &off) {
    off = addr & kRamMask;
    return off <= ram_size && len <= ram_size - off;
}

/** The font installed for the menu, empty until one loads. */
std::optional<GameFont> &installed_font() {
    static std::optional<GameFont> font;
    return font;
}

/** The count of installs and removals of the font. */
uint64_t &generation_counter() {
    static uint64_t generation = 0;
    return generation;
}

/** The three text lines at the top of a QPM image and the offset where the pixels start. */
struct QpmHeader {
    std::array<std::string, kHeaderLines> lines;
    size_t pixel_offset = 0;
};

/** Reads the three header lines of a QPM image. False when a line is cut off. */
bool read_qpm_header(std::span<const uint8_t> raw, QpmHeader &header) {
    const size_t limit = std::min<size_t>(raw.size(), kHeaderLimit);
    size_t pos = 0;
    for (std::string &line : header.lines) {
        size_t nl = pos;
        while (nl < limit && raw[nl] != '\n') {
            ++nl;
        }
        if (nl >= limit) {
            return false;
        }
        line.assign(reinterpret_cast<const char *>(raw.data() + pos), nl - pos);
        pos = nl + 1;
    }
    header.pixel_offset = pos;
    return true;
}

/** Copies direct RGBA texels out of a Q6 image. False when the bytes run short. */
bool decode_direct(std::span<const uint8_t> raw, size_t pos, std::vector<uint32_t> &rgba) {
    if (raw.size() - pos < rgba.size() * kBytesPerTexel) {
        return false;
    }
    for (size_t i = 0; i < rgba.size(); ++i) {
        rgba[i] = rd32(raw.data() + pos + i * kBytesPerTexel);
    }
    return true;
}

/** Reads the palette size a Q8 or M8 image names on its third line, 256 when it names none. */
std::optional<int> palette_colors(const std::string &line) {
    std::istringstream cs(line);
    int maxval = kMaxChannelValue;
    int colors = kMaxPaletteColors;
    char kind = 'v';
    if (cs >> maxval >> kind >> colors) {
        if (colors <= 0 || colors > kMaxPaletteColors) {
            return std::nullopt;
        }
        return colors;
    }
    return kMaxPaletteColors;
}

/** Expands the palette and index bytes of a Q8 or M8 image. False when the bytes run short. */
bool decode_indexed(std::span<const uint8_t> raw, size_t pos, int colors,
                    std::vector<uint32_t> &rgba) {
    const size_t pal_bytes = static_cast<size_t>(colors) * kBytesPerTexel;
    if (raw.size() - pos < pal_bytes + rgba.size()) {
        return false;
    }
    std::array<uint32_t, kMaxPaletteColors> palette{};
    const uint8_t *pal = raw.data() + pos;
    for (size_t i = 0; i < static_cast<size_t>(colors); ++i) {
        palette[i] = rd32(pal + i * kBytesPerTexel);
    }
    const uint8_t *idx = pal + pal_bytes;
    for (size_t i = 0; i < rgba.size(); ++i) {
        rgba[i] = palette[idx[i]];
    }
    return true;
}

/** Reads one pack directory record and returns the entry's offset and size when its name matches.
 */
std::optional<PackEntry> match_pack_record(const uint8_t *rec, std::string_view name) {
    const void *nul = std::memchr(rec, 0, kPackNameBytes);
    const size_t nlen = nul != nullptr
                            ? static_cast<size_t>(static_cast<const uint8_t *>(nul) - rec)
                            : kPackNameBytes;
    if (std::string_view(reinterpret_cast<const char *>(rec), nlen) != name) {
        return std::nullopt;
    }
    return PackEntry{rd32(rec + kPackNameBytes), rd32(rec + kPackNameBytes + kWordBytes),
                     rd32(rec + kPackNameBytes + 2 * kWordBytes)};
}

/** Reads the glyph rectangles of the font from the 96 entry table in RAM. */
void read_glyphs(const uint8_t *entries, GameFont &font) {
    for (size_t i = 0; i < GameFont::kGlyphCount; ++i) {
        const uint8_t *g = entries + i * kGlyphRecordBytes;
        const uint16_t x1 = rd16(g + 0);
        const uint16_t y1 = rd16(g + 2);
        const uint16_t x2 = rd16(g + kGlyphX2At);
        const uint16_t y2 = rd16(g + kGlyphY2At);
        const auto yoff = static_cast<int8_t>(g[kGlyphYOffsetAt]);
        // Match textReset() in text/text.c: raw ELF FontChar stores inclusive (x1, y1, x2, y2).
        const auto gw = static_cast<uint16_t>((x2 >= x1 && x2 < font.width) ? x2 - x1 + 1 : 0);
        const auto gh = static_cast<uint16_t>((y2 >= y1 && y2 < font.height) ? y2 - y1 + 1 : 0);
        if (gw > 0 && gh > 0 && x1 + gw <= font.width && y1 + gh <= font.height) {
            font.glyphs[i] = {x1, y1, gw, gh, yoff};
        }
    }
}

/** Reads the kerning tables when both are present in RAM. */
void read_kerning(const uint8_t *ram, size_t ram_size, uint32_t extra_addr, uint32_t grid_addr,
                  GameFont &font) {
    uint32_t extra_off = 0;
    uint32_t grid_off = 0;
    if (extra_addr == 0 || grid_addr == 0 ||
        !ram_range(ram_size, extra_addr, font.extra.size() * kWordBytes, extra_off) ||
        !ram_range(ram_size, grid_addr, font.grid.size() * kWordBytes, grid_off)) {
        return;
    }
    for (size_t i = 0; i < font.extra.size(); ++i) {
        font.extra[i] = static_cast<int32_t>(rd32(ram + extra_off + i * kWordBytes));
    }
    for (size_t i = 0; i < font.grid.size(); ++i) {
        font.grid[i] = static_cast<int32_t>(rd32(ram + grid_off + i * kWordBytes));
    }
    font.has_kerning = true;
}

/** The directory of a P4CK pack: where it starts in the file and its raw records. */
struct PackDirectory {
    uint32_t start = 0;
    std::vector<uint8_t> records;
};

/** Reads and checks the pack header, then loads the directory. False when either is unsafe. */
bool read_pack_directory(const PakReader &read, uint64_t pak_size, PackDirectory &directory) {
    if (!read || pak_size < kPackHeaderBytes) {
        return false;
    }
    std::array<uint8_t, kPackHeaderBytes> hdr{};
    if (!read(0, hdr.data(), hdr.size()) || std::memcmp(hdr.data(), "P4CK", kPackMagicBytes) != 0) {
        return false;
    }
    const uint32_t start = rd32(hdr.data() + kWordBytes);
    const uint32_t length = rd32(hdr.data() + 2 * kWordBytes);
    if (start < kPackHeaderBytes || uint64_t(start) + length > pak_size || length == 0 ||
        length > kPackDirectoryMax || (length % kPackRecordBytes) != 0) {
        return false;
    }
    directory.start = start;
    directory.records.resize(length);
    return read(start, directory.records.data(), directory.records.size());
}

/** Reads the bytes of an uncompressed pack entry that lies inside the data before the directory. */
bool read_pack_entry(const PakReader &read, const PackEntry &entry, uint32_t directory_start,
                     std::vector<uint8_t> &out) {
    const uint32_t eoff = entry[0];
    const uint32_t unpacked = entry[1];
    const uint32_t compressed = entry[2];
    if (compressed != 0 || unpacked == 0 || unpacked > kPackEntryMax || eoff < kPackHeaderBytes ||
        uint64_t(eoff) + unpacked > directory_start) {
        return false;
    }
    out.resize(unpacked);
    return read(eoff, out.data(), out.size());
}
} // namespace

int GameFont::kerning(char first, char next) const {
    if (!has_kerning) {
        return 0;
    }
    const unsigned f = static_cast<unsigned char>(first) - kFirstChar;
    if (f >= kGlyphCount) {
        return 0;
    }
    int offset = extra[f * kWordsPerGlyph + 2];
    const unsigned n = static_cast<unsigned char>(next) - kFirstChar;
    if (n < kGlyphCount) {
        const int row = extra[f * kWordsPerGlyph + 1];
        const int col = extra[n * kWordsPerGlyph + 0];
        const int idx = row * static_cast<int>(kKerningClasses) + col;
        if (idx >= 0 && static_cast<size_t>(idx) < grid.size()) {
            offset += grid[static_cast<size_t>(idx)];
        }
    }
    return offset;
}

int GameFont::measure_width(std::string_view text) const {
    int total = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        const unsigned idx = static_cast<unsigned char>(text[i]) - kFirstChar;
        if (idx >= kGlyphCount) {
            continue;
        }
        int adv = glyphs[idx].w;
        if (text[i] != ' ' && i + 1 < text.size()) {
            adv += kerning(text[i], text[i + 1]);
        }
        total += std::max(1, adv);
    }
    return total;
}

bool decode_qpm_rgba(std::span<const uint8_t> raw, int &width, int &height,
                     std::vector<uint32_t> &rgba) {
    QpmHeader header;
    if (!read_qpm_header(raw, header)) {
        return false;
    }
    const std::string &kind = header.lines[0];
    if (kind != "Q8" && kind != "M8" && kind != "Q6") {
        return false;
    }
    std::istringstream ds(header.lines[1]);
    int w = 0;
    int h = 0;
    if (!(ds >> w >> h) || w <= 0 || h <= 0 || w > kMaxImageSide || h > kMaxImageSide) {
        return false;
    }
    rgba.resize(static_cast<size_t>(w) * static_cast<size_t>(h));
    if (kind == "Q6") {
        if (!decode_direct(raw, header.pixel_offset, rgba)) {
            return false;
        }
    } else {
        const auto colors = palette_colors(header.lines[2]);
        if (!colors || !decode_indexed(raw, header.pixel_offset, *colors, rgba)) {
            return false;
        }
    }
    width = w;
    height = h;
    return true;
}

bool extract_p4ck_entry(const PakReader &read, uint64_t pak_size, std::string_view name,
                        std::vector<uint8_t> &out) {
    PackDirectory directory;
    if (!read_pack_directory(read, pak_size, directory)) {
        return false;
    }
    for (size_t off = 0; off < directory.records.size(); off += kPackRecordBytes) {
        const auto entry = match_pack_record(directory.records.data() + off, name);
        if (entry) {
            return read_pack_entry(read, *entry, directory.start, out);
        }
    }
    return false;
}

bool load_game_font_from_ram(const GuestFontTables &tables, int font_index,
                             std::span<const uint8_t> qpm_raw, GameFont &out) {
    const uint8_t *ram = tables.ram;
    const size_t ram_size = tables.ram_size;
    if (ram == nullptr || font_index < 0 || font_index >= kMaxFontIndex) {
        return false;
    }
    uint32_t font_off = 0;
    if (!ram_range(ram_size, tables.fonts_addr + uint32_t(font_index) * uint32_t(kFontRecordBytes),
                   kFontRecordBytes, font_off)) {
        return false;
    }
    const uint8_t *f = ram + font_off;
    const uint32_t entries_addr = rd32(f);
    const uint32_t extra_addr = rd32(f + kFontExtraAt);
    const uint32_t grid_addr = rd32(f + kFontGridAt);
    const auto height = static_cast<int32_t>(rd32(f + kFontHeightAt));
    uint32_t entries_off = 0;
    if (height <= 0 || height > kMaxLineHeight ||
        !ram_range(ram_size, entries_addr, GameFont::kGlyphCount * kGlyphRecordBytes,
                   entries_off)) {
        return false;
    }
    GameFont loaded;
    loaded.line_height = height;
    if (!decode_qpm_rgba(qpm_raw, loaded.width, loaded.height, loaded.pixels)) {
        return false;
    }
    read_glyphs(ram + entries_off, loaded);
    read_kerning(ram, ram_size, extra_addr, grid_addr, loaded);
    out = std::move(loaded);
    return out.valid();
}

uint64_t game_font_generation() {
    return generation_counter();
}

void set_game_font(GameFont font) {
    ++generation_counter();
    if (font.valid()) {
        installed_font() = std::move(font);
    } else {
        installed_font().reset();
    }
}

const GameFont *game_font() {
    const auto &font = installed_font();
    return font && font->valid() ? &*font : nullptr;
}

void clear_game_font() {
    ++generation_counter();
    installed_font().reset();
}

} // namespace dfs::ui
