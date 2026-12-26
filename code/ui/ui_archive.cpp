// SPDX-License-Identifier: GPL-3.0-or-later
// Parser of the extractor's TSUI archive: textures, fonts, string tables and layouts.
#include "ui_archive.h"
#include <algorithm>
#include <bit>
#include <exception>
#include <new>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace {
constexpr uint32_t kMaxTextureSide = 4096;
constexpr uint32_t kMaxMipLevels = 13;
constexpr uint32_t kMaxPaletteColors = 256;
constexpr size_t kPaletteEntryBytes = 4;
constexpr size_t kGlyphRecordBytes = 10;
constexpr size_t kTableEntryBytes = 2;
constexpr size_t kStringEntryBytes = 4;
constexpr size_t kWidgetRecordBytes = 22;
constexpr size_t kAssetRecordBytes = 12;
constexpr uint32_t kKindTexture = 1;
constexpr uint32_t kKindFont = 2;
constexpr uint32_t kKindStrings = 3;
constexpr uint32_t kKindLayout = 4;
constexpr unsigned kWordBytes = 4;
constexpr unsigned kHalfBytes = 2;
constexpr unsigned kBitsPerByte = 8;
constexpr size_t kMagicBytes = 4;

/** Thrown inside the parser when the bytes are not a valid archive. */
struct Invalid : std::exception {};

/** A bounds checked cursor over little endian bytes. Every read past the end throws Invalid. */
class Reader {
  public:
    /** Starts at the first byte. */
    explicit Reader(std::span<const uint8_t> bytes) : bytes_(bytes) {}
    /** The bytes not yet read. */
    size_t remaining() const {
        return bytes_.size();
    }
    /** Takes the next count bytes. */
    std::span<const uint8_t> take(size_t count) {
        if (count > remaining()) {
            throw Invalid{};
        }
        auto part = bytes_.first(count);
        bytes_ = bytes_.subspan(count);
        return part;
    }
    /** Reads a little endian unsigned value of one to four bytes. */
    uint32_t integer(unsigned width = kWordBytes) {
        uint32_t value = 0;
        const auto part = take(width);
        for (unsigned i = 0; i < width; ++i) {
            value |= uint32_t(part[i]) << (i * kBitsPerByte);
        }
        return value;
    }
    /** Reads a little endian signed 32 bit value. */
    int32_t signed_word() {
        return std::bit_cast<int32_t>(integer());
    }
    /** Reads a string of count bytes that holds no zero byte. */
    std::string string(size_t count) {
        const auto part = take(count);
        if (part.empty()) {
            return {};
        }
        if (std::ranges::find(part, 0) != part.end()) {
            throw Invalid{};
        }
        return {reinterpret_cast<const char *>(part.data()), part.size()};
    }
    /** Reads a record count and checks that records of the stride could fit in what is left. */
    uint32_t count(size_t stride) {
        const auto n = integer();
        if (n > remaining() / stride) {
            throw Invalid{};
        }
        return n;
    }

  private:
    std::span<const uint8_t> bytes_;
};

/** Checks the header fields of a texture. Throws Invalid when any is out of range. */
void check_texture_header(const UiTexture &tex, uint32_t colors) {
    const bool bad_width = tex.width == 0 || tex.width > kMaxTextureSide;
    const bool bad_height = tex.height == 0 || tex.height > kMaxTextureSide;
    const bool bad_levels = tex.levels == 0 || tex.levels > kMaxMipLevels;
    const bool bad_size = bad_width || bad_height;
    if (bad_size || bad_levels || colors > kMaxPaletteColors) {
        throw Invalid{};
    }
}

/** The pixel bytes of all mip levels of a texture, largest first. Throws Invalid on a zero level.
 */
size_t mip_chain_bytes(const UiTexture &tex, uint32_t colors) {
    constexpr size_t direct_bytes = 4;
    size_t length = 0;
    auto w = tex.width;
    auto h = tex.height;
    for (uint32_t i = 0; i < tex.levels; ++i) {
        length += size_t(w) * h * (colors != 0 ? 1 : direct_bytes);
        if (w == 0 || h == 0) {
            throw Invalid{};
        }
        w /= 2;
        h /= 2;
    }
    return length;
}

/** Reads a texture asset: header, palette and every mip level. */
UiTexture read_texture(Reader &r) {
    UiTexture tex{r.integer(), r.integer(), r.integer(), {}, {}};
    const auto colors = r.integer();
    check_texture_header(tex, colors);
    for (uint32_t i = 0; i < colors; ++i) {
        const auto p = r.take(kPaletteEntryBytes);
        tex.palette.push_back({p[0], p[1], p[2], p[kTextureChannels - 1]});
    }
    const auto pixels = r.take(mip_chain_bytes(tex, colors));
    if (colors != 0 && colors < kMaxPaletteColors &&
        std::ranges::any_of(pixels, [colors](uint8_t index) { return index >= colors; })) {
        throw Invalid{};
    }
    tex.pixels.assign(pixels.begin(), pixels.end());
    return tex;
}

