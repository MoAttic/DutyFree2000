// SPDX-License-Identifier: GPL-3.0-or-later
// A file of the disc taken apart for a glb file. The numbers that glTF can say are streams, which
// become accessors. The other bytes go into the extras of the scene, which an editor carries along:
//   "dutyfree2000": {"kind": "model", "size": 4096, "cuts": "...", "rest": "...",
//                    "streams": {"part 0/POSITION": "..."}}
// cuts holds pairs of an offset and a length, the places of the streams, and rest the bytes around
// them. Each stream has the checksum of its numbers and, for as long as that fits, the words that
// the disc has other than the numbers say, such as an infinity or a color brighter than full. Each
// text is base64 and starts with the checksum of its own bytes.
#pragma once
#include "glb.h"
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace df::level {

/** What the numbers of a stream mean. */
enum class Meaning {
    place,      /**< Three floats. */
    normal,     /**< Three floats. */
    turn,       /**< The four floats of a quaternion. */
    coord,      /**< Two floats, a 1 and a 0. */
    bare_coord, /**< Two floats. */
    color,      /**< Four bytes, of which 128 is full. */
    bind        /**< The number of a matrix in one word. */
};
/** The words that one element takes in the file of the disc. */
size_t words_of(Meaning meaning);
/** The name of the numbers as an attribute of a mesh. */
const char *attribute_of(Meaning meaning);

/** Numbers of the disc file, each of which glTF shows. */
struct Stream {
    Meaning meaning = Meaning::place;
    std::vector<uint32_t> at; /**< The offset of every word, element by element. */
};
/** Adds the offsets of an element whose words follow one another. */
void add_element(Stream &stream, uint64_t at);

/** The words of a stream. Throws std::runtime_error when one lies outside the file. */
std::vector<uint32_t> read_words(std::span<const uint8_t> file, const Stream &stream);
/** Writes the words of a stream. */
void write_words(std::vector<uint8_t> &file, const Stream &stream, std::span<const uint32_t> words);

/** The numbers glTF shows for words of the disc. */
glb::Numbers shown_numbers(Meaning meaning, std::span<const uint32_t> words);
/** The words of the disc for numbers of a glb file. Throws std::runtime_error for numbers that are
 *  not finite or belong to something else. */
std::vector<uint32_t> disc_words(Meaning meaning, const glb::Numbers &numbers);
/** Adds the numbers to a glb file and returns their accessor. */
size_t add_numbers(glb::File &file, Meaning meaning, const glb::Numbers &numbers);

/** Bytes of the file that the glb file shows, though not as a stream. */
struct Range {
    uint32_t at = 0;
    uint32_t size = 0;
};
/** The extras for a file of the disc without the streams and the ranges. */
glb::Json keep_bytes(std::span<const uint8_t> disc, std::string_view kind,
                     std::span<const Stream> streams, std::span<const Range> ranges);
/** The file of the extras, with zeros where the streams lie. */
std::vector<uint8_t> kept_bytes(const glb::Json &extras);
/** Notes the checksum of what the glb file says for a stream and the words that differ from it. */
void keep_words(glb::Json &extras, const std::string &name, std::span<const uint32_t> said,
                std::span<const uint32_t> disc);
/** Puts back the words that differ. Returns false, and leaves the words, when the stream was
 *  changed. */
bool mend_words(const glb::Json &extras, const std::string &name, std::vector<uint32_t> &words);

/** Puts extras into the scene. */
void put_extras(glb::File &file, glb::Json extras);
/** The extras of the scene. Throws std::runtime_error when the editor dropped them or when they
 *  are those of another kind of file. */
const glb::Json &extras_of(const glb::File &file, std::string_view kind);

} // namespace df::level
