// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
/** Limits of the Huffman tables: the longest code in bits and the most symbols in one alphabet. */
enum { HuffMaxBits = 16, HuffMaxSymbols = 288 };

/** The cursor and window bookkeeping of one inflate run in guest memory. */
typedef struct {
    uint32_t next, input, position, size, slide, count, written, output, bits, available;
} InflateState;
/** One Huffman table entry as the guest lays it out. */
typedef struct {
    uint8_t op, width;
    uint16_t padding;
    uint32_t value;
} HuffEntry;
/** The inflate context: its state, its constant tables and the guest memory callbacks. */
typedef struct {
    void *user;
    InflateState *state;
    const uint16_t *mask, *lengths, *lengthExtra, *distances, *distanceExtra;
    const uint32_t *order;
    uint32_t literalBits, distanceBits;
    HuffEntry item;
    uint8_t *(*bytes)(void *, uint32_t, uint32_t);
    HuffEntry (*load)(void *, uint32_t);
    void (*store)(void *, uint32_t, HuffEntry);
    void (*fail)(void *);
} Inflate;
/** The code lengths of one alphabet with the tables that give its base values and extra bits. */
typedef struct {
    const uint32_t *widths;
    unsigned count, simple;
    const uint16_t *base, *extra;
} HuffSource;
uint32_t dfs_scratchAlloc(Inflate *in, uint32_t size);
int dfs_huffman(Inflate *in, const HuffSource *source, uint32_t *root, uint32_t *bits);
void dfs_flush(Inflate *in);
int dfs_stored(Inflate *in);
int dfs_codes(Inflate *in, uint32_t literals, uint32_t distances, unsigned bl, unsigned bd);
int dfs_fixed(Inflate *in);
int dfs_dynamic(Inflate *in);
void dfs_header(Inflate *in);
int dfs_block(Inflate *in, int *last);
void dfs_data(Inflate *in);
