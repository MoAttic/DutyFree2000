// SPDX-License-Identifier: GPL-3.0-or-later
// The record layouts are those of the TimeSplitters decompilation: EadAnim and EadTrack. The data
// of the tracks has no offsets in the file. It follows from the counts, as loadAnimation walks it.
#include "anim_glb.h"
#include "bytes.h"
#include "kept_bytes.h"
#include "ob_model.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

namespace df::level {
namespace {
using glb::Json;

/** The header, and the words of it that count the frames, the keys and the tracks. */
constexpr uint32_t kHeaderBytes = 48, kFrames = 0, kKeys = 4, kTracks = 28;
/** A track, and the words of it for its encoding and its keys. */
constexpr uint32_t kTrackBytes = 32, kTrackType = 4, kTrackKeys = 12;
/** The parts of the file start at multiples of this. */
constexpr uint32_t kAlign = 16;
constexpr uint32_t kWord = sizeof(uint32_t);
/** The file counts the times of its keys in parts of a second. */
constexpr double kKeyUnitsPerSecond = 60;
constexpr uint32_t kMaxKeys = 65536, kMaxTracks = 1024;
constexpr size_t kMoveWords = kPlaceNumbers, kTurnWords = kTurnNumbers;
constexpr const char *kKind = "animation";
/** Quaternions whose cosine is above this are mixed in a line. */
constexpr double kNear = 0.9995;

/** How the samples of a track are kept. */
enum Encoding : uint32_t { kStill = 0, kTurns = 2, kMoves = 4, kBoth = 8 };

/** Tells whether an encoding has a place for each key. */
bool moves(uint32_t type) {
    return type == kMoves || type == kBoth;
}
/** Tells whether an encoding has a turn for each key. */
bool turns(uint32_t type) {
    return type == kTurns || type == kBoth;
}

/** The next address at which a part of the file starts. */
uint64_t aligned(uint64_t at) {
    return (at + kAlign - 1) / kAlign * kAlign;
}

/** Where the numbers of a track lie. */
struct Track {
    uint32_t type = kStill;
    Stream place{Meaning::place, {}};
    Stream turn{Meaning::turn, {}};
};

/** Where the numbers of an animation lie. */
struct Layout {
    std::vector<uint32_t> keys; /**< The time of each key in 60ths of a second. */
    std::vector<Track> tracks;
    uint64_t end = 0; /**< Where the last track ends. */
};

/** Adds a track whose samples start at an offset, and returns where they end. */
uint64_t add_track(Layout &out, uint32_t type, uint64_t keys, uint64_t at) {
    Track track;
    track.type = type;
    const uint64_t sample = (kMoveWords + kTurnWords) * kWord;
    uint64_t end = at + sample;
    add_element(track.place, at);
    add_element(track.turn, at + kMoveWords * kWord);
    for (uint64_t key = 1; key < keys && type != kStill; ++key) {
        if (moves(type)) {
            add_element(track.place, end);
            end += kMoveWords * kWord;
        }
        if (turns(type)) {
            add_element(track.turn, end);
            end += kTurnWords * kWord;
        }
    }
    out.tracks.push_back(std::move(track));
    return end;
}

/** Reads where everything lies. It never looks at a sample. */
Layout layout_of(std::span<const uint8_t> file) {
    const auto keys = ob_record<uint32_t>(file, kKeys);
    const auto tracks = ob_record<uint32_t>(file, kTracks);
    const bool keyed = keys > 0 && keys <= kMaxKeys;
    const bool tracked = tracks > 0 && tracks <= kMaxTracks;
    if (!keyed || !tracked) {
        throw std::runtime_error("The animation of the disc has no keys or no tracks");
    }
    Layout out;
    for (size_t key = 0; key < keys; ++key) {
        out.keys.push_back(ob_record<uint32_t>(file, kHeaderBytes + key * kWord));
        if (key > 0 && out.keys[key] <= out.keys[key - 1]) {
            throw std::runtime_error("The keys of the animation do not follow one another");
        }
    }
    const uint64_t records = aligned(kHeaderBytes + uint64_t{keys} * kWord);
    uint64_t at = records + uint64_t{tracks} * kTrackBytes;
    for (uint64_t t = 0; t < tracks; ++t) {
        const uint64_t record = records + t * kTrackBytes;
        const auto type = ob_record<uint32_t>(file, record + kTrackType);
        const auto count = ob_record<uint32_t>(file, record + kTrackKeys);
        const bool known = type == kStill || moves(type) || turns(type);
        const bool counted = type == kStill || count == keys;
        if (!known || !counted) {
            throw std::runtime_error("The animation of the disc has a track of an unknown kind");
        }
        out.end = add_track(out, type, keys, at);
        at = aligned(out.end);
    }
    if (out.end > file.size()) {
        throw std::runtime_error("The animation of the disc ends early");
    }
    return out;
}

/** The name of a track. */
std::string name_of(size_t track) {
    return "track " + std::to_string(track);
}

/** What a channel changes about a node. */
const char *path_of(Meaning meaning) {
    return meaning == Meaning::place ? "translation" : "rotation";
}

/** What a channel moves or turns, and the accessor of its times. */
struct Target {
    size_t node = 0;
    size_t times = 0;
    Meaning meaning = Meaning::place;
};

/** Adds a channel that moves or turns a node. */
void add_channel(glb::File &file, Json &animation, const Target &to, const glb::Numbers &numbers) {
    Json &samplers = animation["samplers"];
    Json sampler;
    sampler["input"] = to.times;
    sampler["output"] = add_numbers(file, to.meaning, numbers);
    samplers.push_back(std::move(sampler));
    Json channel;
    channel["sampler"] = samplers.size() - 1;
    channel["target"] = {{"node", to.node}, {"path", path_of(to.meaning)}};
    animation["channels"].push_back(std::move(channel));
}

/** The numbers of a track over time. */
struct Curve {
    std::vector<double> times; /**< In 60ths of a second. */
    glb::Numbers numbers;
};

/** Mixes two samples. A turn takes the shorter way round. */
std::vector<double> mixed(std::span<const double> a, std::span<const double> b, double t) {
    double from = 1 - t, to = t;
    if (a.size() == kTurnWords) {
        double cosine = 0;
        for (size_t i = 0; i < a.size(); ++i) {
            cosine += a[i] * b[i];
        }
        const double side = cosine < 0 ? -1 : 1;
        cosine *= side;
        if (cosine < kNear) {
            const double angle = std::acos(cosine);
            from = std::sin((1 - t) * angle) / std::sin(angle);
            to = std::sin(t * angle) / std::sin(angle);
        }
        to *= side;
    }
    std::vector<double> out;
    for (size_t i = 0; i < a.size(); ++i) {
        out.push_back(from * a[i] + to * b[i]);
    }
    return out;
}

/** The sample of a curve at a time. Before its first and after its last key it stands still. */
std::vector<double> sample(const Curve &curve, double time) {
    const std::span<const double> values = curve.numbers.values;
    const size_t width = curve.numbers.width;
    const auto next = std::ranges::lower_bound(curve.times, time);
    const auto after = static_cast<size_t>(next - curve.times.begin());
    if (next == curve.times.end()) {
        const auto last = values.last(width);
        return {last.begin(), last.end()};
    }
    const auto here = values.subspan(after * width, width);
    if (after == 0 || *next == time) {
        return {here.begin(), here.end()};
    }
    const double before = curve.times[after - 1];
    return mixed(values.subspan((after - 1) * width, width), here,
                 (time - before) / (*next - before));
}

/** The curves of every track of a glb file. */
struct Curves {
    std::vector<Curve> places, turns;
    std::set<uint32_t> keys; /**< The times of the curves that have more than one. */
};

/** Reads the animation of a glb file. */
class Reader {
  public:
    Reader(const glb::File &file, size_t tracks) : file_(file) {
        out_.places.resize(tracks);
        out_.turns.resize(tracks);
        for (size_t node = 0; node < glb::node_count(file); ++node) {
            nodes_.emplace(glb::name_of(glb::node_at(file, node)), node);
        }
        const Json &all = glb::member(file.json, "animations");
        if (!all.is_array() || all.size() != 1) {
            throw std::runtime_error("The glb file must hold one animation");
        }
        for (size_t t = 0; t < tracks; ++t) {
            tracks_.emplace(node_of(t), t);
            rest(t);
        }
        const Json &animation = all.front();
        for (const Json &channel : glb::member(animation, "channels")) {
            add(animation, channel);
        }
    }
    /** Gives the curves away. */
    Curves take() {
        return std::move(out_);
    }

