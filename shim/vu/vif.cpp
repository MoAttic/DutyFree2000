// SPDX-License-Identifier: GPL-3.0-or-later
// VIF1: the decoder of the word stream that DMA channel 1 and the FIFO feed. UNPACK into VU1 data
// memory with the cycle, mask, row, column and mode rules, MPG into VU1 micro memory, DIRECT into
// the GIF, MSCAL, MSCNT and MSCALF into the VU1 interpreter, the offset and base registers of the
// double buffer.
#include "ee/guest_parts.h"
#include "shim.h"
#include "sys/sys_report.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <vector>

namespace {

constexpr uint32_t kUnpackBase = 0x60u;
constexpr uint32_t kCmdMask = 0x7Fu;
constexpr size_t kHeaderBytes = 4;
constexpr uint32_t kDefaultNumber = 256u;
constexpr uint32_t kDirectDefault = 65536u;
constexpr uint32_t kQuadBytes = 16u;
constexpr uint32_t kMicroMask = 0x3FFFu;
constexpr uint32_t kMicroEntryMask = 0x7FFu;
constexpr uint32_t kDataQuadMask = 0x3FFu;
constexpr uint32_t kMpgPairBytes = 8u;
constexpr size_t kCompactBytes = 65536;
constexpr uint32_t kFdrBit = 23u;
constexpr uint32_t kUsnBit = 14u;
constexpr uint32_t kFlagBit = 15u;
constexpr uint32_t kMaskedBit = 4u;
constexpr uint32_t kMaskCopyRow = 1u;
constexpr uint32_t kMaskCopyCol = 2u;
constexpr uint32_t kMaskWrite = 3u;
constexpr uint32_t kModeOffset = 1u;
constexpr uint32_t kModeDifference = 2u;
constexpr uint32_t kFormatV45 = 3u;
constexpr uint32_t kLanes = 4u;
constexpr size_t kWordBytes = 4;
constexpr uint32_t kBits32 = 32u;
constexpr uint32_t kBits16 = 16u;
constexpr uint32_t kBits8 = 8u;
constexpr uint32_t kBitsToByteShift = 3u;
constexpr uint32_t kFieldMask = 3u;
constexpr uint32_t kVnShift = 2u;
constexpr uint32_t kV5ChannelMask = 31u;
constexpr uint32_t kV5ChannelBits = 5u;
constexpr uint32_t kV5ColorShift = 3u;
constexpr uint32_t kV5AlphaBit = 15u;
constexpr uint32_t kV5AlphaShift = 7u;
constexpr uint32_t kV5PixelBits = 16u;
constexpr uint32_t kMaskSlotBits = 8u;
constexpr uint32_t kMaskLaneBits = 2u;
constexpr uint32_t kCycleMask = 0xFFu;
constexpr uint32_t kWlShift = 8u;
constexpr uint32_t kImmMask = 0xFFFFu;
constexpr uint32_t kNumMask = 0xFFu;
constexpr uint32_t kCmdShift = 24u;
constexpr uint32_t kNumShift = 16u;
constexpr size_t kQuadRegisterBytes = 20;
constexpr size_t kMaskRegisterBytes = 8;
constexpr uint32_t kRegStat = 0x00u;
constexpr uint32_t kRegFbrst = 0x10u;
constexpr uint32_t kRegMark = 0x30u;
constexpr uint32_t kRegCycle = 0x100u;
constexpr uint32_t kRegMode = 0x110u;
constexpr uint32_t kRegTops = 0x1C0u;
constexpr uint32_t kRegItops = 0x1D0u;
constexpr uint32_t kRegisterBits = 0x1u;
constexpr uint32_t kLastColumn = 3u;

/** The register state and the stream buffer of the VIF1. */
struct VifState {
    std::vector<uint8_t> buf;
    size_t pos = 0;
    uint32_t cl = 1, wl = 1, mode = 0, mask = 0, base = 0, ofst = 0, tops = 0, itop = 0;
    uint32_t itops = 0, mark = 0, dbf = 0, top = 0;
    uint32_t row[kLanes] = {}, col[kLanes] = {};
    uint32_t fdr = 0, tpc = 0;
    std::map<uint32_t, uint64_t> cmd_count;
    uint64_t mscal = 0, unpacks = 0, mpg_bytes = 0, directs = 0, dropped = 0;
};

VifState g_vif;

/** One VIF code: the command, the repeat number and the immediate. */
struct Packet {
    uint32_t code;
    uint32_t cmd;
    uint32_t num;
    uint32_t imm;
};

/** The geometry of one UNPACK: its format, mask use and the VU data address it starts at. */
struct UnpackSpec {
    uint32_t vn;
    uint32_t vl;
    bool masked;
    bool usn;
    uint32_t addr;
};

/** Where one quad word of an UNPACK lands in the write cycle. */
struct CycleSlot {
    uint32_t ofs;
    uint32_t slot;
    bool fill;
};

/** A cursor over the packed source bits of an UNPACK. */
struct BitReader {
    const uint8_t *src;
    uint32_t sp;

