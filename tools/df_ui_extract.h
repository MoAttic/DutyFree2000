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

struct UiRecord {
    uint32_t kind = 0;
    std::string name;
    std::vector<uint8_t> payload;
};

std::vector<uint8_t> decode_qpm_texture(std::span<const uint8_t> data);

using PackReader = std::function<std::vector<uint8_t>(size_t offset, size_t size)>;
std::vector<std::pair<std::string, std::vector<uint8_t>>>
extract_pack_textures(const PackReader &read, size_t size);

size_t write_ui_archive(const std::filesystem::path &disc_path,
                        const std::filesystem::path &output_path,
                        const std::optional<std::string> &expected_version,
                        const std::filesystem::path &data_dir);

} // namespace df
