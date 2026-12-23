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

/** The fields vu1_decode_pair returns: upper opcode, its form, lower opcode and its special. */
inline constexpr size_t kVu1DecodedFields = 4;

/** One VU1 micro program with its name, its entry address and its upload payload. */
struct Vu1Program {
    std::string name;
    uint32_t entry = 0;
    std::vector<uint8_t> data;
};

/** Hashes the bytes of a micro program with 64 bit FNV-1a. */
uint64_t vu1_micro_hash(std::span<const uint8_t> data);
/** Reads the MPG upload commands of a data block and returns the entry address and the payload. */
std::pair<uint32_t, std::vector<uint8_t>> vu1_unpack_upload(std::span<const uint8_t> data);
/** Extracts the VU1 programs that a units file names from the ELF image. */
std::vector<Vu1Program> vu1_extract(const Elf &elf, const std::filesystem::path &units_path);
/** Decodes the opcode fields of one lower and upper instruction pair. */
std::array<uint32_t, kVu1DecodedFields> vu1_decode_pair(uint32_t lo, uint32_t hi);
/** Generates the source text of the compiled program table for the given programs. */
std::string vu1_generate(const std::vector<Vu1Program> &programs);

} // namespace df