    /** Read the next 8, 16 or 32 bit field, zero extended. */
    uint32_t take(uint32_t bits) {
        uint32_t v = 0;
        const uint32_t at = sp >> kBitsToByteShift;
        if (bits == kBits32) {
            std::memcpy(&v, src + at, kWordBytes);
        } else if (bits == kBits16) {
            uint16_t h;
            std::memcpy(&h, src + at, sizeof h);
            v = h;
        } else {
            v = src[at];
        }
        sp += bits;
        return v;
    }
};

/** Read one little endian word of the stream buffer. */
uint32_t read_word(size_t at) {
    uint32_t v;
    std::memcpy(&v, &g_vif.buf[at], kWordBytes);
    return v;
}

/** Return the source bits per component of an UNPACK format, where V4-5 packs 16 bit pixels. */
uint32_t component_bits(uint32_t vl) {
    if (vl == 0) {
        return kBits32;
    }
    return vl == 2 ? kBits8 : kBits16;
}

/** Return the number of source groups an UNPACK of num quad words reads under the cycle rule. */
uint32_t source_groups(uint32_t num) {
    if (g_vif.cl >= g_vif.wl) {
        return num;
    }
    const uint32_t rest = num % g_vif.wl;
    return (num / g_vif.wl) * g_vif.cl + (rest < g_vif.cl ? rest : g_vif.cl);
}

/** Return the data size in bytes of an UNPACK, rounded up to a whole word. */
uint32_t unpack_bytes(uint32_t cmd, uint32_t num) {
    const uint32_t vn = (cmd >> kVnShift) & kFieldMask, vl = cmd & kFieldMask;
    const uint32_t groups = source_groups(num);
    const uint32_t total =
        vl == kFormatV45 ? groups * kV5PixelBits : groups * (vn + 1) * component_bits(vl);
    return ((total + kBits32 - 1) / kBits32) * static_cast<uint32_t>(kWordBytes);
}

/** Sign extend a narrow component unless the unsigned bit is set. */
uint32_t extend_component(uint32_t v, uint32_t bits, bool usn) {
    if (usn) {
        return v;
    }
    if (bits == kBits16) {
        return static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(v)));
    }
    if (bits == kBits8) {
        return static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(v)));
    }
    return v;
}

/** Read one quad word of source data into d, as the format of the UNPACK says. */
void read_quad(const UnpackSpec &spec, BitReader &in, uint32_t d[kLanes]) {
    if (spec.vl == kFormatV45) {
        const uint32_t v = in.take(kV5PixelBits);
        for (uint32_t k = 0; k < kLastColumn; ++k) {
            d[k] = ((v >> (k * kV5ChannelBits)) & kV5ChannelMask) << kV5ColorShift;
        }
        d[kLastColumn] = (v >> kV5AlphaBit) << kV5AlphaShift;
        return;
    }
    const uint32_t bits = component_bits(spec.vl);
    for (uint32_t k = 0; k <= spec.vn; ++k) {
        d[k] = extend_component(in.take(bits), bits, spec.usn);
    }
    if (spec.vn == 0) {
        d[1] = d[2] = d[kLastColumn] = d[0];
    }
}

/** Write one component of a quad word, applying the mask, the row, the column and the mode rules.
 */
void write_component(const UnpackSpec &spec, uint32_t *dst, const uint32_t d[kLanes], uint32_t k,
                     uint32_t slot) {
    const uint32_t m =
        spec.masked ? (g_vif.mask >> (slot * kMaskSlotBits + k * kMaskLaneBits)) & kFieldMask : 0;
    if (m == kMaskWrite) {
        return;
    }
    if (m == kMaskCopyRow) {
        dst[k] = g_vif.row[k];
    } else if (m == kMaskCopyCol) {
        dst[k] = g_vif.col[slot];
    } else if (g_vif.mode == kModeOffset) {
        dst[k] = d[k] + g_vif.row[k];
    } else if (g_vif.mode == kModeDifference) {
        g_vif.row[k] += d[k];
        dst[k] = g_vif.row[k];
    } else {
        dst[k] = d[k];
    }
}

