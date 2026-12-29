// SPDX-License-Identifier: GPL-3.0-or-later
// The GS raster queue. The guest thread produces GIF data, privileged register writes and present
// markers. One raster thread consumes them in order. The ring holds one field of data, so a slow
// raster blocks the producer instead of growing memory. While the producer waits it runs the sys
// GPU wait hook, so a host whose guest thread owns the GPU keeps serving the device and a readback
// of the raster thread can never deadlock against a full ring or a drain.
#pragma once
#include "sys/sys_gpu.h"
#include <cstdint>
#include <cstdio>
#include <functional>
#include <span>
namespace dfs::gs {
/** Starts the raster thread. Fails fast when it is already running. */
void start();
/** Drains, stops and joins the raster thread. */
void stop();
/** Copies a GIF packet stream and queues it for the raster thread. */
void push_gif(std::span<const uint8_t> quadwords, int path);
/** Queues a privileged register write so the readout sees it in packet order. */
void push_priv(uint32_t offset, uint64_t value);
/** Queues the end of a displayed field. The raster thread reads the frame out when it arrives. */
void push_present(uint64_t field);
/** Blocks until every queued item has run. Tests and local to host moves call it. */
void drain();
/** Interrupt causes the raster thread raised since the last take, as GS CSR bits. */
uint32_t take_interrupts();
/** Hands the newest finished display and the size the guest drew it at to the sink, and returns
 *  false when none is new. */
bool take_frame(const std::function<void(const sys::GpuDisplay &, int, int)> &sink);
/** Raster thread busy time since the last take, for the field telemetry. */
uint64_t take_busy_ns();

/** The consumer side. The raster thread calls these in queue order. All are required. */
struct Sink {
    void (*gif)(const uint8_t *quadwords, uint32_t count, int path);
    void (*priv)(uint32_t offset, uint64_t value);
    void (*present)(uint64_t field);
};
/** Installs the consumer before start. Fails fast when a member is missing or the thread runs. */
void set_sink(const Sink &sink);
/** The time the producer waited for the raster thread since the process started. */
struct ProducerWaits {
    uint64_t ring_ns = 0, ring_count = 0;   /**< On a full ring. */
    uint64_t drain_ns = 0, drain_count = 0; /**< For every queued item to run. */
};
/** Reads the waits of the producer. Any thread. */
ProducerWaits producer_waits();
/** Writes the raster busy time by item kind and the time the producer waited. */
void write_stats(std::FILE *out);
/** True between start and stop, so a shutdown path stops only a thread that was started. */
bool running();
/** Raster thread only. Records interrupt causes as GS CSR bits for take_interrupts. */
void raise_interrupts(uint32_t csr_bits);
/** Raster thread only. Stores the display of a finished field as the newest one for take_frame,
 *  with the size the guest drew it at. */
void publish_frame(const sys::GpuDisplay &display, int width, int height);
} // namespace dfs::gs
