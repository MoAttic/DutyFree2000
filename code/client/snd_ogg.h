// SPDX-License-Identifier: GPL-3.0-or-later
// The music of the pack as Ogg Vorbis files. The setup writes them and the game reads them. A file
// keeps the exact count of its frames, since the game loops a track at one exact frame.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace dfs::client {

/** A track with two channels, its samples left and right in turn. */
struct OggTrack {
    uint32_t rate = 0;
    std::vector<int16_t> samples;
};

/** The rate and the frames that a file names. */
struct OggShape {
    uint32_t rate = 0;
    size_t frames = 0;
};

/** Encodes one track with two channels, part by part. One track always gives one file on one
 *  machine. */
class OggWriter {
  public:
    /** Starts a file. Throws std::runtime_error for a rate that the encoder refuses. */
    explicit OggWriter(uint32_t rate);
    OggWriter(const OggWriter &) = delete;
    OggWriter &operator=(const OggWriter &) = delete;
    ~OggWriter();
    /** Adds samples, left and right in turn. Throws std::runtime_error on half a frame. */
    void put(std::span<const int16_t> samples);
    /** Ends the track and gives the file away. Throws std::runtime_error when it has no frame. */
    std::vector<uint8_t> finish();

  private:
    class Encoder;
    std::unique_ptr<Encoder> encoder_;
    bool empty_ = true;
};

/** Tells whether bytes start as an Ogg file does. */
bool is_ogg(std::span<const uint8_t> file);

/** The rate and the frames of a file. Throws std::runtime_error when the bytes are no Ogg Vorbis
 *  file with one track of two channels. */
OggShape ogg_shape(std::span<const uint8_t> file);

/** Decodes a file. Empty once stop answers true. Throws std::runtime_error when the bytes are no
 *  Ogg Vorbis file with one track of two channels and when the file is damaged. */
OggTrack read_ogg(std::span<const uint8_t> file, const std::function<bool()> &stop);

} // namespace dfs::client