/** Place the index i of an UNPACK in the write cycle: its offset, its column slot, and a fill flag.
 */
CycleSlot place_in_cycle(uint32_t i, uint32_t cl, uint32_t wl) {
    CycleSlot s;
    s.slot = i % wl;
    s.fill = false;
    if (cl >= wl) {
        s.ofs = (i / wl) * cl + s.slot;
        return s;
    }
    s.ofs = i;
    s.fill = s.slot >= cl;
    return s;
}

/** Unpack num quad words from src into VU1 data memory with the current VIF1 registers. */
void do_unpack(uint32_t cmd, uint32_t imm, uint32_t num, const uint8_t *src) {
    UnpackSpec spec;
    spec.vn = (cmd >> kVnShift) & kFieldMask;
    spec.vl = cmd & kFieldMask;
    spec.masked = ((cmd >> kMaskedBit) & 1) != 0;
    spec.usn = ((imm >> kUsnBit) & 1) != 0;
    spec.addr = (imm & kDataQuadMask) + (((imm >> kFlagBit) & 1) ? g_vif.tops : 0);
    uint8_t *dm = vu1_get()->data;
    BitReader in{src, 0};
    const uint32_t cl = g_vif.cl, wl = g_vif.wl ? g_vif.wl : 1;
    for (uint32_t i = 0; i < num; ++i) {
        const CycleSlot cs = place_in_cycle(i, cl, wl);
        uint32_t d[kLanes] = {0, 0, 0, 0};
        if (!cs.fill) {
            read_quad(spec, in, d);
        }
        uint32_t *dst = reinterpret_cast<uint32_t *>(
            dm + static_cast<size_t>((spec.addr + cs.ofs) & kDataQuadMask) * kQuadBytes);
        const uint32_t jj = cs.slot < kLastColumn ? cs.slot : kLastColumn;
        for (uint32_t k = 0; k < kLanes; ++k) {
            write_component(spec, dst, d, k, jj);
        }
    }
    ++g_vif.unpacks;
}

/** Start the VU1 at pc and flip the double buffer. */
void run_vu(uint32_t pc) {
    g_vif.top = g_vif.tops;
    g_vif.itop = g_vif.itops;
    g_vif.dbf ^= 1;
    g_vif.tops = g_vif.base + (g_vif.dbf ? g_vif.ofst : 0);
    ++g_vif.mscal;
    vu1_run(pc);
}

/** Run an UNPACK packet, or report that its data has not all arrived. */
size_t run_unpack(const Packet &k, size_t avail) {
    const uint32_t n = k.num ? k.num : kDefaultNumber;
    const uint32_t sz = unpack_bytes(k.cmd, n);
    if (avail < kHeaderBytes + sz) {
        return 0;
    }
    do_unpack(k.cmd, k.imm, n, &g_vif.buf[g_vif.pos + kHeaderBytes]);
    return kHeaderBytes + sz;
}

/** A command with no data after its word: the handler takes the immediate. */
using RegisterFn = void (*)(uint32_t imm);

/** Do nothing, for the commands the decoder accepts and ignores. */
void cmd_ignore(uint32_t) {}

/** Run STCYCL: set the cycle length and the write cycle length. */
void cmd_stcycl(uint32_t imm) {
    g_vif.cl = imm & kCycleMask;
    g_vif.wl = (imm >> kWlShift) & kCycleMask;
}

/** Run OFFSET: set the double buffer offset and restart the buffer at the base. */
void cmd_offset(uint32_t imm) {
    g_vif.ofst = imm & kDataQuadMask;
    g_vif.dbf = 0;
    g_vif.tops = g_vif.base;
}

/** Run BASE: set the double buffer base. */
void cmd_base(uint32_t imm) {
    g_vif.base = imm & kDataQuadMask;
}

/** Run ITOP: set the interrupt TOP register. */
void cmd_itop(uint32_t imm) {
    g_vif.itops = imm & kDataQuadMask;
}

/** Run STMOD: set the add mode of UNPACK. */
void cmd_stmod(uint32_t imm) {
    g_vif.mode = imm & kFieldMask;
}

/** Run MARK: set the mark register. */
void cmd_mark(uint32_t imm) {
    g_vif.mark = imm;
}

/** Run MSCAL and MSCALF: start the VU1 at the immediate. */
void cmd_mscal(uint32_t imm) {
    run_vu(imm);
}

/** Run MSCNT: continue the VU1 at the program counter it stopped at. */
void cmd_mscnt(uint32_t) {
    run_vu(g_vif.tpc);
}

