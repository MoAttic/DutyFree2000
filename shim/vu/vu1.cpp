// SPDX-License-Identifier: GPL-3.0-or-later
// The VU1 driver. It runs any program the game sends by MPG, as the reference of RECOMP.md. Each
// instruction word is an upper and a lower half. The upper half runs first on the live registers.
// The lower half reads the registers as they stood before the pair. The decode, the upper and lower
// instruction families and the interpreter loop live in the vu1_*.h and vu1_exec.cpp files. This
// file holds the machine, the compiled program runner, and the shim side of a run: the program
// statistics, the capture folder and the XGKICK path to the GIF.
#include "vu/vu1.h"
#include "vu/vu1_compiled.h"
#include "vu/vu1_exec.h"
#include "vu/vu1_ref.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

using Ctx = VU1PairContext;
using vu1x::pair;

namespace {
VU1 g_vu;
} // namespace

VU1 *vu1_get() {
    return &g_vu;
}

#ifndef VU1_NO_SHIM
#include "ee/guest_parts.h"
#include "shim.h"
#include "sys/sys_diagnostics.h"

namespace {
constexpr std::size_t kMicroBytes = 16384;
constexpr std::size_t kCaptureLimit = 64;
constexpr uint64_t kRunPairLimit = 2000000;
constexpr int kLimitReports = 5;
constexpr uint32_t kQuadWordMask = 0x3FFu;
constexpr uint32_t kQuadWordCount = 1024u;
constexpr int kTagGuard = 4096;
constexpr uint32_t kQuadWordBytes = 16u;
constexpr std::size_t kCapturePathBytes = 600;
constexpr uint32_t kTagNloopMask = 0x7FFFu;
constexpr uint32_t kTagFlgShift = 58u;
constexpr uint32_t kTagFlgMask = 3u;
constexpr uint32_t kTagNregShift = 60u;
constexpr uint32_t kTagNregZero = 16u;
constexpr uint32_t kTagEopShift = 15u;

using ProgramKey = std::pair<uint64_t, uint32_t>;

std::map<ProgramKey, uint64_t> g_programs; // (hash of micro memory, entry) to run count
uint64_t g_micro_hash = 0;
std::vector<uint8_t> g_kick_log;
bool g_kick_logging = false;
bool g_micro_dirty = true;
std::set<ProgramKey> g_captured;
std::vector<uint8_t> g_capture_pre;

/** Hash micro memory and decode it again when the program changed since the last run. */
void refresh_micro(VU1 *v) {
    if (!g_micro_dirty) {
        return;
    }
    g_micro_hash = vu1_micro_hash(v->micro);
    vu1x::decode_trusted(v->micro);
    g_micro_dirty = false;
}

/** Record the inputs of a run for the capture folder, and report whether this run is captured. */
bool capture_begin(const VU1 *v, uint32_t pc, const char *capdir) {
    const ProgramKey key{g_micro_hash, pc};
    if (!capdir || g_captured.size() >= kCaptureLimit || g_captured.count(key)) {
        return false;
    }
    g_captured.insert(key);
    g_capture_pre.assign(v->micro, v->micro + kMicroBytes);
    g_capture_pre.insert(g_capture_pre.end(), v->data, v->data + sizeof v->data);
    const uint32_t hdr[4] = {pc, static_cast<uint32_t>(v->top), static_cast<uint32_t>(v->itop), 0};
    const uint8_t *h = reinterpret_cast<const uint8_t *>(hdr);
    g_capture_pre.insert(g_capture_pre.end(), h, h + sizeof hdr);
    g_kick_log.clear();
    g_kick_logging = true;
    return true;
}

/** Write the bytes of one capture file, and drop the file silently when it cannot be opened. */
void write_capture_file(const std::string &path, const uint8_t *first, std::size_t first_size,
                        const uint8_t *second, std::size_t second_size) {
    FILE *f = std::fopen(path.c_str(), "wb");
    if (!f) {
        return;
    }
    (void)std::fwrite(first, 1, first_size, f);
    if (second_size) {
        (void)std::fwrite(second, 1, second_size, f);
    }
    (void)std::fclose(f);
}

/** Write the capture files of the run that just ended: the inputs and then the outputs. */
void capture_end(const VU1 *v, uint32_t pc, const char *capdir) {
    g_kick_logging = false;
    char path[kCapturePathBytes];
    (void)std::snprintf(path, sizeof path, "%s/vu1_%016llx_%u", capdir,
                        static_cast<unsigned long long>(g_micro_hash), pc);
    write_capture_file(std::string(path) + ".in", g_capture_pre.data(), g_capture_pre.size(),
                       nullptr, 0);
    write_capture_file(std::string(path) + ".out", v->data, sizeof v->data, g_kick_log.data(),
                       g_kick_log.size());
}

/** Say so on the first few runs that ended on the pair limit rather than on an E bit. */
void report_limit_hit(uint32_t pc) {
    static int reports = 0;
    if (reports++ < kLimitReports) {
        (void)std::fprintf(stderr, "vu1: program at %u ran past the pair limit\n", pc);
    }
}

/** Count the quad words of the GIF packet at qa, following the tags up to the one with EOP. */
uint32_t packet_quad_words(const uint8_t *data, uint32_t qa) {
    const uint32_t a = qa & kQuadWordMask;
    uint32_t n = 0;
    for (int guard = 0; guard < kTagGuard; ++guard) {
        uint64_t lo;
        std::memcpy(&lo, data + static_cast<size_t>((a + n) & kQuadWordMask) * kQuadWordBytes,
                    sizeof lo);
        const uint32_t nloop = lo & kTagNloopMask, flg = (lo >> kTagFlgShift) & kTagFlgMask;
        uint32_t nreg = static_cast<uint32_t>(lo >> kTagNregShift);
        if (!nreg) {
            nreg = kTagNregZero;
        }
        const bool eop = ((lo >> kTagEopShift) & 1u) != 0;
        const uint32_t body = flg == 0 ? nloop * nreg : flg == 1 ? (nloop * nreg + 1) / 2 : nloop;
        n += 1 + body;
        if (eop || n >= kQuadWordCount) {
            break;
        }
    }
    return std::min(n, kQuadWordCount);
}

/** Send quad words to the GIF, and keep them in the kick log while a capture is recording. */
void send_to_gif(const uint8_t *p, uint32_t count) {
    if (g_kick_logging) {
        g_kick_log.insert(g_kick_log.end(), p, p + static_cast<size_t>(count) * kQuadWordBytes);
    }
    gif_write(p, count, 1);
}
} // namespace

