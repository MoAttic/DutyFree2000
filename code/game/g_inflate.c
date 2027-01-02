// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_inflate.h"
#include "g_bytes.h"
#include <string.h>

/** Sizes of the guest records that the inflater reads and writes. */
enum { kInflateStateBytes = 40, kHuffEntryBytes = 8 };

/** Scratch allocator: the word rounding mask and the highest address the guest scratch may reach.
 */
enum { kAlignMask = 3 };
static const int32_t kScratchLimit = 0x70004000;
static const uint32_t kScratchStart = 0x70000000;

/** The gzip header: its magic, its method, its flag bits and the bytes that nothing reads. */
enum {
    kGzipMagicFirst = 0x1f,
    kGzipMagicSecond = 0x8b,
    kGzipDeflate = 8,
    kGzipContinued = 0x02,
    kGzipExtra = 0x04,
    kGzipName = 0x08,
    kGzipComment = 0x10,
    kGzipEncrypted = 0x20,
    kGzipFixedBytes = 6
};

/** The two bits of a block header that name its type. */
enum { kBlockTypeBits = 2, kBlockStored = 0, kBlockFixed = 1, kBlockDynamic = 2 };

/** Table entry opcodes: a literal, the end of the block, a link to a subtable and a bad code. */
enum { kOpLiteral = 16, kOpEndOfBlock = 15, kOpTableBase = 16, kOpInvalid = 99 };

/** The high half of a table entry value that stays with the entry when a symbol is assigned. */
static const uint32_t kEntryKeepMask = 0xffff0000u;

/** Status codes the table builder returns. */
enum { kHuffStatusOver = 2, kHuffStatusNoMemory = 3 };

/** Symbols below this number are literals. Larger ones carry a base value and extra bits. */
enum { kLiteralSymbolLimit = 256 };

/** The sliding window: its size in bytes and the mask that wraps a position inside it. */
enum { kWindowBytes = 32768, kWindowMask = 32767 };

/** Bit reader widths: bits in a byte, the mask of a byte boundary and the stored block fields. */
enum { kByteBits = 8, kByteBoundaryMask = 7, kStoredLengthBits = 16, kStoredLengthMask = 65535 };

/** Fixed table shape: symbol counts, the run ends of the code widths and the lookup bits. */
enum {
    kFixedLiterals = 288,
    kFixedDistances = 30,
    kFixedLiteralsEnd = 144,
    kFixedNineBitEnd = 256,
    kFixedSevenBitEnd = 280,
    kFixedLiteralBits = 7,
    kFixedDistanceBits = 5,
    kFixedEightWidth = 8,
    kFixedNineWidth = 9,
    kFixedSevenWidth = 7,
    kFixedDistanceWidth = 5,
    kFixedTotal = kFixedLiterals + kFixedDistances
};

/** Dynamic block header: the field widths, the symbol limits and the repeat code values. */
enum {
    kLengthCodeBase = 257,
    kLiteralCountBits = 5,
    kDistanceCountBits = 5,
    kCodeLengthCountBits = 4,
    kCodeLengthBase = 4,
    kMaxLiteralCodes = 286,
    kMaxDistanceCodes = 30,
    kCodeLengthSymbols = 19,
    kCodeLengthBits = 3,
    kCodeLengthLookupBits = 7,
    kDynamicWidthSlots = 316,
    kRepeatPrevious = 16,
    kRepeatShortZero = 17,
    kRepeatLongZero = 18,
    kRepeatShortBase = 3,
    kRepeatLongBase = 11,
    kRepeatShortBits = 3,
    kRepeatLongBits = 7
};

_Static_assert(sizeof(InflateState) == kInflateStateBytes && sizeof(HuffEntry) == kHuffEntryBytes,
               "inflate layouts");