  private:
    /** The node of a track. */
    size_t node_of(size_t track) const {
        const auto at = nodes_.find(name_of(track));
        if (at == nodes_.end()) {
            throw std::runtime_error("The glb file lost the node " + name_of(track));
        }
        return at->second;
    }
    /** The curves of a node that no channel moves. */
    void rest(size_t track) {
        const Json &node = glb::node_at(file_, node_of(track));
        out_.places[track] = still(node, path_of(Meaning::place), {0, 0, 0});
        out_.turns[track] = still(node, path_of(Meaning::turn), {0, 0, 0, 1});
    }
    /** A curve that keeps the place or the turn of a node. */
    static Curve still(const Json &node, const char *name, std::vector<double> other) {
        if (node.contains("matrix")) {
            throw std::runtime_error("The glb file places a track by a matrix");
        }
        const size_t width = other.size();
        if (node.contains(name)) {
            other.clear();
            for (const Json &number : node[name]) {
                other.push_back(number.is_number() ? number.get<double>()
                                                   : std::numeric_limits<double>::quiet_NaN());
            }
        }
        if (other.size() != width) {
            throw std::runtime_error("The glb file places a track with too few numbers");
        }
        return {{0}, {std::move(other), width}};
    }
    /** Takes a channel. Those of other nodes, such as a camera, are no part of the animation. */
    void add(const Json &animation, const Json &channel) {
        const Json &target = glb::member(channel, "target");
        const auto at = tracks_.find(glb::count_or(target, "node", SIZE_MAX));
        const std::string path = glb::text_of(target, "path");
        const bool place = path == path_of(Meaning::place);
        const bool shown = place || path == path_of(Meaning::turn);
        if (at == tracks_.end() || !shown) {
            return;
        }
        const Json &samplers = glb::member(animation, "samplers");
        const size_t index = glb::count_of(channel, "sampler");
        if (index >= samplers.size()) {
            throw std::runtime_error("The glb file has a channel without its keys");
        }
        const Json &sampler = samplers[index];
        if (sampler.contains("interpolation") && sampler["interpolation"] != "LINEAR") {
            throw std::runtime_error("The glb file has keys that are not linear. Sample the "
                                     "animation when you export it");
        }
        (place ? out_.places : out_.turns)[at->second] = curve(sampler, place);
    }
    /** The curve of a sampler. */
    Curve curve(const Json &sampler, bool place) {
        Curve out;
        out.times = glb::numbers(file_, glb::count_of(sampler, "input")).values;
        out.numbers = glb::numbers(file_, glb::count_of(sampler, "output"));
        const size_t width = place ? kMoveWords : kTurnWords;
        const bool whole = out.numbers.width == width && !out.times.empty() &&
                           out.numbers.values.size() == out.times.size() * width;
        if (!whole) {
            throw std::runtime_error("The glb file has keys without all of their numbers");
        }
        for (double &time : out.times) {
            const double frame = std::round(time * kKeyUnitsPerSecond);
            if (!(frame >= 0) || frame > INT32_MAX) {
                throw std::runtime_error("The glb file has a key at no time of the game");
            }
            time = time * kKeyUnitsPerSecond;
            // The game knows whole frames, and a time next to one is that frame.
            time = std::fabs(time - frame) < kSameFrame ? frame : time;
        }
        if (!std::ranges::is_sorted(out.times)) {
            throw std::runtime_error("The keys of the glb file do not follow one another");
        }
        if (out.times.size() > 1) {
            for (const double time : out.times) {
                out_.keys.insert(static_cast<uint32_t>(std::lround(time)));
            }
        }
        return out;
    }