/** Reads a font asset: its heights, glyph rectangles and the two kerning tables. */
UiFont read_font(Reader &r) {
    UiFont out{r.signed_word(), r.signed_word(), {}, {}, {}};
    if (out.height <= 0 || out.line_height <= 0) {
        throw Invalid{};
    }
    const auto glyphs = r.count(kGlyphRecordBytes);
    for (uint32_t i = 0; i < glyphs; ++i) {
        auto half = [&r] { return static_cast<uint16_t>(r.integer(kHalfBytes)); };
        const UiGlyph glyph{half(), half(), half(), half(),
                            std::bit_cast<int8_t>(static_cast<uint8_t>(r.integer(1)))};
        r.take(1);
        if (glyph.x2 < glyph.x1 || glyph.y2 < glyph.y1) {
            throw Invalid{};
        }
        out.glyphs.push_back(glyph);
    }
    for (auto *table : {&out.extra, &out.grid}) {
        const auto entries = r.count(kTableEntryBytes);
        for (uint32_t i = 0; i < entries; ++i) {
            table->push_back(std::bit_cast<int16_t>(static_cast<uint16_t>(r.integer(kHalfBytes))));
        }
    }
    return out;
}

/** Reads a string table asset. */
UiStrings read_strings(Reader &r) {
    UiStrings out;
    const auto entries = r.count(kStringEntryBytes);
    for (uint32_t i = 0; i < entries; ++i) {
        out.push_back(r.string(r.integer()));
    }
    return out;
}

/** Reads a layout asset: the header words and the widget records. */
UiLayout read_layout(Reader &r) {
    UiLayout out{};
    for (auto &value : out.header) {
        value = r.integer();
    }
    const auto entries = r.count(kWidgetRecordBytes);
    for (uint32_t i = 0; i < entries; ++i) {
        UiWidget widget{};
        widget.text = r.integer();
        widget.flags = static_cast<uint16_t>(r.integer(kHalfBytes));
        widget.id = static_cast<uint16_t>(r.integer(kHalfBytes));
        widget.item_flags = static_cast<uint16_t>(r.integer(kHalfBytes));
        widget.data_ref = r.integer();
        for (auto &value : widget.direction) {
            value = static_cast<uint16_t>(r.integer(kHalfBytes));
        }
        out.items.push_back(widget);
    }
    return out;
}

/** Reads the content of one asset of a kind. Empty for an unknown kind. */
std::optional<UiAsset> read_asset(uint32_t kind, std::string name, Reader &content) {
    switch (kind) {
    case kKindTexture:
        return UiAsset{std::move(name), read_texture(content)};
    case kKindFont:
        return UiAsset{std::move(name), read_font(content)};
    case kKindStrings:
        return UiAsset{std::move(name), read_strings(content)};
    case kKindLayout:
        return UiAsset{std::move(name), read_layout(content)};
    default:
        return std::nullopt;
    }
}

/** Reads every asset of the archive body. Empty when any is invalid or names repeat. */
std::optional<std::vector<UiAsset>> read_assets(Reader &reader, uint32_t count) {
    std::vector<UiAsset> assets;
    std::unordered_set<std::string> names;
    for (uint32_t i = 0; i < count; ++i) {
        const auto kind = reader.integer();
        const auto name_size = reader.integer();
        const auto size = reader.integer();
        auto name = reader.string(name_size);
        if (name.empty() || !names.insert(name).second) {
            return std::nullopt;
        }
        Reader content(reader.take(size));
        auto asset = read_asset(kind, std::move(name), content);
        if (!asset || content.remaining() != 0) {
            return std::nullopt;
        }
        assets.push_back(std::move(*asset));
    }
    return assets;
}
} // namespace

std::optional<std::vector<UiAsset>> parse_ui_archive(std::span<const uint8_t> bytes) {
    try {
        Reader reader(bytes);
        if (reader.string(kMagicBytes) != "TSUI") {
            return std::nullopt;
        }
        const auto count = reader.count(kAssetRecordBytes);
        if (count == 0) {
            return std::nullopt;
        }
        auto assets = read_assets(reader, count);
        if (!assets || reader.remaining() != 0) {
            return std::nullopt;
        }
        return assets;
    } catch (const Invalid &) {
        return std::nullopt;
    } catch (const std::bad_alloc &) {
        return std::nullopt;
    }
}
