/* SPDX-License-Identifier: GPL-3.0-or-later */
/* SHA-256 as specified by FIPS 180-4, section 6.2. No external implementation. */
#include "qcommon/com_sha256.h"
#include <stdint.h>

enum {
    BLOCK_BYTES = 64,
    BLOCK_WORDS = 16,
    SCHEDULE_WORDS = 64,
    STATE_WORDS = 8,
    DIGEST_BYTES = 32,
    HEX_CHARS = 64,
    LENGTH_FIELD_BYTES = 8,
    PAD_TAIL_BYTES = 2 * BLOCK_BYTES,
    PAD_ROOM_BYTES = BLOCK_BYTES - LENGTH_FIELD_BYTES,
    BITS_PER_BYTE = 8,
    END_MARK = 128
};

/** Rotates a 32 bit word right by n bits, 0 < n < 32. */
static uint32_t rotate(uint32_t x, unsigned n) {
    return (x >> n) | (x << (32u - n));
}

/** Loads one big endian 32 bit word. */
static uint32_t load_word(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/** Expands a 64 byte block into the 64 word message schedule. */
static void schedule(uint32_t w[SCHEDULE_WORDS], const uint8_t bytes[BLOCK_BYTES]) {
    for (size_t i = 0; i < BLOCK_WORDS; ++i) {
        w[i] = load_word(bytes + i * 4);
    }
    for (size_t i = BLOCK_WORDS; i < SCHEDULE_WORDS; ++i) {
        const uint32_t a = w[i - 15], b = w[i - 2];
        w[i] = w[i - 16] + (rotate(a, 7) ^ rotate(a, 18) ^ (a >> 3)) + w[i - 7] +
               (rotate(b, 17) ^ rotate(b, 19) ^ (b >> 10));
    }
}

/** Mixes one 64 byte block into the hash state h. */
static void block(uint32_t h[STATE_WORDS], const uint8_t bytes[BLOCK_BYTES]) {
    /* First 32 bits of fractional cube roots of the first 64 primes. */
    static const uint32_t k[SCHEDULE_WORDS] = {
        1116352408u, 1899447441u, 3049323471u, 3921009573u, 961987163u,  1508970993u, 2453635748u,
        2870763221u, 3624381080u, 310598401u,  607225278u,  1426881987u, 1925078388u, 2162078206u,
        2614888103u, 3248222580u, 3835390401u, 4022224774u, 264347078u,  604807628u,  770255983u,
        1249150122u, 1555081692u, 1996064986u, 2554220882u, 2821834349u, 2952996808u, 3210313671u,
        3336571891u, 3584528711u, 113926993u,  338241895u,  666307205u,  773529912u,  1294757372u,
        1396182291u, 1695183700u, 1986661051u, 2177026350u, 2456956037u, 2730485921u, 2820302411u,
        3259730800u, 3345764771u, 3516065817u, 3600352804u, 4094571909u, 275423344u,  430227734u,
        506948616u,  659060556u,  883997877u,  958139571u,  1322822218u, 1537002063u, 1747873779u,
        1955562222u, 2024104815u, 2227730452u, 2361852424u, 2428436474u, 2756734187u, 3204031479u,
        3329325298u,
    };
    uint32_t w[SCHEDULE_WORDS];
    schedule(w, bytes);
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], v = h[7];
    for (size_t i = 0; i < SCHEDULE_WORDS; ++i) {
        const uint32_t t =
            v + (rotate(e, 6) ^ rotate(e, 11) ^ rotate(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
        const uint32_t u =
            (rotate(a, 2) ^ rotate(a, 13) ^ rotate(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        v = g;
        g = f;
        f = e;
        e = d + t;
        d = c;
        c = b;
        b = a;
        a = t + u;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += v;
}

/** Mixes the padded tail: the leftover bytes, the end mark and the message length in bits. */
static void finish(uint32_t h[STATE_WORDS], const uint8_t *rest, size_t rest_size, size_t total) {
    uint8_t tail[PAD_TAIL_BYTES] = {0};
    for (size_t i = 0; i < rest_size; ++i) {
        tail[i] = rest[i];
    }
    tail[rest_size] = END_MARK;
    const size_t n = rest_size < PAD_ROOM_BYTES ? BLOCK_BYTES : PAD_TAIL_BYTES;
    const uint64_t bits = (uint64_t)total * BITS_PER_BYTE;
    for (size_t i = 0; i < LENGTH_FIELD_BYTES; ++i) {
        tail[n - 1 - i] = (uint8_t)(bits >> (i * BITS_PER_BYTE));
    }
    block(h, tail);
    if (n == PAD_TAIL_BYTES) {
        block(h, tail + BLOCK_BYTES);
    }
}

void Com_SHA256(const void *data, size_t size, char output[COM_SHA256_HEX_BYTES]) {
    static const char hex[] = "0123456789abcdef";
    const uint8_t *bytes = data;
    uint32_t h[STATE_WORDS] = {1779033703u, 3144134277u, 1013904242u, 2773480762u,
                               1359893119u, 2600822924u, 528734635u,  1541459225u};
    const size_t full = size / BLOCK_BYTES;
    for (size_t i = 0; i < full; ++i) {
        block(h, bytes + i * BLOCK_BYTES);
    }
    finish(h, bytes + full * BLOCK_BYTES, size % BLOCK_BYTES, size);
    for (size_t i = 0; i < DIGEST_BYTES; ++i) {
        const uint8_t b = (uint8_t)(h[i / 4] >> (24 - (i % 4) * 8));
        output[i * 2] = hex[b >> 4];
        output[i * 2 + 1] = hex[b & 15];
    }
    output[HEX_CHARS] = 0;
}
