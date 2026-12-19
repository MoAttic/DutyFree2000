// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui_font.h"
#include <algorithm>
#include <cstring>
#include <optional>
#include <sstream>
#include <string>

namespace dfs::ui {
namespace {

uint16_t rd16(const uint8_t *p) {
    return uint16_t(p[0]) | (uint16_t(p[1]) << 8);
}

uint32_t rd32(const uint8_t *p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

bool ram_range(size_t ram_size, uint32_t addr, size_t len, uint32_t &off) {
    off = addr & 0x1FFFFFFFu;
    return off <= ram_size && len <= ram_size - off;
}

std::optional<GameFont> g_game_font;

} // namespace

int GameFont::kerning(char first, char next) const {
    if (!has_kerning)
        return 0;
    const unsigned f = static_cast<unsigned char>(first) - 32u;
    if (f >= 96u)
        return 0;
    int offset = extra[f * 3 + 2];
    const unsigned n = static_cast<unsigned char>(next) - 32u;
    if (n < 96u) {
        const int row = extra[f * 3 + 1];
        const int col = extra[n * 3 + 0];
        const int idx = row * 11 + col;
        if (idx >= 0 && idx < 121)
            offset += grid[size_t(idx)];
    }
    return offset;
}

int GameFont::measure_width(std::string_view text) const {
    int total = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        const unsigned idx = static_cast<unsigned char>(text[i]) - 32u;
        if (idx >= 96u)
            continue;
        const auto &g = glyphs[idx];
        int adv = g.w;
        if (text[i] != ' ' && i + 1 < text.size())
            adv += kerning(text[i], text[i + 1]);
        total += std::max(1, adv);
    }
    return total;
}

bool decode_qpm_rgba(std::span<const uint8_t> raw, int &width, int &height,
                     std::vector<uint32_t> &rgba) {
    const size_t limit = std::min<size_t>(raw.size(), 128);
    std::string lines[3];
    size_t pos = 0;
    for (int k = 0; k < 3; ++k) {
        size_t nl = pos;
        while (nl < limit && raw[nl] != '\n')
            ++nl;
        if (nl >= limit)
            return false;
        lines[k].assign(reinterpret_cast<const char *>(raw.data() + pos), nl - pos);
        pos = nl + 1;
    }
    if (lines[0] != "Q8" && lines[0] != "M8" && lines[0] != "Q6")
        return false;
    std::istringstream ds(lines[1]);
    int w = 0, h = 0;
    if (!(ds >> w >> h) || w <= 0 || h <= 0 || w > 1024 || h > 1024)
        return false;

    const size_t pixel_count = size_t(w) * size_t(h);
    rgba.resize(pixel_count);
    if (lines[0] == "Q6") {
        if (raw.size() - pos < pixel_count * 4)
            return false;
        for (size_t i = 0; i < pixel_count; ++i) {
            const uint8_t *p = raw.data() + pos + i * 4;
            rgba[i] = uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) |
                      (uint32_t(p[3]) << 24);
        }
    } else {
        int maxval = 255, colors = 256;
        char kind = 'v';
        {
            std::istringstream cs(lines[2]);
            if (cs >> maxval >> kind >> colors) {
                if (colors <= 0 || colors > 256)
                    return false;
            } else {
                colors = 256;
            }
        }
        const size_t pal_bytes = size_t(colors) * 4u;
        if (raw.size() - pos < pal_bytes + pixel_count)
            return false;
        uint32_t palette[256]{};
        const uint8_t *pal = raw.data() + pos;
        for (int i = 0; i < colors; ++i) {
            const uint8_t *p = pal + i * 4;
            palette[i] = uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) |
                         (uint32_t(p[3]) << 24);
        }
        const uint8_t *idx = pal + pal_bytes;
        for (size_t i = 0; i < pixel_count; ++i)
            rgba[i] = palette[idx[i]];
    }
    width = w;
    height = h;
    return true;
}