/** The working state of one Huffman table build. */
typedef struct {
    Inflate *in;
    const HuffSource *source;
    uint32_t *root;
    unsigned counts[HuffMaxBits + 1], symbols[HuffMaxSymbols];
    unsigned min, max, step;
    uint32_t table[HuffMaxBits], prefix[HuffMaxBits], previous;
    unsigned depth, code, index, entries;
    HuffEntry item;
} HuffBuild;

/** Takes a word aligned block of the guest scratch memory and fails when it runs out. */
uint32_t dfs_scratchAlloc(Inflate *in, uint32_t size) {
    uint32_t p = in->state->next;
    in->state->next += (size + kAlignMask) & ~(unsigned)kAlignMask;
    if ((int32_t)in->state->next > kScratchLimit) {
        in->fail(in->user);
    }
    return p;
}

/** Counts how many symbols use each code width. */
static int countWidths(HuffBuild *b) {
    const HuffSource *s = b->source;
    if (s->count > HuffMaxSymbols) {
        return kHuffStatusOver;
    }
    for (unsigned i = 0; i < s->count; i++) {
        if (s->widths[i] > HuffMaxBits) {
            return kHuffStatusOver;
        }
        ++b->counts[s->widths[i]];
    }
    return 0;
}

/** Finds the shortest and the longest code width in use. */
static void widthRange(HuffBuild *b) {
    b->min = 1;
    b->max = HuffMaxBits;
    while (!b->counts[b->min]) {
        ++b->min;
    }
    while (!b->counts[b->max]) {
        --b->max;
    }
}

/** Checks that the code widths do not oversubscribe the code space and reports the slack. */
static int codeSlack(const HuffBuild *b, int *unused) {
    *unused = 1;
    for (unsigned i = 1; i <= b->max; i++) {
        *unused = 2 * *unused - (int)b->counts[i];
        if (*unused < 0) {
            return kHuffStatusOver;
        }
    }
    return 0;
}

/** Orders the symbols by code width, which is the canonical order of the codes. */
static void sortSymbols(HuffBuild *b) {
    unsigned offset[HuffMaxBits + 1] = {0};
    for (unsigned i = 2; i <= b->max; ++i) {
        offset[i] = offset[i - 1] + b->counts[i - 1];
    }
    for (unsigned i = 0; i < b->source->count; ++i) {
        if (b->source->widths[i]) {
            b->symbols[offset[b->source->widths[i]]++] = i;
        }
    }
}

/** Chooses how many index bits the next subtable resolves. */
static unsigned tableWidth(const HuffBuild *b, unsigned len, unsigned left, unsigned consumed) {
    unsigned limit = b->max - consumed < b->step ? b->max - consumed : b->step;
    unsigned width = len - consumed, capacity = 1u << width;
    if (capacity > left) {
        unsigned remaining = capacity - left;
        while (++width < limit) {
            remaining *= 2;
            if (remaining <= b->counts[consumed + width]) {
                break;
            }
            remaining -= b->counts[consumed + width];
        }
    }
    return width;
}

/** Chains a new table header after the previous one, or makes it the root. */
static void linkTable(HuffBuild *b, uint32_t header, uint32_t start) {
    Inflate *in = b->in;
    if (b->previous) {
        HuffEntry link = in->load(in->user, b->previous);
        link.value = start;
        in->store(in->user, b->previous, link);
    } else {
        *b->root = start;
    }
    b->previous = header;
    HuffEntry link = in->load(in->user, header);
    link.value = 0;
    in->store(in->user, header, link);
}

/** Stores the entry of the parent table that points at a new subtable. */
static void parentEntry(HuffBuild *b, unsigned width, uint32_t start, unsigned consumed) {
    Inflate *in = b->in;
    b->prefix[b->depth] = b->code;
    b->item.op = (uint8_t)(kOpTableBase + width);
    b->item.width = (uint8_t)b->step;
    b->item.value = start;
    in->store(in->user,
              b->table[b->depth - 1] + kHuffEntryBytes * (b->code >> (consumed - b->step)),
              b->item);
}

