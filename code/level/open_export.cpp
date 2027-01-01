// SPDX-License-Identifier: GPL-3.0-or-later
#include "open_export.h"
#include "host.h"
#include "open_pack.h"
#include "pack_file.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <ios>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>

namespace df::level {
namespace {
namespace fs = std::filesystem;

/** The least match of the open file of a music track, in decibels. Vorbis loses more in noise than
 *  in music. A file of another track, or one that is moved against its own, falls below 0. */
constexpr double kLeastMatch = 3;

/** Tells whether a text is a relative path of lowercase letters, digits, dots, dashes and
 *  underscores in which no part starts with a dot. */
bool plain_path(std::string_view path) {
    char before = '/';
    for (const char c : path) {
        const bool letter = c >= 'a' && c <= 'z';
        const bool digit = c >= '0' && c <= '9';
        const bool mark = c == '_' || c == '-';
        const bool inner = c == '.' || c == '/';
        const bool inside = inner && before != '/';
        const bool word = letter || digit;
        if (!word && !mark && !inside) {
            return false;
        }
        before = c;
    }
    return before != '/';
}

/** Runs a step on a pack or a file and notes why it was refused. A failed read or write goes on. */
void guarded(OpenReport &report, const std::string &name, const std::function<void()> &step) {
    try {
        step();
    } catch (const std::ios_base::failure &) {
        throw;
    } catch (const std::runtime_error &e) {
        report.refused.push_back(name + ": " + e.what());
    }
}

/** A file of a pack with its kind, its open path and its bytes, of which it may have none. */
struct Found {
    const std::string &pack;
    const std::string &name;
    const OpenPlace &place;
    std::vector<uint8_t> bytes;
};

/** Walks every pack in the order of the game. */
struct Walk {
    OpenReport &report;
    /** Gets every file that has an open form or no byte. */
    std::function<void(const Found &)> each;
    /** The packs that are passed over, since their open files stay as they are. */
    std::map<std::string, std::vector<Listed>> kept{};
    /** The files taken so far, and the open packs of which a file is not. */
    size_t taken = 0;
    std::vector<std::string> torn{};

    /** Takes one file of a pack. */
    void take(const std::string &name, const PackFile &pack, const p4ck::Entry &entry) {
        const OpenPlace place = open_place(entry.name);
        const bool bare = entry.unpacked == 0;
        if (place.kind == nullptr && !bare) {
            report.closed.push_back(entry.name);
            return;
        }
        each({name, entry.name, place, bare ? std::vector<uint8_t>() : load_entry(pack, entry)});
        ++taken;
    }
    /** Takes the files of one pack. A file that is no pack is passed over. */
    void take_pack(const fs::path &path) {
        const std::string name = name_on_disc(path);
        if (kept.contains(name)) {
            return;
        }
        bool whole = false;
        guarded(report, name, [&] {
            const std::optional<PackFile> pack = open_pack(path);
            if (!pack) {
                return;
            }
            const size_t before = taken;
            for (const p4ck::Entry &entry : pack->entries) {
                guarded(report, entry.name, [&] { take(name, *pack, entry); });
            }
            whole = taken - before == pack->entries.size();
        });
        if (!whole && is_open_pack(name)) {
            torn.push_back(name);
        }
    }
    /** Takes the files of every pack under root/PAK. */
    void take_all(const fs::path &root) {
        for (const fs::path &path : packs_of(root)) {
            take_pack(path);
        }
    }
};

/** Writes the open files of an edition and gives each file of the disc its own. */
class Writer {
  public:
    /** kept names the packs whose open files stay as they are. */
    Writer(fs::path root, const std::map<std::string, std::vector<Listed>> &kept)
        : root_(std::move(root)), keeps_edits_(!kept.empty()) {
        for (const auto &[pack, files] : kept) {
            for (const Listed &file : files) {
                kept_.insert(file.file);
            }
        }
    }

