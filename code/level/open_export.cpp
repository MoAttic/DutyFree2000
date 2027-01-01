// SPDX-License-Identifier: GPL-3.0-or-later
#include "open_export.h"
#include "host.h"
#include "open_pack.h"
#include "pack_file.h"
#include <algorithm>
#include <cstddef>
#include <functional>
#include <ios>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <utility>

namespace df::level {
namespace {
namespace fs = std::filesystem;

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

/** A file of the disc with its kind, its open path and its bytes. */
struct Found {
    const p4ck::Entry &entry;
    const OpenPlace &place;
    std::vector<uint8_t> bytes;
    bool sole; /**< The edition keeps no other copy of it. */
};

/** Walks every pack in the order of the game. */
struct Walk {
    OpenReport &report;
    /** Gets a file the first time its name is seen. */
    std::function<void(const Found &)> each;
    /** Gets the pack, the disc name and the open path of every file whose open form is there. The
     *  path of a file without a byte is empty. */
    std::function<void(const std::string &, const std::string &, const std::string &)> listed;
    /** The open paths seen, and whether the file was taken. */
    std::map<std::string, bool> done{};
    /** The files listed so far, and the open packs of which a file is not. */
    size_t listings = 0;
    std::vector<std::string> torn{};
    /** The packs that are passed over, since their open files stay as they are. */
    std::map<std::string, std::vector<Listed>> kept{};

    /** Lists a file of a pack. */
    void list(const std::string &name, const p4ck::Entry &entry, const std::string &path) {
        listed(name, entry.name, path);
        ++listings;
    }

    /** Takes one file of a pack. */
    void take(const std::string &name, const PackFile &pack, const p4ck::Entry &entry) {
        const OpenPlace place = open_place(entry.name);
        if (entry.unpacked == 0) {
            list(name, entry, {});
            return;
        }
        if (place.kind == nullptr) {
            report.closed.push_back(entry.name);
            return;
        }
        const auto [at, fresh] = done.try_emplace(place.path, false);
        if (fresh) {
            each({entry, place, load_entry(pack, entry), is_open_pack(name)});
            at->second = true;
            ++report.converted;
        }
        if (at->second) {
            list(name, entry, place.path);
        }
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
            const size_t before = listings;
            for (const p4ck::Entry &entry : pack->entries) {
                guarded(report, entry.name, [&] { take(name, *pack, entry); });
            }
            whole = listings - before == pack->entries.size();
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

/** A text as JSON writes it. */
std::string quoted(const std::string &text) {
    return nlohmann::json(text).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

/** The text of defs/disc.json. */
class DiscList {
  public:
    /** Adds a file of a pack. */
    void add(const std::string &pack, const std::string &disc, const std::string &file,
             const std::string &note) {
        std::string &files = packs_[pack];
        files += files.empty() ? "\n" : ",\n";
        files += R"(      {"disc": )" + quoted(disc) + R"(, "file": )" + quoted(file) +
                 R"(, "note": )" + quoted(note) + "}";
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

OpenReport export_open_files(const fs::path &root) {
    OpenReport report;
    DiscList list;
    std::map<std::string, std::string> notes;
    Walk walk{report,
              [&](const Found &found) {
                  OpenFile open = found.place.kind->open(found.bytes);
                  if (found.sole && found.place.kind->close(open.bytes, open.note) != found.bytes) {
                      throw std::runtime_error("the open form loses a part of the file");
                  }
                  host::make_dirs((root / found.place.path).parent_path());
                  write_file(root / found.place.path, open.bytes);
                  notes[found.place.path] = std::move(open.note);
              },
              [&](const std::string &pack, const std::string &disc, const std::string &file) {
                  list.add(pack, disc, file, file.empty() ? "empty" : notes.at(file));
              }};
    walk.kept = kept_packs(list_text(root));
    walk.take_all(root);
    if (!walk.torn.empty()) {
        throw std::runtime_error("Cannot convert every file of " + walk.torn.front() +
                                 (report.refused.empty() ? "" : ": " + report.refused.back()));
    }
    for (const auto &[pack, files] : walk.kept) {
        for (const Listed &file : files) {
            // A file that an open pack holds too has just been written anew.
            const auto fresh = notes.find(file.file);
            list.add(pack, file.disc, file.file, fresh == notes.end() ? file.note : fresh->second);
        }
    }
    const std::string text = list.text();
    host::make_dirs((root / kDiscListFile).parent_path());
    write_file(root / kDiscListFile, {text.begin(), text.end()});
    return report;
}

OpenReport check_open_files(const fs::path &root, const fs::path &disc) {
    OpenReport report;
    Walk walk{report,
              [&](const Found &found) {
                  const OpenFile open = found.place.kind->open(found.bytes);
                  if (found.place.kind->close(open.bytes, open.note) != found.bytes) {
                      report.differing.push_back(found.entry.name);
                  }
              },
              [](const std::string &, const std::string &, const std::string &) {}};
    walk.take_all(disc);
    compare_open_packs(report, root, disc);
    return report;
}

} // namespace df::level
