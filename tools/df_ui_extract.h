// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace df {

/** One record of the UI archive with its kind, its name and its payload bytes. */
struct UiRecord {
    uint32_t kind = 0;
    std::string name;
    std::vector<uint8_t> payload;
};

/** Decodes a QPM texture into its width, height, level count, color count and pixel bytes. */
std::vector<uint8_t> decode_qpm_texture(std::span<const uint8_t> data);

/** Reads a byte range of a pack file at an offset and length. */
using PackReader = std::function<std::vector<uint8_t>(size_t offset, size_t size)>;
/** Decodes every QPM texture of a P4CK pack and returns each with its name. */
std::vector<std::pair<std::string, std::vector<uint8_t>>>
extract_pack_textures(const PackReader &read, size_t size);

/** Writes the UI archive of a disc image to a file and returns the record count. */
size_t write_ui_archive(const std::filesystem::path &disc_path,
                        const std::filesystem::path &output_path,
                        const std::optional<std::string> &expected_version,
                        const std::filesystem::path &data_dir);

} // namespace df
