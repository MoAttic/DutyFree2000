// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_inflate.h"
#include <string.h>
_Static_assert(sizeof(InflateState) == 40 && sizeof(HuffEntry) == 8, "inflate layouts");

uint32_t dfs_scratchAlloc(Inflate *in, uint32_t size) {
    uint32_t p = in->state->next;
    in->state->next += (size + 3) & ~3u;
    if ((int32_t)in->state->next > 0x70004000)
        in->fail(in->user);
    return p;
}

// Each table has a link word in the entry immediately before its first code.
int dfs_huffman(Inflate *in, const uint32_t *widths, unsigned n, unsigned simple,
                const uint16_t *base, const uint16_t *extra, uint32_t *root, uint32_t *bits) {
    unsigned counts[17] = {0}, offset[17] = {0}, symbols[288] = {0};
    if (n > 288)
        return 2;
    for (unsigned i = 0; i < n; i++) {
        if (widths[i] > 16)
            return 2;
        ++counts[widths[i]];
    }
    if (counts[0] == n) {
        *root = *bits = 0;
        return 0;
    }
    unsigned min = 1, max = 16;
    while (!counts[min])
        ++min;
    while (!counts[max])
        --max;
    unsigned step = *bits < min ? min : *bits > max ? max : *bits;
    *bits = step;
    int unused = 1;
    for (unsigned i = 1; i <= max; i++) {
        unused = 2 * unused - (int)counts[i];
        if (unused < 0)
            return 2;
    }
    counts[max] += unused;
    for (unsigned i = 2; i <= max; ++i)
        offset[i] = offset[i - 1] + counts[i - 1];
    for (unsigned i = 0; i < n; ++i)
        if (widths[i])
            symbols[offset[widths[i]]++] = i;

    uint32_t table[16], prefix[16] = {0}, previous = 0;
    unsigned depth = 0, code = 0, index = 0, entries = 0;
    HuffEntry item = in->item;
    for (unsigned len = min; len <= max; ++len) {
        for (unsigned left = counts[len]; left; --left) {
            while (len > depth * step) {
                unsigned consumed = depth * step;
                unsigned limit = max - consumed < step ? max - consumed : step;
                unsigned width = len - consumed, capacity = 1u << width;
                if (capacity > left) {
                    unsigned remaining = capacity - left;
                    while (++width < limit) {
                        remaining *= 2;
                        if (remaining <= counts[consumed + width])
                            break;
                        remaining -= counts[consumed + width];
                    }
                }
                entries = 1u << width;
                uint32_t header = dfs_scratchAlloc(in, (entries + 1) * 8);
                if (!header)
                    return 3;
                uint32_t start = header + 8;
                if (previous) {
                    HuffEntry link = in->load(in->user, previous);
                    link.value = start;
                    in->store(in->user, previous, link);
                } else
                    *root = start;
                previous = header;
                HuffEntry link = in->load(in->user, header);
                link.value = 0;
                in->store(in->user, header, link);
                if (depth) {
                    prefix[depth] = code;
                    item.op = 16 + width;
                    item.width = step;
                    item.value = start;
                    in->store(in->user, table[depth - 1] + 8 * (code >> (consumed - step)), item);
                }
                table[depth++] = start;
            }
            unsigned shift = (depth - 1) * step;
            item.width = len - shift;
            if (index >= n)
                item.op = 99;
            else {
                unsigned symbol = symbols[index++];
                item.op = symbol < simple ? (symbol < 256 ? 16 : 15) : extra[symbol - simple];
                item.value =
                    (item.value & 0xffff0000u) | (symbol < simple ? symbol : base[symbol - simple]);
            }
            for (unsigned i = code >> shift; i < entries; i += 1u << item.width)
                in->store(in->user, table[depth - 1] + 8 * i, item);
            // Deflate sends the low bit first. Increment the reversed canonical code.
            unsigned bit = 1u << (len - 1);
            while (code & bit) {
                code ^= bit;
                bit >>= 1;
            }
            code ^= bit;
            while (depth > 1 && (code & ((1u << ((depth - 1) * step)) - 1)) != prefix[depth - 1])
                --depth;
        }
    }
    in->item = item;
    return unused != 0 && max != 1;
}

