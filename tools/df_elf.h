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

/** One program header of an ELF file with its file extent and memory extent. */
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

/** One section header of an ELF file with its resolved name. */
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

/** One syscall instruction with the number loaded before it, when one is found. */
struct Syscall {
    bool has_num;
    int num;
    std::string name;
    uint32_t addr;
};

/** One entry of the ELF symbol table. */
struct ElfSymbol {
    std::string name;
    uint32_t value = 0;
    uint32_t size = 0;
    uint8_t type = 0;
    uint8_t bind = 0;
    uint16_t shndx = 0;
};

/** A 32 bit little endian ELF file held in memory with its segments, sections and symbols. */
class Elf {
  public:
    /** Parses ELF bytes. Throws when the header, a table or a section name is invalid. */
    explicit Elf(std::vector<uint8_t> bytes);

    /** The entry address from the ELF header. */
    uint32_t entry() const {
        return entry_;
    }
    /** The raw bytes of the file. */
    const std::vector<uint8_t> &bytes() const {
        return data_;
    }
    /** The program headers in file order. */
    const std::vector<ElfSegment> &segments() const {
        return segments_;
    }
    /** The section headers in file order. */
    const std::vector<ElfSection> &sections() const {
        return sections_;
    }

    /** Finds a section by name, or null when the file has none. */
    const ElfSection *section(std::string_view name) const;
    /** Reads the symbol table, or returns none when the file has no symbol table. */
    std::vector<ElfSymbol> symbols() const;
    /** Lists the syscall instructions in an address range with the number loaded before each. */
    std::vector<Syscall> syscalls(std::pair<uint32_t, uint32_t> range,
                                  const std::vector<ElfSymbol> &symbols) const;
    /** Reads the words of an address range that loadable segments back with file data. */
    std::vector<std::pair<uint32_t, uint32_t>> words(uint32_t start, uint32_t end) const;
    /** Finds the address range of the unit whose debug file name ends with the suffix. */
    std::optional<std::pair<uint32_t, uint32_t>> mdebug_unit_range(std::string_view suffix) const;

    /** A view of file backed bytes at an address. Throws when the address is not file backed. */
    std::span<const uint8_t> view(uint32_t address,
                                  std::optional<size_t> size = std::nullopt) const;
    /** The zero terminated string at an address, or empty for address zero. Throws when invalid. */
    std::string string_at(uint32_t address) const;
    /** Every zero terminated printable string of a section with its address. Throws when the
     *  section does not lie in the file. */
    std::vector<std::pair<uint32_t, std::string>>
    terminated_strings(const ElfSection &section) const;

  private:
    std::vector<uint8_t> data_;
    uint32_t entry_ = 0;
    std::vector<ElfSegment> segments_;
    std::vector<ElfSection> sections_;
};

/** Reads a little endian 16 bit value. */
uint16_t read_u16_le(const uint8_t *p);
/** Reads a little endian 32 bit value. */
uint32_t read_u32_le(const uint8_t *p);
/** Reads a little endian signed 32 bit value. */
int32_t read_i32_le(const uint8_t *p);
/** Reads a big endian 32 bit value. */
uint32_t read_u32_be(const uint8_t *p);

} // namespace df
