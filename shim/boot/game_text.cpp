// SPDX-License-Identifier: GPL-3.0-or-later
#include "boot/game_text.h"
#include "boot/game_open_packs.h"
#include "df_elf.h"
#include "qcommon/com_pack.h"
#include "ui_string_tables.h"
#include <algorithm>
#include <cstring>
#include <format>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <vector>
extern "C" {
#include <motech/pack.h>
}

namespace dfs::text {
namespace {
using nlohmann::json;

/** The memory for moved texts: the upper half of what the console keeps for its kernel. No program
 *  has anything below 0x100000. */
constexpr uint32_t kRoomStart = 0x00080000, kRoomEnd = 0x00100000;
constexpr uint32_t kPointerBytes = 4;
/** UTF-8: the first byte past ASCII, the first code past Latin-1, and the two bytes between. */
constexpr uint32_t kAsciiEnd = 0x80, kLatinEnd = 0x100;
constexpr uint32_t kLeadMask = 0xe0, kTwoByteLead = 0xc0, kLeadBits = 0x1f, kLowBits = 0x3f;
constexpr int kContinuationBits = 6;
/** The characters of a SHA 256 digest in hex, with the end of the string. */
constexpr size_t kHexBytes = 65;

std::string g_rules;

/** The path of the file of a language in a pack or a mod. */
std::string path_of(std::string_view language) {
    return std::string(installer::kTextFolder) + "/" + std::string(language) + ".json";
}

/** How an error names one text of a file. */
std::string text_name(const std::string &file, const std::string &key) {
    return file + " text " + key;
}

/** The Latin-1 text of the program from the UTF-8 text of a file, which the parser has checked. */
std::string latin1(const json &value, const std::string &name) {
    if (!value.is_string()) {
        throw std::runtime_error(name + " is no text");
    }
    const auto &utf8 = value.get_ref<const std::string &>();
    std::string out;
    for (size_t at = 0; at < utf8.size(); ++at) {
        uint32_t code = static_cast<uint8_t>(utf8[at]);
        if (code >= kAsciiEnd) {
            // Two bytes reach every character of Latin-1. A longer one starts above them.
            const bool two = (code & kLeadMask) == kTwoByteLead && at + 1 < utf8.size();
            code = two ? ((code & kLeadBits) << kContinuationBits) |
                             (static_cast<uint8_t>(utf8[++at]) & kLowBits)
                       : kLatinEnd;
        }
        if (code == 0 || code >= kLatinEnd) {
            throw std::runtime_error(name + " has a character that the game cannot draw");
        }
        out += static_cast<char>(code);
    }
    return out;
}

/** The texts of the file of a language, or nothing when no layer has one. */
std::optional<json> file_texts(const std::optional<PackLayers> &pack, const ModSet &mods,
                               std::string_view language) {
    const std::string path = path_of(language);
    const auto bytes = layered_file(pack, mods, path);
    if (!bytes) {
        return std::nullopt;
    }
    json file = json::parse(bytes->begin(), bytes->end(), nullptr, false);
    const bool two_keys = file.is_object() && file.size() == 2 && file.contains("strings");
    if (!two_keys || file.value("language", json()) != language) {
        throw std::runtime_error(path + " must hold only \"language\": \"" + std::string(language) +
                                 "\" and \"strings\"");
    }
    return std::move(file["strings"]);
}

/** The memory of the guest and the texts that have changed in it. */
class Memory {
  public:
    explicit Memory(std::span<uint8_t> ram) : ram_(ram) {}

    /** Points the entries of a language table at the texts of its file. */
    void table(const installer::LanguageTable &at, const json &texts) {
        const size_t count = at.size / kPointerBytes;
        const std::string name = path_of(at.language);
        if (!texts.is_array() || texts.size() != count) {
            throw std::runtime_error(name + " must list " + std::to_string(count) + " texts");
        }
        for (size_t i = 0; i < count; ++i) {
            const uint32_t entry = at.address + static_cast<uint32_t>(i) * kPointerBytes;
            uint32_t old = 0;
            std::memcpy(&old, bytes(entry, kPointerBytes), sizeof old);
            const std::string value = latin1(texts[i], text_name(name, std::to_string(i)));
            if (value == text_at(old)) {
                continue;
            }
            const uint32_t moved = place(value);
            std::memcpy(bytes(entry, kPointerBytes), &moved, sizeof moved);
            note(entry, value);
        }
    }