void vu1_micro_touched() {
    g_micro_dirty = true;
}

void walk_vu1(dfs::guest::StateIo &io) {
    VU1 &v = g_vu;
    io.raw(v.vf);
    io.raw(v.acc);
    dfs::guest::fields(io, v.vi, v.q, v.p, v.i_reg, v.r, v.status, v.mac, v.clip, v.tpc,
                       v.instructions, v.kicks, v.top, v.itop, v.hit_limit);
    io.block(v.micro);
    io.block(v.data);
    if (io.loading()) {
        vu1_micro_touched();
    }
}

void vu1_run(uint32_t pc) {
    VU1 *v = &g_vu;
    refresh_micro(v);
    ++g_programs[{g_micro_hash, pc}];
    v->top = static_cast<int>(vif1_top());
    v->itop = static_cast<int>(vif1_itop());
    // A capture folder in the diagnostics keeps the inputs and the outputs of the first run of each
    // program and entry, for tests/vu1_replay
    const auto &diag = dfs::sys::diagnostics();
    const char *capdir = diag.vu1_capture_dir.empty() ? nullptr : diag.vu1_capture_dir.c_str();
    const bool captured = capture_begin(v, pc, capdir);
    vu1x::run_trusted(v, pc, kRunPairLimit, diag.vu1_interpret_only);
    if (captured) {
        capture_end(v, pc, capdir);
    }
    if (v->hit_limit) {
        report_limit_hit(pc);
    }
    vif1_set_tpc(v->tpc);
}

