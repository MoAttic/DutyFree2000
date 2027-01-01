// SPDX-License-Identifier: GPL-3.0-or-later
#include "snd_ogg.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vorbis/codec.h>
#include <vorbis/vorbisenc.h>
#define OV_EXCLUDE_STATIC_CALLBACKS
#include <vorbis/vorbisfile.h>

namespace dfs::client {
namespace {
/** The integer that the library counts with, whose size depends on the host. */
using Count = decltype(vorbis_info::rate);

constexpr size_t kStereo = 2;
/** The quality of the encoder, from -0.1 to 1. This one is near 192 kbit a second. */
constexpr float kQuality = 0.6f;
/** The number of the one stream in a file. It is fixed, so one track always gives one file. */
constexpr int kStreamNumber = 1;
/** The frames handed to the encoder at once. */
constexpr size_t kEncodeFrames = 1024;
/** The bytes asked from the decoder at once. */
constexpr size_t kDecodeBytes = 4096;
constexpr float kFullScale = 32768.0f;
constexpr std::string_view kMagic = "OggS";
constexpr const char *kRefused = "The Vorbis encoder refused the track";
constexpr const char *kDamaged = "The music file is damaged";

/** Throws unless a call of a library went well. */
void require(bool fact, const char *text) {
    if (!fact) {
        throw std::runtime_error(text);
    }
}

/** A file in memory and the place where the library reads next. */
struct Source {
    std::span<const uint8_t> file;
    size_t at = 0;
};

/** Reads for the library. */
size_t read_source(void *to, size_t size, size_t count, void *from) {
    auto &source = *static_cast<Source *>(from);
    if (size == 0) {
        return 0;
    }
    const size_t items = std::min(count, (source.file.size() - source.at) / size);
    if (items > 0) {
        std::memcpy(to, source.file.subspan(source.at).data(), items * size);
    }
    source.at += items * size;
    return items;
}

/** Moves the place for the library. */
int seek_source(void *from, ogg_int64_t offset, int origin) {
    auto &source = *static_cast<Source *>(from);
    const auto size = static_cast<ogg_int64_t>(source.file.size());
    ogg_int64_t base = 0;
    if (origin == SEEK_CUR) {
        base = static_cast<ogg_int64_t>(source.at);
    } else if (origin == SEEK_END) {
        base = size;
    }
    if (offset < -base || offset > size - base) {
        return -1;
    }
    source.at = static_cast<size_t>(base + offset);
    return 0;
}

/** Tells the library the place. */
Count tell_source(void *from) {
    return static_cast<Count>(static_cast<Source *>(from)->at);
}

/** An open file, closed at the end. */
class Decoder {
  public:
    /** Opens the file. */
    explicit Decoder(std::span<const uint8_t> file) : source_{file} {
        const ov_callbacks calls = {read_source, seek_source, nullptr, tell_source};
        require(ov_open_callbacks(&source_, &file_, nullptr, 0, calls) == 0,
                "The file is no Ogg Vorbis file");
    }
    Decoder(const Decoder &) = delete;
    Decoder &operator=(const Decoder &) = delete;
    /** Closes the file. */
    ~Decoder() {
        ov_clear(&file_);
    }
    /** The rate and the frames of the track. */
    OggShape shape() {
        const vorbis_info *const info = ov_info(&file_, -1);
        require(info != nullptr && info->channels == static_cast<int>(kStereo) &&
                    ov_streams(&file_) == 1,
                "The music file has not one track with two channels");
        const ogg_int64_t total = ov_pcm_total(&file_, -1);
        require(total > 0 && info->rate > 0, kDamaged);
        return {static_cast<uint32_t>(info->rate), static_cast<size_t>(total)};
    }
    /** Appends the next samples. False at the end. */
    bool read(std::vector<int16_t> &samples) {
        std::array<char, kDecodeBytes> bytes{};
        int stream = 0;
        // Little endian samples of two bytes with a sign, which every host of the game uses.
        const Count got = ov_read(&file_, bytes.data(), static_cast<int>(bytes.size()), 0,
                                  sizeof(int16_t), 1, &stream);
        require(got >= 0, kDamaged);
        const size_t start = samples.size();
        const auto size = static_cast<size_t>(got);
        samples.resize(start + size / sizeof(int16_t));
        if (size > 0) {
            std::memcpy(&samples[start], bytes.data(), size);
        }
        return size > 0;
    }