/** One row of the register command table. */
struct RegisterCommand {
    uint32_t cmd;
    RegisterFn fn;
};

constexpr RegisterCommand kRegisterCommands[] = {
    {0x00, cmd_ignore}, {0x01, cmd_stcycl}, {0x02, cmd_offset}, {0x03, cmd_base},
    {0x04, cmd_itop},   {0x05, cmd_stmod},  {0x06, cmd_ignore}, {0x07, cmd_mark},
    {0x10, cmd_ignore}, {0x11, cmd_ignore}, {0x13, cmd_ignore}, {0x14, cmd_mscal},
    {0x15, cmd_mscal},  {0x17, cmd_mscnt},
};

/** Run a command that has no data after its word, and report whether the command was one. */
bool run_register_command(const Packet &k) {
    for (const RegisterCommand &c : kRegisterCommands) {
        if (c.cmd != k.cmd) {
            continue;
        }
        c.fn(k.imm);
        return true;
    }
    return false;
}

/** Run STMASK: read the write mask word that follows. */
size_t cmd_stmask(const Packet &, size_t avail) {
    if (avail < kMaskRegisterBytes) {
        return 0;
    }
    g_vif.mask = read_word(g_vif.pos + kWordBytes);
    return kMaskRegisterBytes;
}

/** Read the four words that follow into dst, or report that they have not all arrived. */
size_t read_quad_register(uint32_t *dst, size_t avail) {
    if (avail < kQuadRegisterBytes) {
        return 0;
    }
    for (uint32_t i = 0; i < kLanes; ++i) {
        dst[i] = read_word(g_vif.pos + kWordBytes + kWordBytes * static_cast<size_t>(i));
    }
    return kQuadRegisterBytes;
}

/** Run STROW: read the row register. */
size_t cmd_strow(const Packet &, size_t avail) {
    return read_quad_register(g_vif.row, avail);
}

/** Run STCOL: read the column register. */
size_t cmd_stcol(const Packet &, size_t avail) {
    return read_quad_register(g_vif.col, avail);
}

/** Run MPG: load micro memory from the pairs that follow. */
size_t cmd_mpg(const Packet &k, size_t avail) {
    const uint32_t n = k.num ? k.num : kDefaultNumber;
    if (avail < kHeaderBytes + static_cast<size_t>(n) * kMpgPairBytes) {
        return 0;
    }
    const uint32_t at = (k.imm & kMicroEntryMask) * kMpgPairBytes;
    uint8_t *micro = vu1_get()->micro;
    for (uint32_t i = 0; i < n * kMpgPairBytes; ++i) {
        micro[(at + i) & kMicroMask] = g_vif.buf[g_vif.pos + kHeaderBytes + i];
    }
    g_vif.mpg_bytes += static_cast<uint64_t>(n) * kMpgPairBytes;
    vu1_micro_touched();
    return kHeaderBytes + static_cast<size_t>(n) * kMpgPairBytes;
}

/** Run DIRECT and DIRECTHL: send the quad words that follow to the GIF. */
size_t cmd_direct(const Packet &k, size_t avail) {
    const uint32_t n = k.imm ? k.imm : kDirectDefault;
    const size_t bytes = kHeaderBytes + static_cast<size_t>(n) * kQuadBytes;
    if (avail < bytes) {
        return 0;
    }
    gif_write(&g_vif.buf[g_vif.pos + kHeaderBytes], n, 2);
    ++g_vif.directs;
    return bytes;
}

/** Count and report a code the decoder does not serve, and skip its word. */
size_t cmd_unserved(const Packet &k, size_t) {
    dfs_write_text(stderr, "vif1: code 0x%08x not served\n", k.code);
    ++g_vif.dropped;
    return kHeaderBytes;
}

/** A command that takes data after its word: the handler returns the bytes used, or 0 for more. */
using DataFn = size_t (*)(const Packet &, size_t avail);

/** One row of the data command table. */
struct DataCommand {
    uint32_t cmd;
    DataFn fn;
};

constexpr DataCommand kDataCommands[] = {
    {0x20, cmd_stmask}, {0x30, cmd_strow},  {0x31, cmd_stcol},
    {0x4A, cmd_mpg},    {0x50, cmd_direct}, {0x51, cmd_direct},
};

/** Run a command that takes data, or count it as unserved. Return the bytes used, or 0 for more. */
size_t run_data_command(const Packet &k, size_t avail) {
    for (const DataCommand &c : kDataCommands) {
        if (c.cmd == k.cmd) {
            return c.fn(k, avail);
        }
    }
    return cmd_unserved(k, avail);
}