    /** Writes the texts of the file of the edition without tables where the program has them. */
    void in_place(const df::Elf &elf, const json &texts) {
        const std::string name = path_of(installer::kUntabledLanguage);
        const df::ElfSection *data = elf.section(".rodata");
        if (data == nullptr) {
            throw std::runtime_error("The program has no read-only data");
        }
        const auto disc = elf.terminated_strings(*data);
        if (!texts.is_object() || texts.size() != disc.size()) {
            throw std::runtime_error(name + " must name " + std::to_string(disc.size()) + " texts");
        }
        for (const auto &[address, old] : disc) {
            const std::string key = std::format("0x{:08x}", address);
            if (!texts.contains(key)) {
                throw std::runtime_error(name + " lacks the text " + key);
            }
            const std::string value = latin1(texts[key], text_name(name, key));
            if (value == old) {
                continue;
            }
            if (value.size() > old.size()) {
                throw std::runtime_error(text_name(name, key) + " may have at most " +
                                         std::to_string(old.size()) + " characters");
            }
            uint8_t *to = bytes(address, old.size());
            std::fill_n(to, old.size(), uint8_t{0});
            std::ranges::copy(value, to);
            note(address, value);
        }
    }

    /** The digest of the changes, empty without one. */
    std::string digest() const {
        if (changes_.empty()) {
            return {};
        }
        MoTechDigest digest{};
        motech_pack_sha256(reinterpret_cast<const uint8_t *>(changes_.data()), changes_.size(),
                           &digest);
        char hex[kHexBytes];
        motech_pack_digest_hex(&digest, hex);
        return hex;
    }

  private:
    uint8_t *bytes(uint32_t address, size_t size) const {
        if (address > ram_.size() || size > ram_.size() - address) {
            throw std::runtime_error("A text of the program lies outside its memory");
        }
        return ram_.data() + address;
    }
    /** The text at an address, empty for address zero. */
    std::string_view text_at(uint32_t address) const {
        if (address == 0) {
            return {};
        }
        const auto *first = reinterpret_cast<const char *>(bytes(address, 1));
        const auto *end = static_cast<const char *>(std::memchr(first, 0, ram_.size() - address));
        if (end == nullptr) {
            throw std::runtime_error("A text of the program has no end");
        }
        return {first, end};
    }
    /** Puts a text into the room, once for each distinct one. */
    uint32_t place(const std::string &value) {
        const auto [found, fresh] = placed_.try_emplace(value, next_);
        if (fresh) {
            const auto size = static_cast<uint32_t>(value.size() + 1);
            if (size > kRoomEnd - next_) {
                throw std::runtime_error("The changed texts need more memory than is free");
            }
            std::memcpy(bytes(next_, size), value.c_str(), size);
            next_ += size;
        }
        return found->second;
    }
    void note(uint32_t address, const std::string &value) {
        changes_ += std::format("{:08x}", address) + value + '\0';
    }

    std::span<uint8_t> ram_;
    std::map<std::string, uint32_t> placed_;
    std::string changes_;
    uint32_t next_ = kRoomStart;
};
} // namespace

void install(const std::filesystem::path &folder, const ModSet &mods, std::string_view edition,
             const df::Elf &elf, std::span<uint8_t> ram) {
    std::optional<PackLayers> pack;
    if (read_pack_manifest(folder)) {
        pack.emplace(folder);
    }
    Memory memory(ram);
    bool tables = false;
    for (const auto &table : installer::kLanguageTables) {
        if (table.edition != edition) {
            continue;
        }
        tables = true;
        if (const auto texts = file_texts(pack, mods, table.language)) {
            memory.table(table, *texts);
        }
    }
    if (!tables) {
        if (const auto texts = file_texts(pack, mods, installer::kUntabledLanguage)) {
            memory.in_place(elf, *texts);
        }
    }
    g_rules = memory.digest();
}

const std::string &rules() {
    return g_rules;
}

} // namespace dfs::text
