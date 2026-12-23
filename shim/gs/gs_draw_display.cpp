// SPDX-License-Identifier: GPL-3.0-or-later
// The display read of the GS: the displayed frame as RGBA words, with the field weave of
// interlaced games.
#include "gs/gs_draw_state.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <vector>

using namespace dfs::gs_draw;

namespace {
/** Widens four 5 5 5 pixels to 8 bits per channel with an opaque alpha. */
inline __m128i expand_rgb555(__m128i v) {
    const auto r = _mm_slli_epi32(_mm_and_si128(v, _mm_set1_epi32(31)), 3);
    const auto g = _mm_slli_epi32(_mm_and_si128(v, _mm_set1_epi32(31 << 5)), 6);
    const auto b = _mm_slli_epi32(_mm_and_si128(v, _mm_set1_epi32(31 << 10)), 9);
    const auto rgb = _mm_or_si128(_mm_or_si128(r, g), b);
    const auto low = _mm_and_si128(_mm_srli_epi32(rgb, 5), _mm_set1_epi32(0x070707));
    return _mm_or_si128(_mm_or_si128(rgb, low), _mm_set1_epi32(0xff000000));
}

/** Reads one row of the displayed frame as opaque RGBA words. */
inline void read_display_row(uint32_t *row, int psm, uint32_t fbp, uint32_t fbw, int dbx, int sy,
                             int w) {
    if (psm == PSMCT32 || psm == PSMCT24) {
        const uint32_t page_row = (sy >> 5) * fbw;
        const uint8_t *blk_row = kGsBt32[(sy & 31) >> 3];
        const uint32_t col_base = ((sy & 7) >> 1) << 4;
        const int ybit = sy & 1;
        for (int x = 0; x < w; ++x) {
            const int sx = dbx + x;
            const uint32_t blk = blk_row[(sx & 63) >> 3] + fbp + ((page_row + (sx >> 6)) << 5);
            const uint32_t word = ((blk << 6) + col_base + gs_w32(sx & 7, ybit)) & 0xFFFFFu;
            row[x] = 0xFF000000u | (gs_vram[word] & 0xFFFFFFu);
        }
    } else if (psm == PSMCT16 || psm == PSMCT16S) {
        int x = 0;
        // A 16-pixel block shares eight words. Gather pairs from one row,
        // then expand the low and high halfwords into their respective pixels.
        for (; !(dbx & 15) && x + 16 <= w; x += 16) {
            const auto *base = gs_vram + gs_locate(psm, fbp, fbw, dbx + x, sy).word;
            for (int i : {0, 4}) {
                const auto *p = base + i * 2;
                const auto words =
                    _mm_unpacklo_epi64(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(p)),
                                       _mm_loadl_epi64(reinterpret_cast<const __m128i *>(p + 4)));
                _mm_storeu_si128(reinterpret_cast<__m128i *>(row + x + i), expand_rgb555(words));
                _mm_storeu_si128(reinterpret_cast<__m128i *>(row + x + i + 8),
                                 expand_rgb555(_mm_srli_epi32(words, 16)));
            }
        }
        for (; x < w; ++x)
            row[x] = 0xff000000u | to_rgba(psm, gs_px_read(psm, fbp, fbw, dbx + x, sy));
    } else {
        for (int x = 0; x < w; ++x) {
            uint32_t c = to_rgba(psm, gs_px_read(psm, fbp, fbw, dbx + x, sy));
            row[x] = 0xFF000000u | (c & 0xFFFFFFu);
        }
    }
}
} // namespace

/** Reads the displayed frame as RGBA words and returns false when no display circuit is on. A game
 * that draws one field of half the height into two buffers in turn is shown as a progressive frame,
 * using each buffer's half pixel parity and a motion adaptive deinterlace. */