/** Opens the next subtable level and returns a status code. */
static int openTable(HuffBuild *b, unsigned len, unsigned left) {
    unsigned consumed = b->depth * b->step;
    unsigned width = tableWidth(b, len, left, consumed);
    b->entries = 1u << width;
    uint32_t header = dfs_scratchAlloc(b->in, (b->entries + 1) * kHuffEntryBytes);
    if (!header) {
        return kHuffStatusNoMemory;
    }
    uint32_t start = header + kHuffEntryBytes;
    linkTable(b, header, start);
    if (b->depth) {
        parentEntry(b, width, start, consumed);
    }
    b->table[b->depth++] = start;
    return 0;
}

/** Fills the entry of the next symbol in canonical order. */
static void assignItem(HuffBuild *b, unsigned len, unsigned shift) {
    const HuffSource *s = b->source;
    b->item.width = (uint8_t)(len - shift);
    if (b->index >= s->count) {
        b->item.op = kOpInvalid;
        return;
    }
    unsigned symbol = b->symbols[b->index++];
    unsigned op = symbol < kLiteralSymbolLimit ? kOpLiteral : kOpEndOfBlock;
    b->item.op = (uint8_t)(symbol < s->simple ? op : s->extra[symbol - s->simple]);
    b->item.value = (b->item.value & kEntryKeepMask) |
                    (symbol < s->simple ? symbol : s->base[symbol - s->simple]);
}

/** Steps to the next canonical code and leaves the subtables it no longer belongs to. */
static void advanceCode(HuffBuild *b, unsigned len) {
    // Deflate sends the low bit first. Increment the reversed canonical code.
    unsigned bit = 1u << (len - 1);
    while (b->code & bit) {
        b->code ^= bit;
        bit >>= 1;
    }
    b->code ^= bit;
    while (b->depth > 1 &&
           (b->code & ((1u << ((b->depth - 1) * b->step)) - 1)) != b->prefix[b->depth - 1]) {
        --b->depth;
    }
}

/** Writes one code of a given length into every table slot that shares its prefix. */
static void placeCode(HuffBuild *b, unsigned len) {
    Inflate *in = b->in;
    unsigned shift = (b->depth - 1) * b->step;
    assignItem(b, len, shift);
    for (unsigned i = b->code >> shift; i < b->entries; i += 1u << b->item.width) {
        in->store(in->user, b->table[b->depth - 1] + kHuffEntryBytes * i, b->item);
    }
    advanceCode(b, len);
}

/** Builds every table level for the codes of each width and returns a status code. */
static int buildLevels(HuffBuild *b) {
    for (unsigned len = b->min; len <= b->max; ++len) {
        for (unsigned left = b->counts[len]; left; --left) {
            while (len > b->depth * b->step) {
                int status = openTable(b, len, left);
                if (status) {
                    return status;
                }
            }
            placeCode(b, len);
        }
    }
    return 0;
}

/** Builds one Huffman decoding table from code lengths. Each table has a link word in the entry
 * immediately before its first code. */
int dfs_huffman(Inflate *in, const HuffSource *source, uint32_t *root, uint32_t *bits) {
    HuffBuild b = {.in = in, .source = source, .root = root, .item = in->item};
    int status = countWidths(&b);
    if (status) {
        return status;
    }
    if (b.counts[0] == source->count) {
        *root = *bits = 0;
        return 0;
    }
    widthRange(&b);
    const unsigned capped = *bits > b.max ? b.max : *bits;
    b.step = *bits < b.min ? b.min : capped;
    *bits = b.step;
    int unused;
    status = codeSlack(&b, &unused);
    if (status) {
        return status;
    }
    b.counts[b.max] += (unsigned)unused;
    sortSymbols(&b);
    status = buildLevels(&b);
    if (status) {
        return status;
    }
    in->item = b.item;
    return unused != 0 && b.max != 1;
}

/** The bit buffer of a block while it is being read. */
typedef struct {
    uint32_t bits, available;
} Reader;

