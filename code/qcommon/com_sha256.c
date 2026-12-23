/* SPDX-License-Identifier: GPL-3.0-or-later */
/* SHA-256 as specified by FIPS 180-4, section 6.2. No external implementation. */
#include "qcommon/com_sha256.h"
#include <stdint.h>

/** Sizes, rotation distances and schedule lags of the hash, each named by what it counts. */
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
    END_MARK = 128,
    WORD_BYTES = 4,
    WORD_BITS = 32,
    NIBBLE_BITS = 4,
    NIBBLE_MASK = 15,
    LAG_SIGMA_SMALL0 = 15,
    LAG_SIGMA_SMALL1 = 2,
    LAG_PLAIN = 16,
    LAG_MIDDLE = 7,
    SMALL0_ROTATE_A = 7,
    SMALL0_ROTATE_B = 18,
    SMALL0_SHIFT = 3,
    SMALL1_ROTATE_A = 17,
    SMALL1_ROTATE_B = 19,
    SMALL1_SHIFT = 10,
    BIG0_ROTATE_A = 2,
    BIG0_ROTATE_B = 13,
    BIG0_ROTATE_C = 22,
    BIG1_ROTATE_A = 6,
    BIG1_ROTATE_B = 11,
    BIG1_ROTATE_C = 25
};

/** The working variables of a round, named in the order the specification lists them. */
enum { SLOT_A, SLOT_B, SLOT_C, SLOT_D, SLOT_E, SLOT_F, SLOT_G, SLOT_H };

/** First 32 bits of fractional cube roots of the first 64 primes. */
static const uint32_t ROUND_CONSTANTS[SCHEDULE_WORDS] = {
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

/** First 32 bits of fractional square roots of the first 8 primes, the starting hash state. */
static const uint32_t INITIAL_STATE[STATE_WORDS] = {1779033703u, 3144134277u, 1013904242u,
                                                    2773480762u, 1359893119u, 2600822924u,
                                                    528734635u,  1541459225u};

/** Rotates a 32 bit word right by n bits, 0 < n < 32. */
static uint32_t rotate(uint32_t x, unsigned n) {
    return (x >> n) | (x << (WORD_BITS - n));
}

/** Loads one big endian 32 bit word. */
static uint32_t load_word(const uint8_t *p) {
    uint32_t word = 0;
    for (size_t i = 0; i < WORD_BYTES; ++i) {
        word = (word << BITS_PER_BYTE) | p[i];
    }
    return word;
}

/** The small sigma of the message schedule that mixes the word fifteen back. */
static uint32_t small_sigma0(uint32_t x) {
    return rotate(x, SMALL0_ROTATE_A) ^ rotate(x, SMALL0_ROTATE_B) ^ (x >> SMALL0_SHIFT);
}

/** The small sigma of the message schedule that mixes the word two back. */
static uint32_t small_sigma1(uint32_t x) {
    return rotate(x, SMALL1_ROTATE_A) ^ rotate(x, SMALL1_ROTATE_B) ^ (x >> SMALL1_SHIFT);
}

/** The big sigma of the round that mixes the working variable a. */
static uint32_t big_sigma0(uint32_t x) {
    return rotate(x, BIG0_ROTATE_A) ^ rotate(x, BIG0_ROTATE_B) ^ rotate(x, BIG0_ROTATE_C);
}

/** The big sigma of the round that mixes the working variable e. */
static uint32_t big_sigma1(uint32_t x) {
    return rotate(x, BIG1_ROTATE_A) ^ rotate(x, BIG1_ROTATE_B) ^ rotate(x, BIG1_ROTATE_C);
}

/** Expands a 64 byte block into the 64 word message schedule. */
static void schedule(uint32_t w[SCHEDULE_WORDS], const uint8_t bytes[BLOCK_BYTES]) {
    for (size_t i = 0; i < BLOCK_WORDS; ++i) {
        w[i] = load_word(bytes + i * WORD_BYTES);
    }
    for (size_t i = BLOCK_WORDS; i < SCHEDULE_WORDS; ++i) {
        w[i] = w[i - LAG_PLAIN] + small_sigma0(w[i - LAG_SIGMA_SMALL0]) + w[i - LAG_MIDDLE] +
               small_sigma1(w[i - LAG_SIGMA_SMALL1]);
    }
}

/** Runs one round on the working variables with the round constant and schedule word. */
static void round_step(uint32_t s[STATE_WORDS], uint32_t constant, uint32_t word) {
    const uint32_t t = s[SLOT_H] + big_sigma1(s[SLOT_E]) +
                       ((s[SLOT_E] & s[SLOT_F]) ^ (~s[SLOT_E] & s[SLOT_G])) + constant + word;
    const uint32_t u = big_sigma0(s[SLOT_A]) + ((s[SLOT_A] & s[SLOT_B]) ^ (s[SLOT_A] & s[SLOT_C]) ^
                                                (s[SLOT_B] & s[SLOT_C]));
    s[SLOT_H] = s[SLOT_G];
    s[SLOT_G] = s[SLOT_F];
    s[SLOT_F] = s[SLOT_E];
    s[SLOT_E] = s[SLOT_D] + t;
    s[SLOT_D] = s[SLOT_C];
    s[SLOT_C] = s[SLOT_B];
    s[SLOT_B] = s[SLOT_A];
    s[SLOT_A] = t + u;
}

/** Mixes one 64 byte block into the hash state h. */
static void block(uint32_t h[STATE_WORDS], const uint8_t bytes[BLOCK_BYTES]) {
    uint32_t w[SCHEDULE_WORDS];
    uint32_t s[STATE_WORDS];
    schedule(w, bytes);
    for (size_t i = 0; i < STATE_WORDS; ++i) {
        s[i] = h[i];
    }
    for (size_t i = 0; i < SCHEDULE_WORDS; ++i) {
        round_step(s, ROUND_CONSTANTS[i], w[i]);
    }
    for (size_t i = 0; i < STATE_WORDS; ++i) {
        h[i] += s[i];
    }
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
    uint32_t h[STATE_WORDS];
    for (size_t i = 0; i < STATE_WORDS; ++i) {
        h[i] = INITIAL_STATE[i];
    }
    const size_t full = size / BLOCK_BYTES;
    for (size_t i = 0; i < full; ++i) {
        block(h, bytes + i * BLOCK_BYTES);
    }
    finish(h, bytes + full * BLOCK_BYTES, size % BLOCK_BYTES, size);
    for (size_t i = 0; i < DIGEST_BYTES; ++i) {
        const uint8_t b =
            (uint8_t)(h[i / WORD_BYTES] >> ((WORD_BYTES - 1 - i % WORD_BYTES) * BITS_PER_BYTE));
        output[i * 2] = hex[b >> NIBBLE_BITS];
        output[i * 2 + 1] = hex[b & NIBBLE_MASK];
    }
    output[HEX_CHARS] = 0;
}