  private:
    Source source_;
    OggVorbis_File file_{};
};
} // namespace

/** The states of the library. It frees them in the reverse order. */
class OggWriter::Encoder {
  public:
    /** Starts a stream of two channels with its three headers, which end on a page of their own. */
    explicit Encoder(uint32_t rate) {
        vorbis_info_init(&info_);
        vorbis_comment_init(&comment_);
        started_ = vorbis_encode_init_vbr(&info_, static_cast<Count>(kStereo),
                                          static_cast<Count>(rate), kQuality) == 0 &&
                   vorbis_analysis_init(&state_, &info_) == 0;
        if (started_) {
            vorbis_block_init(&state_, &block_);
            ogg_stream_init(&stream_, kStreamNumber);
        }
    }
    Encoder(const Encoder &) = delete;
    Encoder &operator=(const Encoder &) = delete;
    /** Frees the states. */
    ~Encoder() {
        if (started_) {
            ogg_stream_clear(&stream_);
            vorbis_block_clear(&block_);
            vorbis_dsp_clear(&state_);
        }
        vorbis_comment_clear(&comment_);
        vorbis_info_clear(&info_);
    }
    /** Writes the headers. */
    void begin() {
        require(started_, kRefused);
        ogg_packet about{}, comment{}, code{};
        require(vorbis_analysis_headerout(&state_, &comment_, &about, &comment, &code) == 0,
                kRefused);
        for (ogg_packet *header : {&about, &comment, &code}) {
            require(ogg_stream_packetin(&stream_, header) == 0, kRefused);
        }
        take_pages(ogg_stream_flush);
    }
    /** Encodes frames. None ends the stream at the last frame given. */
    void put(std::span<const int16_t> samples) {
        const size_t frames = samples.size() / kStereo;
        if (frames > 0) {
            float **const room = vorbis_analysis_buffer(&state_, static_cast<int>(frames));
            for (size_t i = 0; i < samples.size(); ++i) {
                room[i % kStereo][i / kStereo] = static_cast<float>(samples[i]) / kFullScale;
            }
        }
        require(vorbis_analysis_wrote(&state_, static_cast<int>(frames)) == 0, kRefused);
        while (vorbis_analysis_blockout(&state_, &block_) == 1) {
            take_block();
        }
    }
    /** Gives the file away. */
    std::vector<uint8_t> take() {
        take_pages(ogg_stream_flush);
        return std::move(out_);
    }

  private:
    /** Encodes the block that is ready. */
    void take_block() {
        require(vorbis_analysis(&block_, nullptr) == 0, kRefused);
        require(vorbis_bitrate_addblock(&block_) == 0, kRefused);
        for (ogg_packet packet{}; vorbis_bitrate_flushpacket(&state_, &packet) != 0;) {
            require(ogg_stream_packetin(&stream_, &packet) == 0, kRefused);
            take_pages(ogg_stream_pageout);
        }
    }
    /** Appends the pages that a call of the library hands out. */
    void take_pages(int (*next)(ogg_stream_state *, ogg_page *)) {
        for (ogg_page page{}; next(&stream_, &page) != 0;) {
            out_.insert(out_.end(), page.header, page.header + page.header_len);
            out_.insert(out_.end(), page.body, page.body + page.body_len);
        }
    }

    vorbis_info info_{};
    vorbis_comment comment_{};
    vorbis_dsp_state state_{};
    vorbis_block block_{};
    ogg_stream_state stream_{};
    std::vector<uint8_t> out_;
    bool started_ = false;
};

OggWriter::OggWriter(uint32_t rate) : encoder_(std::make_unique<Encoder>(rate)) {
    encoder_->begin();
}

OggWriter::~OggWriter() = default;

void OggWriter::put(std::span<const int16_t> samples) {
    require(samples.size() % kStereo == 0, "The track has half a frame");
    while (!samples.empty()) {
        const size_t part = std::min(samples.size(), kEncodeFrames * kStereo);
        encoder_->put(samples.first(part));
        samples = samples.subspan(part);
        empty_ = false;
    }
}

std::vector<uint8_t> OggWriter::finish() {
    require(!empty_, "The track has no frame");
    encoder_->put({});
    return encoder_->take();
}

bool is_ogg(std::span<const uint8_t> file) {
    return file.size() >= kMagic.size() &&
           std::equal(kMagic.begin(), kMagic.end(), file.begin(),
                      [](char want, uint8_t byte) { return static_cast<uint8_t>(want) == byte; });
}

OggShape ogg_shape(std::span<const uint8_t> file) {
    return Decoder(file).shape();
}

OggTrack read_ogg(std::span<const uint8_t> file, const std::function<bool()> &stop) {
    Decoder decoder(file);
    const OggShape shape = decoder.shape();
    OggTrack out{shape.rate, {}};
    while (decoder.read(out.samples)) {
        if (stop()) {
            return {};
        }
    }
    require(out.samples.size() == shape.frames * kStereo, kDamaged);
    return out;
}

} // namespace dfs::client