/** Fills the bit buffer to at least a number of bits and returns it. */
static unsigned peek(Inflate *in, Reader *r, unsigned n) {
    InflateState *s = in->state;
    while (r->available < n) {
        uint32_t byte =
            s->position < s->size ? *in->bytes(in->user, s->input + s->position++, 1) : UINT32_MAX;
        r->bits |= byte << r->available;
        r->available += kByteBits;
    }
    return r->bits;
}

/** Removes a number of bits from the bit buffer and returns them. */
static unsigned take(Inflate *in, Reader *r, unsigned n) {
    unsigned value = peek(in, r, n) & ((1u << n) - 1);
    r->bits >>= n;
    r->available -= n;
    return value;
}

/** Saves the bit buffer back into the inflate state. */
static void commit(Inflate *in, Reader r) {
    in->state->bits = r.bits;
    in->state->available = r.available;
}

/** Copies the pending window bytes to the output buffer. */
void dfs_flush(Inflate *in) {
    InflateState *s = in->state;
    if (!s->count) {
        return;
    }
    bytes_copy(in->bytes(in->user, s->output + s->written, s->count),
               in->bytes(in->user, s->slide, s->count), s->count);
    s->written += s->count;
    s->count = 0;
}

/** Appends one byte to the window and flushes it when the window is full. */
static void emit(Inflate *in, uint32_t *pos, uint8_t byte) {
    *in->bytes(in->user, in->state->slide + (*pos)++, 1) = byte;
    if (*pos == kWindowBytes) {
        in->state->count = *pos;
        dfs_flush(in);
        *pos = 0;
    }
}

/** Copies one stored block to the window. */
int dfs_stored(Inflate *in) {
    InflateState *s = in->state;
    Reader r = {s->bits, s->available};
    take(in, &r, r.available & kByteBoundaryMask);
    unsigned n = take(in, &r, kStoredLengthBits);
    if (n != (take(in, &r, kStoredLengthBits) ^ kStoredLengthMask)) {
        in->fail(in->user);
        return 1;
    }
    uint32_t pos = s->count;
    while (n--) {
        emit(in, &pos, (uint8_t)take(in, &r, kByteBits));
    }
    s->count = pos;
    commit(in, r);
    return 0;
}

/** Decodes one symbol through the table levels and returns its entry. */
static HuffEntry decode(Inflate *in, Reader *r, uint32_t table, unsigned width) {
    for (;;) {
        unsigned i = peek(in, r, width) & in->mask[width];
        HuffEntry e = in->load(in->user, table + kHuffEntryBytes * i);
        if (e.op == kOpInvalid) {
            return e;
        }
        take(in, r, e.width);
        if (e.op <= kOpLiteral) {
            return e;
        }
        table = e.value;
        width = e.op - kOpTableBase;
    }
}

/** Reads a base value and its extra bits for a length or distance entry. */
static unsigned extraValue(Inflate *in, Reader *r, HuffEntry e) {
    unsigned value = (uint16_t)e.value + (peek(in, r, e.op) & in->mask[e.op]);
    take(in, r, e.op);
    return value;
}

/** Decodes the literal, length and distance codes of one compressed block. */
int dfs_codes(Inflate *in, uint32_t literals, uint32_t distances, unsigned bl, unsigned bd) {
    InflateState *s = in->state;
    Reader r = {s->bits, s->available};
    uint32_t pos = s->count;
    for (;;) {
        HuffEntry e = decode(in, &r, literals, bl);
        if (e.op == kOpInvalid) {
            return 1;
        }
        if (e.op == kOpEndOfBlock) {
            break;
        }
        if (e.op == kOpLiteral) {
            emit(in, &pos, (uint8_t)e.value);
            continue;
        }
        unsigned length = extraValue(in, &r, e);
        e = decode(in, &r, distances, bd);
        if (e.op == kOpInvalid) {
            return 1;
        }
        unsigned distance = extraValue(in, &r, e);
        while (length--) {
            uint8_t byte = *in->bytes(in->user, s->slide + ((pos - distance) & kWindowMask), 1);
            emit(in, &pos, byte);
        }
    }
    s->count = pos;
    commit(in, r);
    return 0;
}