    /** A time this near to a frame, in frames, is the frame. */
    static constexpr double kSameFrame = 0.01;
    const glb::File &file_;
    std::map<std::string, size_t> nodes_;
    std::map<size_t, size_t> tracks_;
    Curves out_;
};

/** The words of a curve at some times. */
std::vector<uint32_t> words_at(const Curve &curve, std::span<const uint32_t> keys,
                               Meaning meaning) {
    glb::Numbers numbers;
    numbers.width = curve.numbers.width;
    for (const uint32_t key : keys) {
        const auto one = sample(curve, key);
        numbers.values.insert(numbers.values.end(), one.begin(), one.end());
    }
    return disc_words(meaning, numbers);
}

/** Tells whether every element is like the first. */
bool still(std::span<const uint32_t> words, size_t width) {
    for (size_t i = width; i < words.size(); ++i) {
        if (words[i] != words[i - width]) {
            return false;
        }
    }
    return true;
}

/** The words of a track at every key. */
struct Samples {
    std::vector<uint32_t> places, turns;
    bool moving = false, turning = false;
};

/** The samples of every track. */
std::vector<Samples> samples_at(const Curves &curves, std::span<const uint32_t> keys) {
    std::vector<Samples> out;
    for (size_t t = 0; t < curves.places.size(); ++t) {
        Samples next{words_at(curves.places[t], keys, Meaning::place),
                     words_at(curves.turns[t], keys, Meaning::turn)};
        next.moving = !still(next.places, kMoveWords);
        next.turning = !still(next.turns, kTurnWords);
        out.push_back(std::move(next));
    }
    return out;
}

/** Tells whether the encodings of the tracks can hold these samples. */
bool holds(const Layout &layout, const std::vector<Samples> &samples) {
    for (size_t t = 0; t < samples.size(); ++t) {
        const uint32_t type = layout.tracks[t].type;
        const bool moved = samples[t].moving && !moves(type);
        const bool turned = samples[t].turning && !turns(type);
        if (moved || turned) {
            return false;
        }
    }
    return true;
}

/** Writes the samples of a stream, and the words that glTF cannot say when it is unchanged. */
void put(std::vector<uint8_t> &file, const Stream &stream, std::vector<uint32_t> words,
         const Json *extras, const std::string &name) {
    words.resize(stream.at.size());
    if (extras != nullptr) {
        (void)mend_words(*extras, name + "/" + attribute_of(stream.meaning), words);
    }
    write_words(file, stream, words);
}

/** Writes the samples of every track. */
void put_all(std::vector<uint8_t> &file, const Layout &layout, const std::vector<Samples> &samples,
             const Json *extras) {
    for (size_t t = 0; t < samples.size(); ++t) {
        put(file, layout.tracks[t].place, samples[t].places, extras, name_of(t));
        put(file, layout.tracks[t].turn, samples[t].turns, extras, name_of(t));
    }
}

/** The encoding that holds samples in the fewest bytes. */
uint32_t encoding_of(const Samples &samples) {
    if (samples.moving) {
        return samples.turning ? kBoth : kMoves;
    }
    return samples.turning ? kTurns : kStill;
}

/** Lays the file out anew. old gives the fields that the glb file does not show. */
std::vector<uint8_t> new_file(std::span<const uint8_t> old, const Layout &layout,
                              const std::vector<uint32_t> &keys,
                              const std::vector<Samples> &samples) {
    const auto words = [&](uint64_t at, uint32_t bytes) {
        return old.subspan(memory_size(at), bytes);
    };
    std::vector<uint8_t> out;
    append(out, words(0, kHeaderBytes));
    const auto put_word = [&](uint64_t at, uint32_t word) {
        const Stream field{Meaning::bind, {static_cast<uint32_t>(at)}};
        write_words(out, field, std::array{word});
    };
    if (keys.back() != layout.keys.back()) {
        put_word(kFrames, keys.back() + 1);
    }
    put_word(kKeys, static_cast<uint32_t>(keys.size()));
    for (const uint32_t key : keys) {
        append(out, key);
    }
    out.resize(memory_size(aligned(out.size())));
    const uint64_t records = aligned(kHeaderBytes + layout.keys.size() * kWord);
    const auto count = static_cast<uint32_t>(keys.size());
    for (size_t t = 0; t < samples.size(); ++t) {
        const uint64_t at = out.size();
        append(out, words(records + t * kTrackBytes, kTrackBytes));
        put_word(at + kTrackType, encoding_of(samples[t]));
        put_word(at + kTrackKeys, count);
    }
    Layout next;
    uint64_t end = out.size();
    for (const Samples &track : samples) {
        end = add_track(next, encoding_of(track), count, aligned(end));
    }
    out.resize(memory_size(aligned(end)));
    put_all(out, next, samples, nullptr);
    return out;
}
} // namespace

std::vector<uint8_t> open_animation(std::span<const uint8_t> disc) {
    const Layout layout = layout_of(disc);
    glb::File file = glb::empty();
    std::vector<float> times;
    for (const uint32_t key : layout.keys) {
        times.push_back(static_cast<float>(key / kKeyUnitsPerSecond));
    }
    const size_t all = glb::add_floats(file, times, {});
    const size_t first = glb::add_floats(file, std::span(times).first(1), {});
    std::vector<Stream> streams;
    for (const Track &track : layout.tracks) {
        streams.insert(streams.end(), {track.place, track.turn});
    }
    Json extras = keep_bytes(disc, kKind, streams, {});
    Json animation;
    for (size_t s = 0; s < streams.size(); ++s) {
        const Stream &stream = streams[s];
        const std::string name = name_of(s / 2);
        if (s % 2 == 0) {
            (void)glb::add_node(file, glb::named(name));
        }
        const auto words = read_words(disc, stream);
        const glb::Numbers numbers = shown_numbers(stream.meaning, words);
        keep_words(extras, name + "/" + attribute_of(stream.meaning),
                   disc_words(stream.meaning, numbers), words);
        const bool one = words.size() == words_of(stream.meaning);
        add_channel(file, animation, {s / 2, one ? first : all, stream.meaning}, numbers);
    }
    (void)glb::add(file, "animations", std::move(animation));
    put_extras(file, std::move(extras));
    return glb::write(file);
}

std::vector<uint8_t> close_animation(std::span<const uint8_t> open, size_t most) {
    const glb::File file = glb::read(open);
    const Json &extras = extras_of(file, kKind);
    std::vector<uint8_t> out = kept_bytes(extras);
    const Layout layout = layout_of(out);
    const Curves curves = Reader(file, layout.tracks.size()).take();
    const std::vector<uint32_t> given(curves.keys.begin(), curves.keys.end());
    // Tracks that all stand still name no key, and then the disc has the times.
    const bool same = given.empty() || given == layout.keys;
    const std::vector<uint32_t> &keys = same ? layout.keys : given;
    const std::vector<Samples> samples = samples_at(curves, keys);
    if (same && holds(layout, samples)) {
        put_all(out, layout, samples, &extras);
    } else {
        out = new_file(out, layout, keys, samples);
    }
    if (out.size() > most) {
        throw std::runtime_error("The changed animation has " + std::to_string(out.size()) +
                                 " bytes and the one of the disc " + std::to_string(most) +
                                 ". Use fewer keys");
    }
    return out;
}

std::vector<FirstKey> first_keys(std::span<const uint8_t> disc) {
    std::vector<FirstKey> out;
    for (const Track &track : layout_of(disc).tracks) {
        // The first sample of a track is whole, whatever the later ones hold.
        out.push_back({ob_record<std::array<float, kMoveWords>>(disc, track.place.at.front()),
                       ob_record<std::array<float, kTurnWords>>(disc, track.turn.at.front())});
    }
    return out;
}

} // namespace df::level