    /** Gives a file its open file, and writes that one unless it is there. */
    Listed put(const Found &found) {
        const OpenKind &kind = *found.place.kind;
        OpenFile open = kind.open(found.bytes);
        if (is_open_pack(found.pack) && kind.close(open.bytes, open.note) != found.bytes) {
            throw std::runtime_error("the open form loses a part of the file");
        }
        const Sum sum{found.bytes.size(), p4ck::crc32(found.bytes)};
        uint32_t number = 1;
        std::string path = found.place.path;
        while (!takes(path, found, open, sum)) {
            path = found.place.path;
            path.insert(path.size() - kind.suffix.size(), "." + std::to_string(++number));
        }
        return {found.name, std::move(path), std::move(open.note)};
    }

    /** The open files that the files given so far have. */
    size_t count() const {
        return written_.size();
    }

  private:
    /** The size and the checksum of a file of the disc. */
    using Sum = std::pair<size_t, uint32_t>;

    /** Lets a file have an open path, unless another one with other bytes has it. */
    bool takes(const std::string &path, const Found &found, const OpenFile &open, const Sum &sum) {
        if (const auto other = written_.find(path); other != written_.end()) {
            return other->second == sum;
        }
        if (kept_.contains(path)) {
            return form_at(path, found, open.note) == found.bytes;
        }
        if (!keeps_edits_ || !usable(path, found, open.note)) {
            host::make_dirs((root_ / path).parent_path());
            write_file(root_ / path, open.bytes);
        }
        written_.emplace(path, sum);
        return true;
    }

    /** The disc form of an open file that is there, or nothing when it gives none. */
    std::optional<std::vector<uint8_t>> form_at(const std::string &path, const Found &found,
                                                std::string_view note) const {
        try {
            return found.place.kind->close(files_under(root_)(path), note);
        } catch (const std::ios_base::failure &) {
            throw;
        } catch (const std::runtime_error &) {
            return std::nullopt;
        }
    }

    /** Tells whether the game can use the open file that is there. In a pack that it keeps in
     *  memory the file must not need more of it than the one of the disc. */
    bool usable(const std::string &path, const Found &found, std::string_view note) const {
        const auto form = form_at(path, found, note);
        if (!form) {
            return false;
        }
        return room_of(found.pack) == 0 || form->size() <= found.bytes.size();
    }