bool gs_display_rgba(std::vector<uint32_t> &px, int &w, int &h) {
    bool en1 = gs_pmode & 1, en2 = (gs_pmode >> 1) & 1;
    int ci = en2 ? 1 : (en1 ? 0 : -1);
    if (ci < 0)
        return false;
    uint64_t fb = gs_dispfb[ci], dp = gs_display[ci];
    uint32_t fbp = (uint32_t)(fb & 0x1FF) * 32, fbw = (uint32_t)((fb >> 9) & 63);
    int psm = (int)((fb >> 15) & 31);
    int dbx = (int)((fb >> 32) & 0x7FF), dby = (int)((fb >> 43) & 0x7FF);
    int magh = (int)((dp >> 23) & 15), magv = (int)((dp >> 27) & 3), dw = (int)((dp >> 32) & 0xFFF),
        dh = (int)((dp >> 44) & 0x7FF);
    w = (dw + 1) / (magh + 1);
    h = (dh + 1) / (magv + 1);
    if (w <= 0 || h <= 0 || w > kGsCoordSpan || h > kGsCoordSpan || !fbw)
        return false;
    // A game that draws one field of half the height into two buffers in turn (the scissor is half
    // the frame and the frame is interlaced) is shown as a progressive frame using each buffer's
    // XYOFFSET half-pixel parity and motion-adaptive deinterlacing (full-resolution weave on static
    // pixels, vertical bob on moving pixels).
    static std::vector<uint32_t> field_buf[2], prev_same[2];
    static uint64_t field_stamp[2] = {0, 0};
    static uint64_t present_seq = 0;
    static int fw = 0, fh_saved = 0;
    static uint32_t minfbp = 0xFFFFFFFFu;
    int sch =
        std::max((int)((REG(R_SCISSOR_1) >> 48) & 0x7FF), (int)((REG(R_SCISSOR_2) >> 48) & 0x7FF)) +
        1;
    bool fields = (gs_smode2 & 1) && sch * 2 <= h + 2 && sch >= 64;
    if (fields) {
        const int fh = h / 2;
        if (fw != w || fh_saved != fh) {
            field_buf[0].clear();
            field_buf[1].clear();
            prev_same[0].clear();
            prev_same[1].clear();
            field_stamp[0] = field_stamp[1] = 0;
            fw = w;
            fh_saved = fh;
        }
        ++present_seq;
        const int recorded = g_fbp_field_init ? g_fbp_field[(fbp >> 5) & 0x1FFu] : -1;
        int parity;
        if (recorded >= 0) {
            parity = recorded;
        } else {
            if (fbp < minfbp)
                minfbp = fbp;
            parity = fbp == minfbp ? 0 : 1;
        }
        const bool had_same = field_stamp[parity] != 0;
        prev_same[parity].swap(field_buf[parity]);
        auto &cur = field_buf[parity];
        cur.resize((size_t)w * fh);
        for (int y = 0; y < fh; ++y)
            read_display_row(cur.data() + (size_t)y * w, psm, fbp, fbw, dbx, dby + y, w);
        field_stamp[parity] = present_seq;

        px.resize((size_t)w * h);
        const int other = 1 - parity;
        const bool have_other = field_stamp[other] != 0 && (present_seq - field_stamp[other]) <= 3;
        const auto &prev = field_buf[other];
        const auto &same_old = prev_same[parity];
        const auto &other_old = prev_same[other];
        const bool have_other_old = other_old.size() == cur.size();
        auto avg_px = [](uint32_t a, uint32_t b) -> uint32_t {
            const uint32_t r = ((a & 0xFFu) + (b & 0xFFu) + 1u) >> 1;
            const uint32_t g = (((a >> 8) & 0xFFu) + ((b >> 8) & 0xFFu) + 1u) >> 1;
            const uint32_t bl = (((a >> 16) & 0xFFu) + ((b >> 16) & 0xFFu) + 1u) >> 1;
            return 0xFF000000u | r | (g << 8) | (bl << 16);
        };
        auto px_diff = [](uint32_t a, uint32_t b) -> int {
            const int dr = std::abs(int(a & 0xFFu) - int(b & 0xFFu));
            const int dg = std::abs(int((a >> 8) & 0xFFu) - int((b >> 8) & 0xFFu));
            const int db = std::abs(int((a >> 16) & 0xFFu) - int((b >> 16) & 0xFFu));
            return std::max({dr, dg, db});
        };
        for (int y = 0; y < fh; ++y) {
            const uint32_t *cur_row = cur.data() + (size_t)y * w;
            std::memcpy(px.data() + (size_t)(2 * y + parity) * w, cur_row,
                        (size_t)w * sizeof(uint32_t));
            uint32_t *dst_other = px.data() + (size_t)(2 * y + other) * w;
            if (!have_other) {
                const int y_up = (other == 0) ? std::max(0, y - 1) : y;
                const int y_dn = (other == 0) ? y : std::min(fh - 1, y + 1);
                const uint32_t *up_row = cur.data() + (size_t)y_up * w;
                const uint32_t *dn_row = cur.data() + (size_t)y_dn * w;
                for (int x = 0; x < w; ++x)
                    dst_other[x] = avg_px(up_row[x], dn_row[x]);
            } else if (recorded < 0) {
                std::memcpy(dst_other, prev.data() + (size_t)y * w, (size_t)w * sizeof(uint32_t));
            } else {
                const int y_up = (other == 0) ? std::max(0, y - 1) : y;
                const int y_dn = (other == 0) ? y : std::min(fh - 1, y + 1);
                const uint32_t *up_row = cur.data() + (size_t)y_up * w;
                const uint32_t *dn_row = cur.data() + (size_t)y_dn * w;
                const uint32_t *old_row = prev.data() + (size_t)y * w;
                if (had_same && same_old.size() == cur.size()) {
                    const uint32_t *prev_up = same_old.data() + (size_t)y_up * w;
                    const uint32_t *prev_dn = same_old.data() + (size_t)y_dn * w;
                    const uint32_t *prev_old_row =
                        have_other_old ? (other_old.data() + (size_t)y * w) : nullptr;
                    int x = 0;
                    // Scan four opaque pixels at once. Any RGB channel over the threshold
                    // selects the rounded vertical average for that whole pixel.
                    for (; x + 4 <= w; x += 4) {
                        auto load = [x](const uint32_t *p) {
                            return _mm_loadu_si128(reinterpret_cast<const __m128i *>(p + x));
                        };
                        auto diff = [](__m128i a, __m128i b) {
                            return _mm_sub_epi8(_mm_max_epu8(a, b), _mm_min_epu8(a, b));
                        };
                        const auto up = load(up_row), dn = load(dn_row), old = load(old_row);
                        auto motion =
                            _mm_max_epu8(diff(up, load(prev_up)), diff(dn, load(prev_dn)));
                        if (prev_old_row)
                            motion = _mm_max_epu8(motion, diff(old, load(prev_old_row)));
                        const auto excess = _mm_subs_epu8(motion, _mm_set1_epi8(16));
                        const auto still = _mm_cmpeq_epi32(excess, _mm_setzero_si128());
                        const auto result = _mm_blendv_epi8(_mm_avg_epu8(up, dn), old, still);
                        _mm_storeu_si128(reinterpret_cast<__m128i *>(dst_other + x), result);
                    }
                    for (; x < w; ++x) {
                        int motion = std::max(px_diff(up_row[x], prev_up[x]),
                                              px_diff(dn_row[x], prev_dn[x]));
                        if (prev_old_row)
                            motion = std::max(motion, px_diff(old_row[x], prev_old_row[x]));
                        dst_other[x] = (motion > 16) ? avg_px(up_row[x], dn_row[x]) : old_row[x];
                    }
                } else {
                    for (int x = 0; x < w; ++x) {
                        const uint32_t up = up_row[x], dn = dn_row[x], old = old_row[x];
                        bool comb = false;
                        for (int sh = 0; sh < 24; sh += 8) {
                            const int u = int((up >> sh) & 0xFFu);
                            const int d = int((dn >> sh) & 0xFFu);
                            const int o = int((old >> sh) & 0xFFu);
                            if (o < std::min(u, d) - 24 || o > std::max(u, d) + 24) {
                                comb = true;
                                break;
                            }
                        }
                        dst_other[x] = comb ? avg_px(up, dn) : old;
                    }
                }
            }
        }
        return true;
    }
    px.resize((size_t)w * h);
    for (int y = 0; y < h; ++y)
        read_display_row(px.data() + (size_t)y * w, psm, fbp, fbw, dbx, dby + y, w);
    return true;
}
