// SPDX-License-Identifier: GPL-3.0-or-later
#include "open_export.h"
#include "host.h"
#include "pack_file.h"
#include <functional>
#include <ios>
#include <map>
#include <optional>
#include <stdexcept>
#include <utility>

namespace df::level {
namespace {
namespace fs = std::filesystem;

/** What the setup puts before the name of a pack, since Windows reserves some names. */
constexpr std::string_view kPackPrefix = "asset-";

/** Tells whether a text is a relative path of lowercase letters, digits, dots, dashes and
 *  underscores in which no part starts with a dot. */
bool plain_path(std::string_view path) {
    char before = '/';
    for (const char c : path) {
        const bool letter = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        const bool mark = c == '_' || c == '-' || (c == '.' && before != '/');
        const bool slash = c == '/' && before != '/';
        if (!letter && !mark && !slash) {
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
};

/** Walks every pack in the order of the game. each gets a file the first time its name is seen, and
 *  listed gets every file whose open form is there. */
void walk(const fs::path &root, OpenReport &report, const std::function<void(const Found &)> &each,
          const std::function<void(const std::string &, const std::string &, const std::string &)>
              &listed) {
    std::map<std::string, bool> done; // Open paths, and whether the file was taken.
    for (const fs::path &path : packs_of(root)) {
        const std::string name = path.filename().string();
        std::optional<PackFile> pack;
        guarded(report, name, [&] { pack = open_pack(path); });
        for (const p4ck::Entry &entry : pack ? pack->entries : std::vector<p4ck::Entry>{}) {
            guarded(report, entry.name, [&] {
                const OpenPlace place = open_place(entry.name);
                if (place.kind == nullptr) {
                    report.closed.push_back(entry.name);
                    return;
                }
                const auto [at, fresh] = done.try_emplace(place.path, false);
                if (fresh) {
                    each({entry, place, load_entry(*pack, entry)});
                    at->second = true;
                    ++report.converted;
                }
                if (at->second) {
                    listed(name, entry.name, place.path);
                }
            });
        }
    }
}

/** The text of defs/disc.json. Every name in it is plain, so none needs an escape. */
class DiscList {
  public:
    /** Adds a file of a pack. */
    void add(const std::string &pack, const std::string &disc, const std::string &file,
             const std::string &note) {
        std::string &files =
            packs_[pack.substr(pack.starts_with(kPackPrefix) ? kPackPrefix.size() : size_t{0})];
        files += files.empty() ? "\n" : ",\n";
        files += R"(    {"disc": ")" + disc + R"(", "file": ")" + file + R"(", "note": ")" + note +
                 "\"}";
    }
    /** The whole text. */
    std::string text() const {
        std::string out = "{";
        for (const auto &[pack, files] : packs_) {
            out += out.size() > 1 ? ",\n" : "\n";
            out += "  \"" + pack + "\": [" + files + "\n  ]";
        }
        return out + "\n}\n";
    }

  private:
    std::map<std::string, std::string> packs_;
};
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
    walk(
        root, report,
        [&](const Found &found) {
            OpenFile open = found.place.kind->open(found.bytes);
            host::make_dirs((root / found.place.path).parent_path());
            write_file(root / found.place.path, open.bytes);
            notes[found.place.path] = std::move(open.note);
        },
        [&](const std::string &pack, const std::string &disc, const std::string &file) {
            list.add(pack, disc, file, notes.at(file));
        });
    const std::string text = list.text();
    host::make_dirs(root / "defs");
    write_file(root / "defs" / "disc.json", {text.begin(), text.end()});
    return report;
}

OpenReport check_open_files(const fs::path &root) {
    OpenReport report;
    walk(
        root, report,
        [&](const Found &found) {
            const OpenFile open = found.place.kind->open(found.bytes);
            if (found.place.kind->close(open.bytes, open.note) != found.bytes) {
                report.differing.push_back(found.entry.name);
            }
        },
        [](const std::string &, const std::string &, const std::string &) {});
    return report;
}

} // namespace df::level
