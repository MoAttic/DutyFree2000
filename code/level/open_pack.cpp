// SPDX-License-Identifier: GPL-3.0-or-later
#include "open_pack.h"
#include "open_export.h"
#include "p4ck.h"
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace df::level {
namespace {

/** A file of a pack as the list names it. The path of a file without a byte is empty. */
struct Listed {
    std::string disc, file, note;
};

/** The files of a pack in the order of its directory. */
std::vector<Listed> files_of(std::string_view list, std::string_view name) {
    try {
        const auto json = nlohmann::json::parse(list);
        if (json.at("schema") != DF_PACK_SCHEMA_VERSION) {
            throw std::runtime_error(std::string(kDiscListFile) + " is of another release");
        }
        std::vector<Listed> files;
        for (const auto &entry : json.at("packs").at(std::string(name))) {
            files.push_back({entry.at("disc").get<std::string>(),
                             entry.at("file").get<std::string>(),
                             entry.at("note").get<std::string>()});
        }
        return files;
    } catch (const nlohmann::json::exception &) {
        throw std::runtime_error(std::string(kDiscListFile) + " does not list " +
                                 std::string(name));
    }
}

/** The disc form of a listed file. */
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
} // namespace

std::vector<uint8_t> build_open_pack(std::string_view list, std::string_view name,
                                     const OpenFileReader &read) {
    const std::vector<Listed> files = files_of(list, name);
    std::vector<std::vector<uint8_t>> forms;
    std::vector<p4ck::Planned> planned;
    for (const Listed &file : files) {
        forms.push_back(disc_form(file, read));
        planned.push_back({file.disc, static_cast<uint32_t>(forms.back().size())});
    }
    const p4ck::Plan plan = p4ck::plan(planned);
    std::vector<uint8_t> out(plan.size);
    std::ranges::copy(plan.header, out.begin());
    std::ranges::copy(plan.directory, out.begin() + plan.directory_at);
    for (size_t i = 0; i < forms.size(); ++i) {
        std::ranges::copy(forms[i], out.begin() + plan.offsets[i]);
    }
    return out;
}

} // namespace df::level
