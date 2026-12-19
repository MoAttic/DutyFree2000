// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui_archive.h"
#include <algorithm>
#include <bit>
#include <new>
#include <string_view>
#include <unordered_set>

namespace {
struct Invalid {};
class Reader {
  public:
    explicit Reader(std::span<const uint8_t> bytes) : bytes_(bytes) {}
    size_t remaining() const {
        return bytes_.size();
    }
    std::span<const uint8_t> take(size_t count) {
        if (count > remaining())
            throw Invalid{};
        auto part = bytes_.first(count);
        bytes_ = bytes_.subspan(count);
        return part;
    }
    uint32_t integer(unsigned width = 4) {
        uint32_t value = 0;
        auto part = take(width);
        for (unsigned i = 0; i < width; ++i)
            value |= uint32_t(part[i]) << (i * 8);
        return value;
    }
    int32_t signed_word() {
        return std::bit_cast<int32_t>(integer());
    }
    std::string string(size_t count) {
        auto part = take(count);
        if (part.empty())
            return {};
        if (std::ranges::find(part, 0) != part.end())
            throw Invalid{};
        return {reinterpret_cast<const char *>(part.data()), part.size()};
    }
    uint32_t count(size_t stride) {
        const auto n = integer();
        if (n > remaining() / stride)
            throw Invalid{};
        return n;
    }

  private:
    std::span<const uint8_t> bytes_;
};

UiTexture texture(Reader &r) {
    UiTexture texture{r.integer(), r.integer(), r.integer(), {}, {}};
    const auto colors = r.integer();
    if (!texture.width || !texture.height || texture.width > 4096 || texture.height > 4096 ||
        !texture.levels || texture.levels > 13 || colors > 256)
        throw Invalid{};
    for (uint32_t i = 0; i < colors; ++i) {
        const auto p = r.take(4);
        texture.palette.push_back({p[0], p[1], p[2], p[3]});
    }
    size_t length = 0;
    auto w = texture.width, h = texture.height;
    for (uint32_t i = 0; i < texture.levels; ++i) {
        length += size_t(w) * h * (colors ? 1 : 4);
        if (!w || !h)
            throw Invalid{};
        w /= 2;
        h /= 2;
    }
    const auto pixels = r.take(length);
    if (colors && colors < 256 &&
        std::ranges::any_of(pixels, [colors](uint8_t index) { return index >= colors; }))
        throw Invalid{};
    texture.pixels.assign(pixels.begin(), pixels.end());
    return texture;
}

UiFont font(Reader &r) {
    UiFont font{r.signed_word(), r.signed_word(), {}, {}, {}};
    if (font.height <= 0 || font.line_height <= 0)
        throw Invalid{};
    const auto glyphs = r.count(10);
    for (uint32_t i = 0; i < glyphs; ++i) {
        auto u16 = [&] { return static_cast<uint16_t>(r.integer(2)); };
        UiGlyph glyph{u16(), u16(), u16(), u16(), std::bit_cast<int8_t>(uint8_t(r.integer(1)))};
        r.take(1);
        if (glyph.x2 < glyph.x1 || glyph.y2 < glyph.y1)
            throw Invalid{};
        font.glyphs.push_back(glyph);
    }
    for (auto *table : {&font.extra, &font.grid}) {
        const auto count = r.count(2);
        for (uint32_t i = 0; i < count; ++i)
            table->push_back(std::bit_cast<int16_t>(uint16_t(r.integer(2))));
    }
    return font;
}

UiStrings strings(Reader &r) {
    UiStrings strings;
    const auto count = r.count(4);
    for (uint32_t i = 0; i < count; ++i)
        strings.push_back(r.string(r.integer()));
    return strings;
}

UiLayout layout(Reader &r) {
    UiLayout layout{};
    for (auto &value : layout.header)
        value = r.integer();
    const auto count = r.count(22);
    for (uint32_t i = 0; i < count; ++i) {
        UiWidget widget{};
        widget.text = r.integer();
        widget.flags = r.integer(2);
        widget.id = r.integer(2);
        widget.item_flags = r.integer(2);
        widget.data_ref = r.integer();
        for (auto &value : widget.direction)
            value = r.integer(2);
        layout.items.push_back(widget);
    }
    return layout;
}
} // namespace

std::optional<std::vector<UiAsset>> parse_ui_archive(std::span<const uint8_t> bytes) {
    try {
        Reader reader(bytes);
        if (reader.string(4) != "TSUI")
            return std::nullopt;
        const auto count = reader.count(12);
        if (!count)
            return std::nullopt;
        std::vector<UiAsset> assets;
        std::unordered_set<std::string> names;
        for (uint32_t i = 0; i < count; ++i) {
            const auto kind = reader.integer(), name_size = reader.integer(),
                       size = reader.integer();
            auto name = reader.string(name_size);
            if (name.empty() || !names.insert(name).second)
                return std::nullopt;
            Reader content(reader.take(size));
            switch (kind) {
            case 1:
                assets.push_back({std::move(name), texture(content)});
                break;
            case 2:
                assets.push_back({std::move(name), font(content)});
                break;
            case 3:
                assets.push_back({std::move(name), strings(content)});
                break;
            case 4:
                assets.push_back({std::move(name), layout(content)});
                break;
            default:
                return std::nullopt;
            }
            if (content.remaining())
                return std::nullopt;
        }
        if (reader.remaining())
            return std::nullopt;
        return assets;
    } catch (const Invalid &) {
        return std::nullopt;
    } catch (const std::bad_alloc &) {
        return std::nullopt;
    }
}
