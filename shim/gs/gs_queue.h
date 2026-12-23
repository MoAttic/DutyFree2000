// SPDX-License-Identifier: GPL-3.0-or-later
// The GS raster queue. The guest thread produces GIF data, privileged register writes and present
// markers. One raster thread consumes them in order. The ring holds one field of data, so a slow
// raster blocks the producer instead of growing memory.
#pragma once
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
/** Hands the newest finished frame to the sink and returns false when none is new. */
bool take_frame(const std::function<void(std::span<const uint32_t>, int, int)> &sink);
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
/** Writes the raster busy time by item kind and the time the producer waited on a full ring. */
void write_stats(std::FILE *out);
/** True between start and stop, so a shutdown path stops only a thread that was started. */
bool running();
/** Raster thread only. Records interrupt causes as GS CSR bits for take_interrupts. */
void raise_interrupts(uint32_t csr_bits);
/** Raster thread only. Stores a finished frame as the newest one for take_frame. */
void publish_frame(std::span<const uint32_t> pixels, int width, int height);
} // namespace dfs::gs
