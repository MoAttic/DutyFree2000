// SPDX-License-Identifier: GPL-3.0-or-later
// The icon of a memory card, which the browser of the console shows for a save: a head, the corners
// of its triangles with a place for each shape, how the shapes follow each other, and a picture of
// 128 by 128. The picture is packed in most icons: a count and the pixel it repeats, or a count of
// pixels that follow.
#include "bytes.h"
#include "misc_records.h"
#include "record_json.h"
#include <array>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace df::level {
namespace {
constexpr const char *kTexture = "texture", *kVertices = "vertices", *kShapes = "shapes",
                     *kAnimation = "animation", *kSteps = "steps", *kKeys = "keys",
                     *kPixels = "pixels", *kRuns = "runs", *kRepeat = "repeat", *kScale = "scale";

constexpr uint32_t kIconTag = 0x00010000, kAnimationTag = 1;
/** The bits of the kind of texture that say that there is a picture, and that it is packed. */
constexpr uint32_t kHasPicture = 4, kPacked = 8;
constexpr size_t kSide = 128, kPixelCount = kSide * kSide, kPixelBytes = sizeof(uint16_t);
/** A run with a count from here on holds pixels, and its count is what the word lacks to the end of
 *  its range. */
constexpr uint32_t kFirstHeld = 0x8000, kRunRange = 0x10000;
/** The most shapes of an icon that the browser shows. */
constexpr uint32_t kMostShapes = 64;

constexpr std::array kHead{Member{"shapes", Cell::Unsigned32}, Member{"texture", Cell::Unsigned32},
                           Member{"scale", Cell::Float}};
constexpr std::array kAnimationHead{Member{"length", Cell::Unsigned32},
                                    Member{"speed", Cell::Float},
                                    Member{"start", Cell::Unsigned32}};
constexpr std::array kKey{Member{"time", Cell::Float}, Member{"value", Cell::Float}};

/** The numbers of a place or a normal, of a place in the picture, and of a color. */
constexpr size_t kPlaceNumbers = 4, kPictureAxes = 2, kColorBytes = 4;
/** The members of a corner. */
constexpr size_t kCornerMembers = 4;

/** A corner of a triangle of an icon with this many shapes. */
std::array<Member, kCornerMembers> corner_of(uint32_t shapes) {
    return {Member{"places", Cell::Signed16, size_t{shapes} * kPlaceNumbers},
            Member{"normal", Cell::Signed16, kPlaceNumbers},
            Member{"uv", Cell::Signed16, kPictureAxes},
            Member{"color", Cell::Unsigned8, kColorBytes}};
}

/** Takes the animation off the front, or nothing when these bytes are none. */
std::optional<Record> take_animation(std::span<const uint8_t> &rest) {
    std::span<const uint8_t> ahead = rest;
    try {
        if (take_number(ahead) != kAnimationTag) {
            return std::nullopt;
        }
        Record animation = take_record(ahead, kAnimationHead);
        Record steps = Record::array();
        for (uint32_t left = take_number(ahead); left > 0; --left) {
            Record step;
            step["shape"] = take_number(ahead);
            const uint32_t keys = take_number(ahead);
            step[kKeys] = take_records(ahead, keys, kKey);
            steps.push_back(std::move(step));
        }
        animation[kSteps] = std::move(steps);
        rest = ahead;
        return animation;
    } catch (const std::runtime_error &) {
        return std::nullopt; // The bytes stay in the rest.
    }
}

/** Takes pixels off the front. */
Record take_pixels(std::span<const uint8_t> &rest, size_t count) {
    std::span<const uint8_t> bytes = take_bytes(rest, count * kPixelBytes);
    Record pixels = Record::array();
    while (!bytes.empty()) {
        pixels.push_back(take_number(bytes, kPixelBytes));
    }
    return pixels;
}

/** Takes the runs of a packed picture, or nothing when they do not fill it. */
std::optional<Record> take_runs(std::span<const uint8_t> &rest) {
    std::span<const uint8_t> ahead = rest;
    try {
        const uint32_t size = take_number(ahead);
        std::span<const uint8_t> packed = take_bytes(ahead, size);
        Record runs = Record::array();
        size_t filled = 0;
        while (!packed.empty()) {
            const uint32_t word = take_number(packed, kPixelBytes);
            const size_t count = word < kFirstHeld ? word : kRunRange - word;
            Record run;
            if (word < kFirstHeld) {
                run[kRepeat] = word;
            }
            run[kPixels] = take_pixels(packed, word < kFirstHeld ? 1 : count);
            runs.push_back(std::move(run));
            filled += count;
        }
        if (filled != kPixelCount) {
            return std::nullopt;
        }
        rest = ahead;
        return runs;
    } catch (const std::runtime_error &) {
        return std::nullopt; // The bytes stay in the rest.
    }
}

/** Takes the picture that the kind of texture announces. */
void take_picture(Record &file, std::span<const uint8_t> &rest, uint32_t texture) {
    if ((texture & kHasPicture) == 0) {
        return;
    }
    if ((texture & kPacked) != 0) {
        if (auto runs = take_runs(rest)) {
            file[kRuns] = std::move(*runs);
        }
        return;
    }
    if (rest.size() < kPixelCount * kPixelBytes) {
        return;
    }
    Record rows = Record::array();
    for (size_t row = 0; row < kSide; ++row) {
        rows.push_back(take_pixels(rest, kSide));
    }
    file[kPixels] = std::move(rows);
}

/** Appends the pixels of a list to a picture. */
void put_pixels(std::vector<uint8_t> &out, const Record &pixels) {
    constexpr std::array kPixel{Member{"pixel", Cell::Unsigned16}};
    for (const Record &pixel : pixels) {
        put_row(out, Record::array({pixel}), kPixel);
    }
}

/** Appends one run and returns the pixels that it fills. */
size_t put_run(std::vector<uint8_t> &out, const Record &run) {
    constexpr std::array kCount{Member{"count", Cell::Unsigned16}};
    const Record &pixels = list_of(run, kPixels);
    const bool repeats = run.contains(kRepeat);
    if (repeats) {
        put_row(out, Record::array({run.at(kRepeat)}), kCount);
    } else {
        append(out, static_cast<uint32_t>(kRunRange - pixels.size()), kPixelBytes);
    }
    put_pixels(out, pixels);
    const size_t filled = repeats ? run.at(kRepeat).get<size_t>() : pixels.size();
    const bool fits = repeats ? pixels.size() == 1 && filled < kFirstHeld
                              : filled > 0 && filled <= kRunRange - kFirstHeld;
    if (!fits) {
        throw std::runtime_error("A run of the picture has a wrong count of pixels");
    }
    return filled;
}

/** Appends the picture of an icon that has one. */
void put_picture(std::vector<uint8_t> &out, const Record &file) {
    if (file.contains(kRuns)) {
        std::vector<uint8_t> packed;
        size_t filled = 0;
        for (const Record &run : list_of(file, kRuns)) {
            filled += put_run(packed, run);
        }
        if (filled != kPixelCount) {
            throw std::runtime_error("The runs of the picture do not fill 128 by 128 pixels");
        }
        append(out, static_cast<uint32_t>(packed.size()));
        append(out, std::span<const uint8_t>(packed));
    }
    if (file.contains(kPixels)) {
        const Record &rows = list_of(file, kPixels);
        for (const Record &row : rows) {
            if (!row.is_array() || row.size() != kSide || rows.size() != kSide) {
                throw std::runtime_error("The picture is not 128 by 128 pixels");
            }
            put_pixels(out, row);
        }
    }
}

/** Appends the animation of an icon that has one. */
void put_animation(std::vector<uint8_t> &out, const Record &file) {
    if (!file.contains(kAnimation)) {
        return;
    }
    const Record &animation = file.at(kAnimation);
    append(out, kAnimationTag);
    for (const Member &member : kAnimationHead) {
        put_row(out, Record::array({part_of(animation, member.name)}), std::span(&member, 1));
    }
    const Record &steps = list_of(animation, kSteps);
    append(out, static_cast<uint32_t>(steps.size()));
    for (const Record &step : steps) {
        const Record &keys = list_of(step, kKeys);
        put_word(out, step, "shape");
        append(out, static_cast<uint32_t>(keys.size()));
        put_records(out, keys, kKey);
    }
}
} // namespace

