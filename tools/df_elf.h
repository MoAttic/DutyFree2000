// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace df {

struct ElfSegment {
    uint32_t type = 0;
    uint32_t offset = 0;
    uint32_t vaddr = 0;
    uint32_t paddr = 0;
    uint32_t filesz = 0;
    uint32_t memsz = 0;
    uint32_t flags = 0;
    uint32_t align = 0;
};

struct ElfSection {
    std::string name;
    uint32_t nameoff = 0;
    uint32_t type = 0;
    uint32_t flags = 0;
    uint32_t addr = 0;
    uint32_t offset = 0;
    uint32_t size = 0;
    uint32_t link = 0;
    uint32_t info = 0;
    uint32_t align = 0;
    uint32_t entsize = 0;
};

struct Syscall {
    bool has_num;
    int num;
    std::string name;
    uint32_t addr;
};

struct ElfSymbol {
    std::string name;
    uint32_t value = 0;
    uint32_t size = 0;
    uint8_t type = 0;
    uint8_t bind = 0;
    uint16_t shndx = 0;
};

class Elf {
  public:
    static Elf from_file(const std::filesystem::path &path);
    explicit Elf(std::vector<uint8_t> bytes);

    uint32_t entry() const {
        return entry_;
    }
    const std::vector<uint8_t> &bytes() const {
        return data_;
    }
    const std::vector<ElfSegment> &segments() const {
        return segments_;
    }
    const std::vector<ElfSection> &sections() const {
        return sections_;
    }

    const ElfSection *section(std::string_view name) const;
    std::vector<ElfSymbol> symbols() const;
    std::vector<Syscall> syscalls(std::pair<uint32_t, uint32_t> range,
                                  const std::vector<ElfSymbol> &symbols) const;
    std::vector<std::pair<uint32_t, uint32_t>> words(uint32_t start, uint32_t end) const;
    std::optional<std::pair<uint32_t, uint32_t>> mdebug_unit_range(std::string_view suffix) const;

    std::span<const uint8_t> view(uint32_t address,
                                  std::optional<size_t> size = std::nullopt) const;
    std::string string_at(uint32_t address) const;

  private:
    std::string cstr_at(size_t offset) const;

    std::vector<uint8_t> data_;
    uint32_t entry_ = 0;
    std::vector<ElfSegment> segments_;
    std::vector<ElfSection> sections_;
};

uint16_t read_u16_le(const uint8_t *p);
uint32_t read_u32_le(const uint8_t *p);
int32_t read_i32_le(const uint8_t *p);
uint32_t read_u32_be(const uint8_t *p);

} // namespace df