typedef struct {
    uint32_t bits, available;
} Reader;
static unsigned peek(Inflate *in, Reader *r, unsigned n) {
    InflateState *s = in->state;
    while (r->available < n) {
        uint32_t byte =
            s->position < s->size ? *in->bytes(in->user, s->input + s->position++, 1) : UINT32_MAX;
        r->bits |= byte << r->available;
        r->available += 8;
    }
    return r->bits;
}
static unsigned take(Inflate *in, Reader *r, unsigned n) {
    unsigned value = peek(in, r, n) & ((1u << n) - 1);
    r->bits >>= n;
    r->available -= n;
    return value;
}
static void commit(Inflate *in, Reader r) {
    in->state->bits = r.bits;
    in->state->available = r.available;
}
void dfs_flush(Inflate *in) {
    InflateState *s = in->state;
    if (!s->count)
        return;
    memcpy(in->bytes(in->user, s->output + s->written, s->count),
           in->bytes(in->user, s->slide, s->count), s->count);
    s->written += s->count;
    s->count = 0;
}
static void emit(Inflate *in, uint32_t *pos, uint8_t byte) {
    *in->bytes(in->user, in->state->slide + (*pos)++, 1) = byte;
    if (*pos == 32768) {
        in->state->count = *pos;
        dfs_flush(in);
        *pos = 0;
    }
}
int dfs_stored(Inflate *in) {
    InflateState *s = in->state;
    Reader r = {s->bits, s->available};
    take(in, &r, r.available & 7);
    unsigned n = take(in, &r, 16);
    if (n != (take(in, &r, 16) ^ 65535)) {
        in->fail(in->user);
        return 1;
    }
    uint32_t pos = s->count;
    while (n--)
        emit(in, &pos, take(in, &r, 8));
    s->count = pos;
    commit(in, r);
    return 0;
}
static HuffEntry decode(Inflate *in, Reader *r, uint32_t table, unsigned width) {
    for (;;) {
        unsigned i = peek(in, r, width) & in->mask[width];
        HuffEntry e = in->load(in->user, table + 8 * i);
        if (e.op == 99)
            return e;
        take(in, r, e.width);
        if (e.op <= 16)
            return e;
        table = e.value;
        width = e.op - 16;
    }
}
int dfs_codes(Inflate *in, uint32_t literals, uint32_t distances, unsigned bl, unsigned bd) {
    InflateState *s = in->state;
    Reader r = {s->bits, s->available};
    uint32_t pos = s->count;
    for (;;) {
        HuffEntry e = decode(in, &r, literals, bl);
        if (e.op == 99)
            return 1;
        if (e.op == 15)
            break;
        if (e.op == 16) {
            emit(in, &pos, e.value);
            continue;
        }
        unsigned length = (uint16_t)e.value + (peek(in, &r, e.op) & in->mask[e.op]);
        take(in, &r, e.op);
        e = decode(in, &r, distances, bd);
        if (e.op == 99)
            return 1;
        unsigned distance = (uint16_t)e.value + (peek(in, &r, e.op) & in->mask[e.op]);
        take(in, &r, e.op);
        while (length--) {
            uint8_t byte = *in->bytes(in->user, s->slide + ((pos - distance) & 32767), 1);
            emit(in, &pos, byte);
        }
    }
    s->count = pos;
    commit(in, r);
    return 0;
}
static int tables(Inflate *in, uint32_t *widths, unsigned nl, unsigned nd, int fixed) {
    uint32_t lt = 0, dt = 0, bl = fixed ? 7 : in->literalBits, bd = fixed ? 5 : in->distanceBits;
    int status = dfs_huffman(in, widths, nl, 257, in->lengths, in->lengthExtra, &lt, &bl);
    if (!status) {
        status = dfs_huffman(in, widths + nl, nd, 0, in->distances, in->distanceExtra, &dt, &bd);
        if (fixed && status == 1)
            status = 0;
    }
    if (!fixed && status == 1)
        in->fail(in->user);
    return status ? status : dfs_codes(in, lt, dt, bl, bd) != 0;
}
int dfs_fixed(Inflate *in) {
    uint32_t widths[288 + 30];
    for (int i = 0; i < 288; i++)
        widths[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
    for (int i = 288; i < 318; i++)
        widths[i] = 5;
    return tables(in, widths, 288, 30, 1);
}
int dfs_dynamic(Inflate *in) {
    Reader r = {in->state->bits, in->state->available};
    unsigned nl = 257 + take(in, &r, 5);
    unsigned nd = 1 + take(in, &r, 5);
    unsigned nb = 4 + take(in, &r, 4);
    if (nl > 286 || nd > 30)
        return 1;
    uint32_t widths[316] = {0}, root = 0, bits = 7;
    for (unsigned i = 0; i < nb; i++) {
        if (in->order[i] >= 19)
            return 1;
        widths[in->order[i]] = take(in, &r, 3);
    }
    int status = dfs_huffman(in, widths, 19, 19, NULL, NULL, &root, &bits);
    if (status)
        return status;
    unsigned last = 0;
    for (unsigned i = 0; i < nl + nd;) {
        unsigned idx = peek(in, &r, bits) & in->mask[bits];
        HuffEntry e = in->load(in->user, root + 8 * idx);
        take(in, &r, e.width);
        unsigned sym = (uint16_t)e.value, repeat = 1;
        if (sym < 16)
            last = sym;
        else {
            if (sym != 16)
                last = 0;
            repeat = (sym == 18 ? 11 : 3) + take(in, &r, sym == 16 ? 2 : sym == 17 ? 3 : 7);
            if (i + repeat > nl + nd)
                return 1;
        }
        while (repeat--)
            widths[i++] = last;
    }
    commit(in, r);
    return tables(in, widths, nl, nd, 0);
}