/** Run one command and return the bytes of the stream it used, or 0 when more data is needed. */
size_t run_command(const Packet &k, size_t avail) {
    if (k.cmd >= kUnpackBase) {
        return run_unpack(k, avail);
    }
    if (run_register_command(k)) {
        return kHeaderBytes;
    }
    return run_data_command(k, avail);
}

/** Decode the code word at the read position. */
Packet next_packet() {
    Packet k;
    k.code = read_word(g_vif.pos);
    k.cmd = (k.code >> kCmdShift) & kCmdMask;
    k.num = (k.code >> kNumShift) & kNumMask;
    k.imm = k.code & kImmMask;
    return k;
}

/** Drop the consumed head of the stream buffer when it grew or emptied. */
void compact_stream() {
    if (g_vif.pos > kCompactBytes || g_vif.pos == g_vif.buf.size()) {
        g_vif.buf.erase(g_vif.buf.begin(),
                        g_vif.buf.begin() + static_cast<std::ptrdiff_t>(g_vif.pos));
        g_vif.pos = 0;
    }
}

} // namespace

uint32_t vif1_top() {
    return g_vif.top;
}

void vif1_set_tpc(uint32_t t) {
    g_vif.tpc = t;
}

uint32_t vif1_itop() {
    return g_vif.itop;
}

/** Read a VIF1 register by its offset, where an unknown offset reads zero. */
uint64_t vif1_reg_read(uint32_t off) {
    switch (off) {
    case kRegStat:
        return g_vif.fdr ? (1u << kFdrBit) : 0;
    case kRegMark:
        return g_vif.mark;
    case kRegCycle:
        return g_vif.cl | g_vif.wl << kWlShift;
    case kRegMode:
        return g_vif.mode;
    case kRegTops:
        return g_vif.tops;
    case kRegItops:
        return g_vif.itops;
    default:
        return 0;
    }
}

/** Write a VIF1 register by its offset, where an unknown offset is ignored. */
void vif1_reg_write(uint32_t off, uint64_t v) {
    if (off == kRegStat) {
        g_vif.fdr = (v >> kFdrBit) & kRegisterBits;
    } else if (off == kRegFbrst && (v & kRegisterBits)) {
        g_vif.buf.clear();
        g_vif.pos = 0;
    } else if (off == kRegMark) {
        g_vif.mark = static_cast<uint32_t>(v);
    }
}

// The command counts only feed the report, so they stay out.
void walk_vif(dfs::guest::StateIo &io) {
    compact_stream();
    dfs::guest::walk_bytes(io, g_vif.buf);
    auto pos = static_cast<uint64_t>(g_vif.pos);
    dfs::guest::fields(io, pos, g_vif.cl, g_vif.wl, g_vif.mode, g_vif.mask, g_vif.base, g_vif.ofst,
                       g_vif.tops, g_vif.itop, g_vif.itops, g_vif.mark, g_vif.dbf, g_vif.top,
                       g_vif.row, g_vif.col, g_vif.fdr, g_vif.tpc);
    if (pos > g_vif.buf.size()) {
        io.fail();
        pos = 0;
    }
    g_vif.pos = static_cast<size_t>(pos);
}

/** Append bytes to the VIF1 stream and run every command that is now complete. */
void vif1_write(const uint8_t *p, uint32_t nbytes) {
    g_vif.buf.insert(g_vif.buf.end(), p, p + nbytes);
    for (;;) {
        const size_t avail = g_vif.buf.size() - g_vif.pos;
        if (avail < kHeaderBytes) {
            break;
        }
        const Packet k = next_packet();
        ++g_vif.cmd_count[k.cmd];
        const size_t used = run_command(k, avail);
        if (used == 0) {
            --g_vif.cmd_count[k.cmd];
            break;
        }
        g_vif.pos += used;
    }
    compact_stream();
}

/** Print the command counts of the VIF1 to f. */
void vif_stats(FILE *f) {
    dfs_write_text(f,
                   "vif1: mscal %llu unpacks %llu mpg bytes %llu directs %llu dropped %llu, codes:",
                   static_cast<unsigned long long>(g_vif.mscal),
                   static_cast<unsigned long long>(g_vif.unpacks),
                   static_cast<unsigned long long>(g_vif.mpg_bytes),
                   static_cast<unsigned long long>(g_vif.directs),
                   static_cast<unsigned long long>(g_vif.dropped));
    for (const auto &kv : g_vif.cmd_count) {
        dfs_write_text(f, " %02x x%llu", kv.first, static_cast<unsigned long long>(kv.second));
    }
    dfs_write_text(f, "\n");
}
