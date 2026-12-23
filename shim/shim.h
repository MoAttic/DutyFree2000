// SPDX-License-Identifier: GPL-3.0-or-later
// The shim's own parts and what they offer each other. The machine under the recompiled program
// (RECOMP.md, group three).
#pragma once
#include "ee/guest.h"
#include "iop/cd.h"
#include "ps2_runtime.h"
#include "vu/vu1.h"
#include <cstdint>
#include <string>

extern PS2Runtime *g_rt;
void shim_syscall(int, const std::string &);

// ee.cpp: the syscall names, the run limits and the end of run report
void shim_load_names(const char *path);
void shim_dump_trace(const char *path);
void shim_report(FILE *f);
void shim_set_calltrace(const char *path, unsigned long long calls);
void shim_set_limit(unsigned long long checkpoints);
uint64_t shim_work_ns(); // the nanoseconds of guest work done so far

// kernel.cpp: threads, semaphores, alarms, interrupts, the clock
uint64_t k_now_ns();
void k_set_vblank_ns(uint64_t ns);
void k_exclude_host_menu_time(uint64_t ns); // host time the guest clock must not count
void k_init();
void k_shutdown();
bool k_syscall(const std::string &name, R5900Context *c); // true when served
void k_checkpoint();
void k_intc_raise(
    int cause); // from a device: the cause is pending and its handlers run at the next checkpoint
void k_dmac_raise(int channel);
uint32_t k_intc_stat();
void k_intc_stat_write(uint32_t v);
uint32_t k_intc_mask();
void k_intc_mask_write(uint32_t v);

// rpc.cpp: the IOP servers by id. The CD ones are in cd.cpp.
bool iop_rpc(const IopCall &call);

// ee.cpp: the register windows and the DMA
uint64_t mmio_read(uint32_t addr, int width, R5900Context *c);
void mmio_write(uint32_t addr, int width, uint64_t value, R5900Context *c);
void mmio_write128(uint32_t addr, const uint8_t *q);

// gs.cpp
void gs_init();
uint64_t gs_priv_read(uint32_t off);
void gs_priv_write(uint32_t off, uint64_t v);
// The field ends. The display state always advances. The frame is only converted and shown when
// display is set.
void gs_vblank(bool display = true);
// A stream of quad words for the GIF. path is 1 (VU1 XGKICK), 2 (VIF1 DIRECT), 3 (DMA channel 2).
void gif_write(const uint8_t *q, uint32_t nqw, int path);
uint32_t gif_stat();
// image read back: fills n bytes from the local memory read in progress
uint32_t gs_read_fifo(uint8_t *dst, uint32_t nbytes);
void gs_stats(FILE *f);

// vif.cpp: VIF1 and the VU1 memory
void vif1_write(const uint8_t *p, uint32_t nbytes); // DMA channel 1 and the FIFO, a stream of words
uint64_t vif1_reg_read(uint32_t off);
void vif1_reg_write(uint32_t off, uint64_t v);
void vif_stats(FILE *f);