/** Writes the icon of a memory card as JSON. */
std::vector<uint8_t> open_icon(std::span<const uint8_t> disc) {
    if (take_number(disc) != kIconTag) {
        throw std::runtime_error("The file is no icon of a memory card");
    }
    Record file = take_record(disc, kHead);
    const auto shapes = file.at(kShapes).get<uint32_t>();
    if (shapes == 0 || shapes > kMostShapes) {
        throw std::runtime_error("The icon has no shape or too many");
    }
    const uint32_t corners = take_number(disc);
    file[kVertices] = take_records(disc, corners, corner_of(shapes));
    if (auto animation = take_animation(disc)) {
        file[kAnimation] = std::move(*animation);
        take_picture(file, disc, file.at(kTexture).get<uint32_t>());
    }
    keep_rest(file, disc);
    return text_of(file);
}

/** Builds the icon of a memory card from its JSON. */
std::vector<uint8_t> close_icon(std::span<const uint8_t> open) {
    const Record file = parse_record(open);
    std::vector<uint8_t> out;
    append(out, kIconTag);
    put_word(out, file, kShapes);
    put_word(out, file, kTexture);
    put_row(out, Record::array({part_of(file, kScale)}), std::span(kHead).last<1>());
    const auto shapes = file.at(kShapes).get<uint32_t>();
    if (shapes == 0 || shapes > kMostShapes) {
        throw std::runtime_error("The icon has no shape or too many");
    }
    const Record &corners = list_of(file, kVertices);
    append(out, static_cast<uint32_t>(corners.size()));
    put_records(out, corners, corner_of(shapes));
    put_animation(out, file);
    put_picture(out, file);
    put_rest(out, file);
    return out;
}

} // namespace df::level
