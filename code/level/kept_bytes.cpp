// SPDX-License-Identifier: GPL-3.0-or-later
#include "kept_bytes.h"
#include "bytes.h"
#include "p4ck.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <iterator>
#include <stdexcept>
#include <utility>

namespace df::level {
namespace {
constexpr const char *kDamaged = "The extras of the glb file are damaged";
constexpr const char *kOwner = "dutyfree2000", *kStreams = "streams";
/** The most bytes a file of the disc is built with. */
constexpr size_t kMostBytes = 0x4000000;
constexpr size_t kPlaceWords = 3, kTurnWords = 4, kCoordWords = 4, kCoordNumbers = 2;
constexpr uint32_t kByteMost = 255, kFullColor = 128;
constexpr size_t kColors = 4, kPlainColors = 3;

/** The words as bytes. */
std::vector<uint8_t> bytes_of(std::span<const uint32_t> words) {
    std::vector<uint8_t> out;
    out.reserve(words.size_bytes());
    for (const uint32_t word : words) {
        append(out, word);
    }
    return out;
}

/** The words of such bytes. */
std::vector<uint32_t> words_from(std::span<const uint8_t> bytes) {
    if (bytes.size() % sizeof(uint32_t) != 0) {
        throw std::runtime_error(kDamaged);
    }
    std::vector<uint32_t> out;
    out.reserve(bytes.size() / sizeof(uint32_t));
    while (!bytes.empty()) {
        out.push_back(take_number(bytes));
    }
    return out;
}

/** The text of bytes that must stay as they are. Their checksum lies in front. */
std::string sealed(std::span<const uint8_t> bytes) {
    std::vector<uint8_t> out;
    append(out, p4ck::crc32(bytes));
    append(out, bytes);
    return glb::base64(out);
}

/** The bytes of such a text. */
std::vector<uint8_t> unsealed(const std::string &text) {
    const auto held = glb::from_base64(text);
    std::span<const uint8_t> rest = held;
    if (take_number(rest) != p4ck::crc32(rest)) {
        throw std::runtime_error(kDamaged);
    }
    return {rest.begin(), rest.end()};
}

/** A float of the disc. glTF has no infinity, so one shows as 0. */
double shown_float(uint32_t word) {
    const auto value = std::bit_cast<float>(word);
    return static_cast<double>(std::isfinite(value) ? value : 0.0f);
}

/** The word of a number that must be finite as a float. */
uint32_t float_word(double number) {
    const auto value = static_cast<float>(number);
    if (!std::isfinite(value)) {
        throw std::runtime_error("The glb file holds a number that is not finite");
    }
    return std::bit_cast<uint32_t>(value);
}

/** The numbers that glTF has for one element. */
size_t numbers_of(Meaning meaning) {
    switch (meaning) {
    case Meaning::coord:
    case Meaning::bare_coord:
        return kCoordNumbers;
    case Meaning::color:
        return kColors;
    case Meaning::place:
    case Meaning::normal:
    case Meaning::turn:
    case Meaning::bind:
        break;
    }
    return words_of(meaning);
}

/** A color of the disc, of which each byte is brought from 128 to 255 for full. */
void show_color(uint32_t word, std::vector<double> &out) {
    for (size_t c = 0; c < kColors; ++c) {
        const uint32_t value = (word >> (c * kBitsOfByte)) & kByteMost;
        const uint32_t bright = (value * kByteMost + kFullColor / 2) / kFullColor;
        out.push_back(static_cast<double>(std::min(bright, kByteMost)) / kByteMost);
    }
}

/** The word of a color. One without an alpha is opaque. */
uint32_t color_word(std::span<const double> color) {
    uint32_t word = 0;
    for (size_t c = 0; c < kColors; ++c) {
        const double value = c < color.size() ? std::clamp(color[c], 0.0, 1.0) : 1.0;
        word |= static_cast<uint32_t>(std::lround(value * kFullColor)) << (c * kBitsOfByte);
    }
    return word;
}

/** The word of a matrix number. */
uint32_t bind_word(double number) {
    if (!(number >= 0) || number > kByteMost || number != std::floor(number)) {
        throw std::runtime_error("The glb file binds a corner to no matrix");
    }
    return static_cast<uint32_t>(number);
}

/** The runs of bytes that a mask marks. */
std::vector<Range> runs_of(const std::vector<bool> &mask) {
    std::vector<Range> out;
    for (size_t i = 0; i < mask.size(); ++i) {
        if (!mask[i]) {
            continue;
        }
        if (out.empty() || out.back().at + out.back().size != i) {
            out.push_back({static_cast<uint32_t>(i), 0});
        }
        ++out.back().size;
    }
    return out;
}

/** Marks a run of bytes that the glb file shows. */
void mark(std::vector<bool> &mask, uint64_t at, uint64_t size) {
    if (at > mask.size() || size > mask.size() - at) {
        throw std::runtime_error("A file of the disc holds a record past its end");
    }
    for (uint64_t i = at; i < at + size; ++i) {
        mask[static_cast<size_t>(i)] = true;
    }
}
} // namespace

size_t words_of(Meaning meaning) {
    switch (meaning) {
    case Meaning::place:
    case Meaning::normal:
        return kPlaceWords;
    case Meaning::turn:
        return kTurnWords;
    case Meaning::coord:
        return kCoordWords;
    case Meaning::bare_coord:
        return kCoordNumbers;
    case Meaning::color:
    case Meaning::bind:
        break;
    }
    return 1;
}

const char *attribute_of(Meaning meaning) {
    switch (meaning) {
    case Meaning::place:
        return "POSITION";
    case Meaning::normal:
        return "NORMAL";
    case Meaning::turn:
        return "ROTATION";
    case Meaning::coord:
    case Meaning::bare_coord:
        return "TEXCOORD_0";
    case Meaning::color:
        return "COLOR_0";
    case Meaning::bind:
        break;
    }
    return "_BIND";
}

void add_element(Stream &stream, uint64_t at) {
    const size_t count = words_of(stream.meaning);
    for (size_t i = 0; i < count; ++i) {
        stream.at.push_back(
            static_cast<uint32_t>(std::min<uint64_t>(at + i * sizeof(uint32_t), UINT32_MAX)));
    }
}

std::vector<uint32_t> read_words(std::span<const uint8_t> file, const Stream &stream) {
    std::vector<uint32_t> out;
    out.reserve(stream.at.size());
    for (const uint32_t at : stream.at) {
        if (at > file.size()) {
            throw std::runtime_error("A file of the disc holds a number past its end");
        }
        auto rest = file.subspan(at);
        out.push_back(take_number(rest));
    }
    return out;
}

void write_words(std::vector<uint8_t> &file, const Stream &stream,
                 std::span<const uint32_t> words) {
    if (words.size() != stream.at.size()) {
        throw std::runtime_error("The glb file holds another count of numbers than the disc");
    }
    for (size_t i = 0; i < words.size(); ++i) {
        const size_t at = stream.at[i];
        if (at > file.size() || file.size() - at < sizeof(uint32_t)) {
            throw std::runtime_error(kDamaged);
        }
        std::memcpy(file.data() + at, bytes_of(words.subspan(i, 1)).data(), sizeof(uint32_t));
    }
}

glb::Numbers shown_numbers(Meaning meaning, std::span<const uint32_t> words) {
    glb::Numbers out;
    out.width = numbers_of(meaning);
    const size_t step = words_of(meaning);
    for (size_t i = 0; i < words.size(); i += step) {
        if (meaning == Meaning::color) {
            show_color(words[i], out.values);
        } else if (meaning == Meaning::bind) {
            out.values.push_back(words[i] & kByteMost);
        } else {
            for (size_t n = 0; n < out.width; ++n) {
                out.values.push_back(shown_float(words[i + n]));
            }
        }
    }
    return out;
}

std::vector<uint32_t> disc_words(Meaning meaning, const glb::Numbers &numbers) {
    const bool plain = meaning == Meaning::color && numbers.width == kPlainColors;
    if (numbers.width != numbers_of(meaning) && !plain) {
        throw std::runtime_error(std::string("The glb file has a wrong type for ") +
                                 attribute_of(meaning));
    }
    std::vector<uint32_t> out;
    const std::span<const double> values = numbers.values;
    for (size_t i = 0; i < values.size(); i += numbers.width) {
        const auto element = values.subspan(i, numbers.width);
        if (meaning == Meaning::color) {
            out.push_back(color_word(element));
        } else if (meaning == Meaning::bind) {
            out.push_back(bind_word(element[0]));
        } else {
            std::ranges::transform(element, std::back_inserter(out), float_word);
        }
        if (meaning == Meaning::coord) {
            out.insert(out.end(), {float_word(1), float_word(0)});
        }
    }
    return out;
}

size_t add_numbers(glb::File &file, Meaning meaning, const glb::Numbers &numbers) {
    constexpr std::array<const char *, 4> types{"SCALAR", "VEC2", "VEC3", "VEC4"};
    glb::Layout layout{glb::kFloat, types.at(numbers.width - 1), numbers.width, false};
    if (meaning != Meaning::color) {
        const std::vector<float> values(numbers.values.begin(), numbers.values.end());
        return glb::add_floats(file, values, layout);
    }
    layout.component = glb::kByte;
    layout.normalized = true;
    std::vector<uint8_t> bytes;
    for (const double value : numbers.values) {
        bytes.push_back(static_cast<uint8_t>(std::lround(value * kByteMost)));
    }
    return glb::add_accessor(file, bytes, layout);
}

glb::Json keep_bytes(std::span<const uint8_t> disc, std::string_view kind,
                     std::span<const Stream> streams, std::span<const Range> ranges) {
    std::vector<bool> shown(disc.size());
    for (const Stream &stream : streams) {
        for (const uint32_t at : stream.at) {
            mark(shown, at, sizeof(uint32_t));
        }
    }
    for (const Range &range : ranges) {
        mark(shown, range.at, range.size);
    }
    std::vector<uint8_t> cuts, rest;
    for (const Range &run : runs_of(shown)) {
        append(cuts, run.at);
        append(cuts, run.size);
    }
    for (size_t i = 0; i < disc.size(); ++i) {
        if (!shown[i]) {
            rest.push_back(disc[i]);
        }
    }
    glb::Json out;
    out["kind"] = kind;
    out["size"] = disc.size();
    out["cuts"] = sealed(cuts);
    out["rest"] = sealed(rest);
    out[kStreams] = glb::Json::object();
    return out;
}

std::vector<uint8_t> kept_bytes(const glb::Json &extras) {
    const size_t size = glb::count_of(extras, "size");
    const auto held = unsealed(glb::text_of(extras, "rest"));
    const auto cuts = words_from(unsealed(glb::text_of(extras, "cuts")));
    if (size > kMostBytes || cuts.size() % 2 != 0) {
        throw std::runtime_error(kDamaged);
    }
    std::span<const uint8_t> rest = held;
    std::vector<uint8_t> out;
    out.reserve(size);
    for (size_t i = 0; i < cuts.size(); i += 2) {
        if (cuts[i] < out.size() || cuts[i] > size || cuts[i + 1] > size - cuts[i]) {
            throw std::runtime_error(kDamaged);
        }
        append(out, take_bytes(rest, cuts[i] - out.size()));
        out.resize(out.size() + cuts[i + 1]);
    }
    append(out, rest);
    if (out.size() != size) {
        throw std::runtime_error(kDamaged);
    }
    return out;
}

void keep_words(glb::Json &extras, const std::string &name, std::span<const uint32_t> said,
                std::span<const uint32_t> disc) {
    std::vector<uint32_t> other{p4ck::crc32(bytes_of(said))};
    for (size_t i = 0; i < disc.size(); ++i) {
        if (said[i] != disc[i]) {
            other.insert(other.end(), {static_cast<uint32_t>(i), disc[i]});
        }
    }
    extras[kStreams][name] = sealed(bytes_of(other));
}

bool mend_words(const glb::Json &extras, const std::string &name, std::vector<uint32_t> &words) {
    const auto other =
        words_from(unsealed(glb::text_of(glb::member(extras, kStreams), name.c_str())));
    if (other.size() % 2 == 0) {
        throw std::runtime_error(kDamaged);
    }
    if (other[0] != p4ck::crc32(bytes_of(words))) {
        return false;
    }
    for (size_t i = 1; i < other.size(); i += 2) {
        if (other[i] >= words.size()) {
            throw std::runtime_error(kDamaged);
        }
        words[other[i]] = other[i + 1];
    }
    return true;
}

void put_extras(glb::File &file, glb::Json extras) {
    file.json["scenes"][0]["extras"][kOwner] = std::move(extras);
}

const glb::Json &extras_of(const glb::File &file, std::string_view kind) {
    const glb::Json &scene = glb::item(file, "scenes", 0);
    const glb::Json *const all = glb::find(scene, "extras");
    const glb::Json *const ours = all == nullptr ? nullptr : glb::find(*all, kOwner);
    if (ours == nullptr) {
        throw std::runtime_error("The glb file lost the extras of its scene. Export it with its "
                                 "custom properties");
    }
    if (glb::text_of(*ours, "kind") != kind) {
        throw std::runtime_error("The glb file belongs to another kind of disc file");
    }
    return *ours;
}

} // namespace df::level