/** Builds the literal and distance tables of a block and decodes its codes. */
static int tables(Inflate *in, uint32_t *widths, unsigned nl, unsigned nd, int fixed) {
    uint32_t lt = 0, dt = 0, bl = fixed ? kFixedLiteralBits : in->literalBits;
    uint32_t bd = fixed ? kFixedDistanceBits : in->distanceBits;
    HuffSource literalSource = {widths, nl, kLengthCodeBase, in->lengths, in->lengthExtra};
    int status = dfs_huffman(in, &literalSource, &lt, &bl);
    if (!status) {
        HuffSource distanceSource = {widths + nl, nd, 0, in->distances, in->distanceExtra};
        status = dfs_huffman(in, &distanceSource, &dt, &bd);
        if (fixed && status == 1) {
            status = 0;
        }
    }
    if (!fixed && status == 1) {
        in->fail(in->user);
    }
    return status ? status : dfs_codes(in, lt, dt, bl, bd) != 0;
}

/** Gives the code width of one symbol of the fixed literal alphabet. */
static uint32_t fixedWidth(int symbol) {
    if (symbol < kFixedLiteralsEnd) {
        return kFixedEightWidth;
    }
    if (symbol < kFixedNineBitEnd) {
        return kFixedNineWidth;
    }
    return symbol < kFixedSevenBitEnd ? kFixedSevenWidth : kFixedEightWidth;
}

/** Inflates one block that uses the fixed Huffman tables. */
int dfs_fixed(Inflate *in) {
    uint32_t widths[kFixedTotal];
    for (int i = 0; i < kFixedLiterals; i++) {
        widths[i] = fixedWidth(i);
    }
    for (int i = kFixedLiterals; i < kFixedTotal; i++) {
        widths[i] = kFixedDistanceWidth;
    }
    return tables(in, widths, kFixedLiterals, kFixedDistances, 1);
}

/** Reads the code length code widths in their scrambled order. */
static int readCodeLengths(Inflate *in, Reader *r, uint32_t *widths, unsigned count) {
    for (unsigned i = 0; i < count; i++) {
        if (in->order[i] >= kCodeLengthSymbols) {
            return 1;
        }
        widths[in->order[i]] = take(in, r, kCodeLengthBits);
    }
    return 0;
}

/** Reads one length code symbol and gives how many widths it repeats. */
static unsigned repeatRun(Inflate *in, Reader *r, unsigned sym, unsigned *last) {
    if (sym < kRepeatPrevious) {
        *last = sym;
        return 1;
    }
    if (sym != kRepeatPrevious) {
        *last = 0;
    }
    const unsigned longer = sym == kRepeatShortZero ? kRepeatShortBits : kRepeatLongBits;
    unsigned bits = sym == kRepeatPrevious ? 2 : longer;
    return (sym == kRepeatLongZero ? kRepeatLongBase : kRepeatShortBase) + take(in, r, bits);
}

/** A built decoding table: where its first entry sits and how many bits index it. */
typedef struct {
    uint32_t root, bits;
} CodeTable;

/** Decodes the literal and distance code widths that follow the code length table. */
static int readWidths(Inflate *in, Reader *r, uint32_t *widths, unsigned total,
                      const CodeTable *lengths) {
    unsigned last = 0;
    for (unsigned i = 0; i < total;) {
        unsigned idx = peek(in, r, lengths->bits) & in->mask[lengths->bits];
        HuffEntry e = in->load(in->user, lengths->root + kHuffEntryBytes * idx);
        take(in, r, e.width);
        unsigned repeat = repeatRun(in, r, (uint16_t)e.value, &last);
        if (i + repeat > total) {
            return 1;
        }
        while (repeat--) {
            widths[i++] = last;
        }
    }
    return 0;
}