bool extract_p4ck_entry(const PakReader &read, uint64_t pak_size, std::string_view name,
                        std::vector<uint8_t> &out) {
    if (!read || pak_size < 12)
        return false;
    uint8_t hdr[12];
    if (!read(0, hdr, sizeof(hdr)) || std::memcmp(hdr, "P4CK", 4) != 0)
        return false;
    const uint32_t start = rd32(hdr + 4);
    const uint32_t length = rd32(hdr + 8);
    if (start < 12 || uint64_t(start) + length > pak_size || length == 0 ||
        length > 8u * 1024u * 1024u || (length % 60) != 0)
        return false;
    std::vector<uint8_t> dir(length);
    if (!read(start, dir.data(), dir.size()))
        return false;
    for (size_t off = 0; off < dir.size(); off += 60) {
        const uint8_t *rec = dir.data() + off;
        const void *nul = std::memchr(rec, 0, 48);
        const size_t nlen = nul ? size_t(static_cast<const uint8_t *>(nul) - rec) : 48;
        if (std::string_view(reinterpret_cast<const char *>(rec), nlen) != name)
            continue;
        const uint32_t eoff = rd32(rec + 48);
        const uint32_t unpacked = rd32(rec + 52);
        const uint32_t compressed = rd32(rec + 56);
        if (compressed != 0 || unpacked == 0 || unpacked > 4u * 1024u * 1024u || eoff < 12 ||
            uint64_t(eoff) + unpacked > start)
            return false;
        out.resize(unpacked);
        return read(eoff, out.data(), out.size());
    }
    return false;
}

bool load_game_font_from_ram(const uint8_t *ram, size_t ram_size, uint32_t fonts_addr,
                             int font_index, std::span<const uint8_t> qpm_raw, GameFont &out) {
    if (!ram || font_index < 0 || font_index >= 5)
        return false;
    uint32_t font_off = 0;
    if (!ram_range(ram_size, fonts_addr + uint32_t(font_index) * 24u, 24, font_off))
        return false;
    const uint8_t *f = ram + font_off;
    const uint32_t entries_addr = rd32(f + 0);
    const uint32_t extra_addr = rd32(f + 4);
    const uint32_t grid_addr = rd32(f + 8);
    const int32_t height = static_cast<int32_t>(rd32(f + 12));
    if (height <= 0 || height > 64)
        return false;

    uint32_t entries_off = 0;
    if (!ram_range(ram_size, entries_addr, 96u * 10u, entries_off))
        return false;

    GameFont loaded;
    loaded.line_height = height;
    if (!decode_qpm_rgba(qpm_raw, loaded.width, loaded.height, loaded.pixels))
        return false;

    for (size_t i = 0; i < 96; ++i) {
        const uint8_t *g = ram + entries_off + i * 10;
        const uint16_t x1 = rd16(g + 0);
        const uint16_t y1 = rd16(g + 2);
        const uint16_t x2 = rd16(g + 4);
        const uint16_t y2 = rd16(g + 6);
        const int8_t yoff = static_cast<int8_t>(g[8]);
        // Match textReset() in text/text.c: raw ELF FontChar stores inclusive (x1, y1, x2, y2).
        const uint16_t gw = (x2 >= x1 && x2 < loaded.width) ? uint16_t(x2 - x1 + 1) : 0;
        const uint16_t gh = (y2 >= y1 && y2 < loaded.height) ? uint16_t(y2 - y1 + 1) : 0;
        if (gw > 0 && gh > 0 && x1 + gw <= loaded.width && y1 + gh <= loaded.height) {
            loaded.glyphs[i] = {x1, y1, gw, gh, yoff};
        }
    }

    uint32_t extra_off = 0, grid_off = 0;
    if (extra_addr && grid_addr &&
        ram_range(ram_size, extra_addr, loaded.extra.size() * 4, extra_off) &&
        ram_range(ram_size, grid_addr, loaded.grid.size() * 4, grid_off)) {
        for (size_t i = 0; i < loaded.extra.size(); ++i)
            loaded.extra[i] = static_cast<int32_t>(rd32(ram + extra_off + i * 4));
        for (size_t i = 0; i < loaded.grid.size(); ++i)
            loaded.grid[i] = static_cast<int32_t>(rd32(ram + grid_off + i * 4));
        loaded.has_kerning = true;
    }

    out = std::move(loaded);
    return out.valid();
}

static uint64_t g_generation = 0;

uint64_t game_font_generation() {
    return g_generation;
}

void set_game_font(GameFont font) {
    ++g_generation;
    if (font.valid())
        g_game_font = std::move(font);
    else
        g_game_font.reset();
}

const GameFont *game_font() {
    return g_game_font && g_game_font->valid() ? &*g_game_font : nullptr;
}

void clear_game_font() {
    ++g_generation;
    g_game_font.reset();
}

} // namespace dfs::ui
