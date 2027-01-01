// SPDX-License-Identifier: GPL-3.0-or-later
#include "music_ogg.h"
#include "client/snd_msc.h"
#include "client/snd_ogg.h"
#include "host.h"
#include "pack_file.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <future>
#include <ios>
#include <stdexcept>
#include <thread>
#include <utility>
extern "C" {
#include <motech/pack.h>
}

namespace df::level {
namespace {
namespace fs = std::filesystem;
using dfs::client::MscDecoder;

constexpr std::string_view kTrackSuffix = ".msc", kOpenFolder = "audio/music/",
                           kOpenSuffix = ".ogg";
/** What a file is called until all of it is written. */
constexpr const char *kUnfinished = ".part";
/** The most tracks that are converted at once. Each holds its bytes in memory meanwhile. */
constexpr unsigned kMostAtOnce = 8;
/** The best match that is told, and what one bel is. */
constexpr double kBestMatch = 99, kDecibels = 10;

/** Reads a track from its bytes in memory. */
MscDecoder decoder_of(std::span<const uint8_t> track) {
    const auto read = [track](uint32_t off, uint32_t bytes, uint8_t *dst) {
        const auto part = track.subspan(off, bytes);
        std::memcpy(dst, part.data(), part.size());
    };
    return {read, static_cast<uint32_t>(track.size())};
}

/** Tells whether the open file of a track is there and can be played. */
bool is_playable(const fs::path &root, const std::string &path) {
    if (!host::is_file(root / path)) {
        return false;
    }
    try {
        return dfs::client::ogg_shape(files_under(root)(path)).frames > 0;
    } catch (const std::ios_base::failure &) {
        throw;
    } catch (const std::runtime_error &) {
        return false;
    }
}

/** The tracks that are converted now. Dropping them ends their work. */
class Conversion {
  public:
    Conversion(const fs::path &root, const DiscMusic &music) : root_(root), music_(music) {}
    Conversion(const Conversion &) = delete;
    Conversion &operator=(const Conversion &) = delete;
    /** Lets the work that still runs end early. Its futures wait for it. */
    ~Conversion() {
        stopped_ = true;
    }
    /** Starts to convert a track, once there is room for it. */
    void start(const std::string &track, const std::string &path) {
        static const size_t room = std::clamp(std::thread::hardware_concurrency(), 1u, kMostAtOnce);
        if (running_.size() == room) {
            finish_first();
        }
        running_.push_back(
            {track, path, std::async(std::launch::async, [this, bytes = music_.read(track)] {
                 return ogg_of(bytes, [this] { return stopped_.load(); });
             })});
    }
    /** Waits for every track. */
    void finish() {
        while (!running_.empty()) {
            finish_first();
        }
    }
    /** Tells that the open file of a track is there. */
    void tell(const std::string &track) {
        ++done_;
        if (music_.done) {
            music_.done(track, done_);
        }
    }

  private:
    /** A track that is converted, with its open path and its file. */
    struct Running {
        std::string track, path;
        std::future<std::vector<uint8_t>> ogg;
    };

    /** Writes the file of the track that started first. It gets its name only as a whole, so a
     *  setup that is cut short leaves no broken track. */
    void finish_first() {
        Running first = std::move(running_.front());
        running_.pop_front();
        std::vector<uint8_t> ogg;
        try {
            ogg = first.ogg.get();
        } catch (const std::runtime_error &e) {
            throw std::runtime_error(first.track + ": " + e.what());
        }
        const fs::path file = root_ / first.path;
        fs::path unfinished = file;
        unfinished += kUnfinished;
        write_file(unfinished, ogg);
        host::remove_all(file); // one that cannot be played
        host::rename(unfinished, file);
        tell(first.track);
    }

    const fs::path &root_;
    const DiscMusic &music_;
    size_t done_ = 0;
    // The work reads this, so it outlives the futures.
    std::atomic<bool> stopped_ = false;
    std::deque<Running> running_;
};
} // namespace

std::optional<std::string> music_path(std::string_view track) {
    const std::string name = lower(std::string(track));
    if (!name.ends_with(kTrackSuffix) || name.find('/') != name.npos) {
        return std::nullopt;
    }
    std::string path(kOpenFolder);
    path.append(name, 0, name.size() - kTrackSuffix.size());
    if (path.size() == kOpenFolder.size()) {
        return std::nullopt;
    }
    path += kOpenSuffix;
    return motech_pack_path_valid(path.c_str()) ? std::optional(std::move(path)) : std::nullopt;
}

std::vector<uint8_t> ogg_of(std::span<const uint8_t> track, const std::function<bool()> &stop) {
    MscDecoder decoder = decoder_of(track);
    dfs::client::OggWriter writer(dfs::client::kStreamRateHz);
    std::vector<int16_t> samples;
    while (decoder.next(samples)) {
        if (stop()) {
            throw std::runtime_error("the conversion was ended");
        }
        writer.put(samples);
        samples.clear();
    }
    return writer.finish();
}

double music_match(std::span<const uint8_t> track, std::span<const uint8_t> ogg) {
    const dfs::client::OggTrack open = dfs::client::read_ogg(ogg, [] { return false; });
    if (open.rate != dfs::client::kStreamRateHz) {
        throw std::runtime_error("the open file has another rate");
    }
    MscDecoder decoder = decoder_of(track);
    std::vector<int16_t> samples;
    size_t at = 0;
    double signal = 0, difference = 0;
    for (; decoder.next(samples); at += samples.size(), samples.clear()) {
        if (samples.size() > open.samples.size() - at) {
            throw std::runtime_error("the open file is shorter");
        }
        for (size_t i = 0; i < samples.size(); ++i) {
            const double want = samples[i], off = want - open.samples[at + i];
            signal += want * want;
            difference += off * off;
        }
    }
    if (at != open.samples.size()) {
        throw std::runtime_error("the open file is longer");
    }
    // A difference of one step is as good as none, also in a silent track.
    if (difference <= static_cast<double>(at)) {
        return kBestMatch;
    }
    return std::min(kBestMatch, kDecibels * std::log10(std::max(signal, 1.0) / difference));
}

std::vector<Listed> export_music(const fs::path &root, const DiscMusic &music) {
    std::vector<Listed> listed;
    host::make_dirs(root / kOpenFolder);
    Conversion conversion(root, music);
    for (const std::string &track : music.tracks) {
        const std::optional<std::string> path = music_path(track);
        if (!path) {
            throw std::runtime_error(track + ": the name cannot be a path of a pack");
        }
        listed.push_back({track, *path, {}});
        if (is_playable(root, *path)) {
            conversion.tell(track);
        } else {
            conversion.start(track, *path);
        }
    }
    conversion.finish();
    return listed;
}

} // namespace df::level