    fs::path root_;
    bool keeps_edits_;
    std::set<std::string> kept_;
    std::map<std::string, Sum> written_;
};

/** A text as JSON writes it. */
std::string quoted(const std::string &text) {
    return nlohmann::json(text).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

/** The text of defs/disc.json. */
class DiscList {
  public:
    /** Adds a file of a pack. */
    void add(const std::string &pack, const Listed &file) {
        std::string &files = packs_[pack];
        files += files.empty() ? "\n" : ",\n";
        files += R"(      {"disc": )" + quoted(file.disc) + R"(, "file": )" + quoted(file.file) +
                 R"(, "note": )" + quoted(file.note) + "}";
    }
    /** The whole text. */
    std::string text() const {
        std::string packs;
        for (const auto &[pack, files] : packs_) {
            packs += packs.empty() ? "\n" : ",\n";
            packs += "    " + quoted(pack) + ": [" + files + "\n    ]";
        }
        return "{\n  \"schema\": " + std::to_string(DF_PACK_SCHEMA_VERSION) + ",\n  \"packs\": {" +
               packs + "\n  }\n}\n";
    }

  private:
    std::map<std::string, std::string> packs_;
};

/** The text of the list of an edition, or nothing when it has none. */
std::string list_text(const fs::path &root) {
    if (!host::is_file(root / kDiscListFile)) {
        return {};
    }
    const std::vector<uint8_t> list = files_under(root)(kDiscListFile);
    return {list.begin(), list.end()};
}

/** Tells whether a built pack has the files of the one of the disc, each at its place. */
bool same_pack(const std::vector<uint8_t> &built, const PackFile &disc) {
    const auto read = [&built](size_t offset, size_t size) {
        const auto from = built.begin() + static_cast<std::ptrdiff_t>(offset);
        return std::vector<uint8_t>(from, from + static_cast<std::ptrdiff_t>(size));
    };
    const std::vector<p4ck::Entry> entries = p4ck::directory(read, built.size());
    return std::ranges::equal(entries, disc.entries, [&](const auto &ours, const auto &theirs) {
        const bool placed = ours.name == theirs.name && ours.offset == theirs.offset;
        return placed && read(ours.offset, ours.stored) == load_entry(disc, theirs);
    });
}

/** Holds the open packs of a disc to those that the game gets from the open files of an edition. */
void compare_open_packs(OpenReport &report, const fs::path &root, const fs::path &disc) {
    const std::string list = list_text(root);
    for (const fs::path &path : packs_of(disc)) {
        const std::string name = name_on_disc(path);
        if (!is_open_pack(name)) {
            continue;
        }
        guarded(report, name, [&] {
            const std::optional<PackFile> pack = open_pack(path);
            if (!pack || !same_pack(build_open_pack(list, name, files_under(root)), *pack)) {
                report.differing.push_back(name);
            }
        });
    }
}

/** Holds the music tracks of a disc to their open files in an edition. */
void compare_music(OpenReport &report, const fs::path &root, const DiscMusic &music) {
    for (const std::string &track : music.tracks) {
        const std::string name = std::string(kMusicList) + "/" + track;
        guarded(report, name, [&] {
            const double match =
                music_match(music.read(track), files_under(root)(music_path(track).value()));
            report.least_match = report.tracks == 0 ? match : std::min(report.least_match, match);
            ++report.tracks;
            if (match < kLeastMatch) {
                report.differing.push_back(name);
            }
        });
    }
}
} // namespace

OpenPlace open_place(std::string_view disc_name) {
    const std::string name = lower(std::string(disc_name));
    for (const OpenKind &kind : open_kinds()) {
        if (!name.starts_with(kind.disc_folder) || !name.ends_with(kind.disc_suffix)) {
            continue;
        }
        const size_t start = kind.disc_folder.size();
        const size_t end = name.size() - kind.disc_suffix.size();
        const std::string stem = end > start ? name.substr(start, end - start) : std::string();
        if (!plain_path(stem)) {
            throw std::runtime_error("the name cannot be a path of a pack");
        }
        return {&kind, std::string(kind.folder) + stem + std::string(kind.suffix)};
    }
    return {};
}

OpenReport export_open_files(const fs::path &root, const DiscMusic &music) {
    OpenReport report;
    DiscList list;
    const auto kept = kept_packs(list_text(root));
    Writer writer(root, kept);
    Walk walk{report,
              [&](const Found &found) {
                  list.add(found.pack, found.bytes.empty() ? Listed{found.name, {}, "empty"}
                                                           : writer.put(found));
              },
              kept};
    walk.take_all(root);
    if (!walk.torn.empty()) {
        throw std::runtime_error("Cannot convert every file of " + walk.torn.front() +
                                 (report.refused.empty() ? "" : ": " + report.refused.back()));
    }
    report.converted = static_cast<uint32_t>(writer.count());
    const std::string songs(kMusicList);
    if (!kept.contains(songs)) {
        for (const Listed &file : export_music(root, music)) {
            list.add(songs, file);
            ++report.converted;
        }
    }
    for (const auto &[pack, files] : kept) {
        for (const Listed &file : files) {
            list.add(pack, file);
        }
    }
    const std::string text = list.text();
    host::make_dirs((root / kDiscListFile).parent_path());
    write_file(root / kDiscListFile, {text.begin(), text.end()});
    return report;
}

OpenReport check_open_files(const fs::path &root, const fs::path &disc, const DiscMusic &music) {
    OpenReport report;
    Walk walk{report, [&](const Found &found) {
                  if (found.bytes.empty()) {
                      return;
                  }
                  const OpenFile open = found.place.kind->open(found.bytes);
                  if (found.place.kind->close(open.bytes, open.note) != found.bytes) {
                      report.differing.push_back(found.name);
                  }
                  ++report.converted;
              }};
    walk.take_all(disc);
    compare_open_packs(report, root, disc);
    compare_music(report, root, music);
    return report;
}

} // namespace df::level
