// SPDX-License-Identifier: GPL-3.0-or-later
#include "open_pack.h"
#include "open_export.h"
#include <cstddef>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <utility>

namespace df::level {
namespace {

/** The keys of the list. */
constexpr const char *kSchema = "schema", *kPacks = "packs";

/** Everything that a list of an open edition names, with the schema since when it does. */
std::vector<std::pair<std::string, int>> listed_since() {
    std::vector<std::pair<std::string, int>> names{{std::string(kMusicList), kMusicSince}};
    for (const OpenPack &pack : kOpenPacks) {
        names.emplace_back(pack.name, pack.since);
    }
    return names;
}

/** The files that the entries of a pack name. */
std::vector<Listed> files_of(const nlohmann::json &entries) {
    std::vector<Listed> files;
    for (const auto &entry : entries) {
        files.push_back({entry.at("disc").get<std::string>(), entry.at("file").get<std::string>(),
                         entry.at("note").get<std::string>()});
    }
    return files;
}
} // namespace

std::vector<Listed> listed_files(std::string_view list, std::string_view name) {
    try {
        const auto json = nlohmann::json::parse(list);
        if (json.at(kSchema) != DF_PACK_SCHEMA_VERSION) {
            throw std::runtime_error(std::string(kDiscListFile) + " is of another release");
        }
        return files_of(json.at(kPacks).at(std::string(name)));
    } catch (const nlohmann::json::exception &) {
        throw std::runtime_error(std::string(kDiscListFile) + " does not list " +
                                 std::string(name));
    }
}

std::map<std::string, std::vector<Listed>> kept_packs(std::string_view list) {
    std::map<std::string, std::vector<Listed>> kept;
    try {
        const auto json = nlohmann::json::parse(list);
        const int schema = json.at(kSchema).get<int>();
        if (schema < kFirstKeptSchema || schema >= DF_PACK_SCHEMA_VERSION) {
            return {};
        }
        for (const auto &[name, entries] : json.at(kPacks).items()) {
            kept.emplace(name, files_of(entries));
        }
        for (const auto &[name, since] : listed_since()) {
            if (since > schema) {
                kept.erase(name);
            } else if (!kept.contains(name)) {
                return {};
            }
        }
    } catch (const nlohmann::json::exception &) {
        return {};
    }
    return kept;
}

std::vector<uint8_t> disc_form(const Listed &listed, const OpenFileReader &read) {
    if (listed.file.empty()) {
        return {};
    }
    const OpenKind *const kind = open_place(listed.disc).kind;
    if (kind == nullptr) {
        throw std::runtime_error(listed.disc + " has no open form");
    }
    const std::vector<uint8_t> open = read(listed.file);
    try {
        return kind->close(open, listed.note);
    } catch (const std::runtime_error &e) {
        throw std::runtime_error(listed.file + ": " + e.what());
    }
}

p4ck::Plan plan_pack(std::string_view name, std::span<const p4ck::Planned> files) {
    const uint32_t room = room_of(name);
    p4ck::Plan plan = p4ck::plan(files, room == 0 ? p4ck::Held::OnDisc : p4ck::Held::InMemory);
    if (room != 0 && plan.size > room) {
        throw std::runtime_error("The files of " + std::string(name) + " take " +
                                 std::to_string(plan.size) + " bytes and the game has room for " +
                                 std::to_string(room) + ". Make an edited file smaller");
    }
    return plan;
}

std::vector<uint8_t> build_open_pack(std::string_view list, std::string_view name,
                                     const OpenFileReader &read) {
    const std::vector<Listed> files = listed_files(list, name);
    std::vector<std::vector<uint8_t>> forms;
    std::vector<p4ck::Planned> planned;
    for (const Listed &file : files) {
        forms.push_back(disc_form(file, read));
        planned.push_back({file.disc, static_cast<uint32_t>(forms.back().size())});
    }
    const p4ck::Plan plan = plan_pack(name, planned);
    std::vector<uint8_t> out(plan.size);
    std::ranges::copy(plan.header, out.begin());
    std::ranges::copy(plan.directory, out.begin() + static_cast<std::ptrdiff_t>(plan.directory_at));
    for (size_t i = 0; i < forms.size(); ++i) {
        std::ranges::copy(forms[i], out.begin() + static_cast<std::ptrdiff_t>(plan.offsets[i]));
    }
    return out;
}

} // namespace df::level