void vu1_xgkick(const uint8_t *data, uint32_t qa) {
    // follow the GIF tags from qa until the one with EOP, then send those quad words
    const uint32_t a = qa & kQuadWordMask;
    const uint32_t n = packet_quad_words(data, qa);
    // GIF keeps packet state across writes. Split only at the VU memory boundary.
    const uint32_t tail = std::min(n, kQuadWordCount - a);
    send_to_gif(data + static_cast<size_t>(a) * kQuadWordBytes, tail);
    if (tail < n) {
        send_to_gif(data, n - tail);
    }
}

void vu1_report(FILE *f) {
    (void)std::fprintf(f, "vu1: pairs %llu xgkicks %llu, programs run (hash entry count):",
                       static_cast<unsigned long long>(g_vu.instructions),
                       static_cast<unsigned long long>(g_vu.kicks));
    for (const auto &kv : g_programs) {
        (void)std::fprintf(f, " %016llx@%u x%llu", static_cast<unsigned long long>(kv.first.first),
                           kv.first.second, static_cast<unsigned long long>(kv.second));
    }
    (void)std::fprintf(f, "\n");
}
#endif

void vu1_reset(VU1 *v) {
    std::memset(v, 0, sizeof *v);
    v->vf[0][vu1x::kLastLane] = vu1x::kOneBits;
    v->q = 1.0f;
#ifndef VU1_NO_SHIM
    if (v == &g_vu) {
        g_micro_dirty = true;
    }
#endif
}

#ifdef TS_VU1_GENERATED
#include TS_VU1_GENERATED
#else
const std::span<const VU1CompiledProgram> vu1_compiled_programs{};
#endif

namespace vu1x {
namespace {
/** Run the micro word at pc through the reference path, for a pair that is mid branch or mid end.
 */
void run_reference_pair(Ctx &c, uint32_t pc) {
    uint64_t raw;
    std::memcpy(&raw, c.v->micro + static_cast<size_t>(pc) * vu1x::kPairBytes, sizeof raw);
    const uint32_t lo = static_cast<uint32_t>(raw),
                   hi = static_cast<uint32_t>(raw >> kHighWordShift);
    ref_snapshot(c, lo, hi);
    ref_execute(c, decode_pair(raw));
}

/** Say whether the program holds the instruction pair at pc. */
bool program_holds(const VU1CompiledProgram *program, uint32_t pc) {
    return program && pc - program->entry < program->words.size();
}
} // namespace

/** Run compiled pairs from pc, falling back to the interpreter when the program does not hold pc.
 */
void execute_compiled(VU1 *v, uint32_t pc, uint64_t max_pairs, const VU1CompiledProgram *program,
                      bool trusted) {
    Ctx c{};
    c.v = v;
    Sequencer seq;
    v->hit_limit = false;
    for (uint64_t n = 0; n < max_pairs; ++n) {
        pc &= kPairIndexMask;
        if (program_holds(program, pc)) {
            program->step(c, pc);
        } else if (seq.busy()) {
            run_reference_pair(c, pc);
        } else {
            interp_execute(v, pc, max_pairs - n, trusted);
            return;
        }
        reset_constant_registers(v);
        ++v->instructions;
        if (seq.step(v, pc, ref_exit(c))) {
            return;
        }
    }
    v->hit_limit = true;
    v->tpc = pc;
}

#ifndef VU1_NO_SHIM
void run_trusted(VU1 *v, uint32_t pc, uint64_t max_pairs, bool force_interp) {
    const VU1CompiledProgram *program =
        (!force_interp && max_pairs) ? vu1_lookup_compiled(*v, pc) : nullptr;
    if (program) {
        execute_compiled(v, pc, max_pairs, program, true);
    } else {
        interp_execute(v, pc, max_pairs, true);
    }
}
#endif
} // namespace vu1x

void vu1_execute(VU1 *v, uint32_t pc, uint64_t max_pairs) {
    vu1x::interp_execute(v, pc, max_pairs, false);
}

bool vu1_execute_compiled(VU1 *v, uint32_t pc, uint64_t max_pairs) {
    const auto *program = max_pairs ? vu1_lookup_compiled(*v, pc) : nullptr;
    if (program) {
        vu1x::execute_compiled(v, pc, max_pairs, program, false);
    } else {
        vu1x::interp_execute(v, pc, max_pairs, false);
    }
    return program != nullptr;
}
