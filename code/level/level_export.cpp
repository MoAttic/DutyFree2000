// SPDX-License-Identifier: GPL-3.0-or-later
#include "level_export.h"
#include "host.h"
#include "level_scene.h"
#include "p4ck.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <ios>
#include <optional>
#include <set>
#include <string_view>

namespace df::level {
namespace {
namespace fs = std::filesystem;

constexpr uint32_t kMaxLevelBytes = 64u * 1024u * 1024u;
constexpr size_t kPackHeadBytes = 12;
/** The folder of the stage that takes the light scenes. */
constexpr const char *kLevelsFolder = "levels";

/** The level number of a pack entry that is a level background file. */
std::optional<uint32_t> level_of(std::string name) {
    for (char &c : name) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    constexpr std::string_view kPrefix = "bg/level";
    if (!name.starts_with(kPrefix)) {
        return std::nullopt;
    }
    uint32_t number = 0;
    const char *begin = name.data() + kPrefix.size();
    if (std::from_chars(begin, name.data() + name.size(), number).ec != std::errc{}) {
        return std::nullopt;
    }
    const std::string digits = std::to_string(number);
    if (name != std::string(kPrefix) + digits + "/level" + digits + ".raw") {
        return std::nullopt;
    }
    return number;
}

/** A reader of byte ranges of a file. */
p4ck::Reader reader_of(std::istream &in) {
    return [&in](size_t offset, size_t size) {
        std::vector<uint8_t> bytes(size);
        in.seekg(static_cast<std::streamoff>(offset));
        in.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(size));
        return bytes;
    };
}

/** Writes one form of a light scene. */
void write(const fs::path &path, const std::vector<uint8_t> &bytes) {
    auto out = host::create(path);
    out->write(reinterpret_cast<const char *>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    out->flush();
}

/** Decodes one level entry and writes its files. Both forms are built before either is written. */
void export_level(const fs::path &root, const p4ck::Reader &read, const p4ck::Entry &entry,
                  uint32_t number) {
    if (entry.unpacked > kMaxLevelBytes || entry.stored > kMaxLevelBytes) {
        throw Refused("level file is too large");
    }
    const auto file = p4ck::unpack(read(entry.offset, entry.stored), entry);
    // Story and arcade levels never call roomlightSet, so none of their rooms is live.
    const Scene scene = decode(file, {});
    const auto binary = encode(scene, MOTECH_LIGHT_FILE_BINARY);
    const auto json = encode(scene, MOTECH_LIGHT_FILE_JSON);
    const std::string name = "level" + std::to_string(number) + ".light_scene";
    write(root / kLevelsFolder / (name + ".bin"), binary);
    write(root / kLevelsFolder / (name + ".json"), json);
}

/** Exports the levels of one pack that no earlier pack held. Other files are not packs. */
void export_pack(const fs::path &root, const fs::path &pack, std::set<uint32_t> &seen,
                 ExportReport &report) {
    const uint64_t size = host::size(pack);
    if (size < kPackHeadBytes) {
        return;
    }
    const auto in = host::open_read(pack);
    const p4ck::Reader read = reader_of(*in);
    // The game passes over a file without the magic.
    if (!p4ck::is_pack(read(0, kPackHeadBytes))) {
        return;
    }
    std::string subject = pack.filename().string();
    try {
        for (const p4ck::Entry &entry : p4ck::directory(read, size)) {
            const auto number = level_of(entry.name);
            if (!number || !seen.insert(*number).second) {
                continue;
            }
            subject = "level " + std::to_string(*number);
            try {
                export_level(root, read, entry, *number);
                ++report.levels;
            } catch (const std::ios_base::failure &) {
                throw;
            } catch (const std::runtime_error &e) {
                report.refused.push_back(subject + ": " + e.what());
            }
        }
    } catch (const std::ios_base::failure &) {
        throw;
    } catch (const std::runtime_error &e) {
        report.refused.push_back(subject + ": " + e.what());
    }
}

} // namespace

ExportReport export_lighting(const fs::path &root) {
    ExportReport report;
    std::vector<fs::path> packs = host::list(root / "PAK");
    std::sort(packs.begin(), packs.end());
    host::make_dirs(root / kLevelsFolder);
    std::set<uint32_t> seen;
    for (const fs::path &pack : packs) {
        export_pack(root, pack, seen, report);
    }
    return report;
}

} // namespace df::level
