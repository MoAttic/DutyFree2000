// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "df_elf.h"
#include <array>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace df {

struct Vu1Program {
    std::string name;
    uint32_t entry = 0;
    std::vector<uint8_t> data;
};

uint64_t vu1_micro_hash(std::span<const uint8_t> data);
std::pair<uint32_t, std::vector<uint8_t>> vu1_unpack_upload(std::span<const uint8_t> data);
std::vector<Vu1Program> vu1_extract(const Elf &elf, const std::filesystem::path &units_path);
std::array<uint32_t, 4> vu1_decode_pair(uint32_t lo, uint32_t hi);
std::string vu1_generate(const std::vector<Vu1Program> &programs);

} // namespace df