/** Inflates one block that carries its own Huffman tables. */
int dfs_dynamic(Inflate *in) {
    Reader r = {in->state->bits, in->state->available};
    unsigned nl = kLengthCodeBase + take(in, &r, kLiteralCountBits);
    unsigned nd = 1 + take(in, &r, kDistanceCountBits);
    unsigned nb = kCodeLengthBase + take(in, &r, kCodeLengthCountBits);
    if (nl > kMaxLiteralCodes || nd > kMaxDistanceCodes) {
        return 1;
    }
    uint32_t widths[kDynamicWidthSlots] = {0}, root = 0, bits = kCodeLengthLookupBits;
    if (readCodeLengths(in, &r, widths, nb)) {
        return 1;
    }
    HuffSource lengthSource = {widths, kCodeLengthSymbols, kCodeLengthSymbols, NULL, NULL};
    int status = dfs_huffman(in, &lengthSource, &root, &bits);
    if (status) {
        return status;
    }
    const CodeTable lengths = {root, bits};
    if (readWidths(in, &r, widths, nl + nd, &lengths)) {
        return 1;
    }
    commit(in, r);
    return tables(in, widths, nl, nd, 0);
}

/** The next byte of the gzip header, or all ones past the end of the input. */
static uint32_t headerByte(Inflate *in) {
    InflateState *s = in->state;
    return s->position < s->size ? *in->bytes(in->user, s->input + s->position++, 1) : UINT32_MAX;
}

/** Steps over a name that ends at a zero byte, and fails when the input ends first. */
static void skipName(Inflate *in) {
    uint32_t letter = headerByte(in);
    while (letter != 0 && letter != UINT32_MAX) {
        letter = headerByte(in);
    }
    if (letter != 0) {
        in->fail(in->user);
    }
}

/** Steps over the gzip header and fails on one that the game does not read. */
void dfs_header(Inflate *in) {
    const uint8_t first = (uint8_t)headerByte(in);
    const uint8_t second = (uint8_t)headerByte(in);
    if (first != kGzipMagicFirst || second != kGzipMagicSecond || headerByte(in) != kGzipDeflate) {
        in->fail(in->user);
        return;
    }
    const uint8_t flags = (uint8_t)headerByte(in);
    if (flags & (kGzipEncrypted | kGzipContinued | kGzipComment)) {
        in->fail(in->user);
        return;
    }
    for (int i = 0; i < kGzipFixedBytes; ++i) {
        (void)headerByte(in);
    }
    if (flags & kGzipExtra) {
        uint32_t length = headerByte(in);
        length |= headerByte(in) << kByteBits;
        while (length--) {
            (void)headerByte(in);
        }
    }
    if (flags & kGzipName) {
        skipName(in);
    }
}

/** Reads the header of one block, frees the tables of the last one and decodes the block. */
int dfs_block(Inflate *in, int *last) {
    Reader r = {in->state->bits, in->state->available};
    *last = (int)take(in, &r, 1);
    const unsigned type = take(in, &r, kBlockTypeBits);
    commit(in, r);
    in->state->next = kScratchStart;
    if (type == kBlockDynamic) {
        return dfs_dynamic(in);
    }
    if (type == kBlockStored) {
        return dfs_stored(in);
    }
    if (type == kBlockFixed) {
        return dfs_fixed(in);
    }
    in->fail(in->user);
    return 1;
}

/** Decodes every block of the stream, gives back the unused bytes and flushes the window. */
void dfs_data(Inflate *in) {
    InflateState *s = in->state;
    s->count = 0;
    s->available = 0;
    s->bits = 0;
    int last = 0;
    do {
        if (dfs_block(in, &last) != 0) {
            in->fail(in->user);
            return;
        }
    } while (!last);
    while (s->available >= kByteBits) {
        s->available -= kByteBits;
        s->position--;
    }
    dfs_flush(in);
}
