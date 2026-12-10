#define _POSIX_C_SOURCE 200809L
#include "lz0_internal.h"
#include "lz0_simd.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if !defined(__wasm__) && !defined(__EMSCRIPTEN__) && !defined(LZ0_NO_THREADS)
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <process.h>
#define LZ0_HAVE_THREADS 1
#else
#include <pthread.h>
#include <unistd.h>
#define LZ0_HAVE_THREADS 1
#endif
#else
#define LZ0_HAVE_THREADS 0
#endif

/* Skip-list depth for levels 7..9 (4 bytes per level per input byte, built
 * on demand by the finder only when long hash-chain walks happen). */
#ifndef LZ0_SKIP_LEVELS_HIGH
#define LZ0_SKIP_LEVELS_HIGH 12
#endif

static void lz0_config_init_defaults(lz0_config *cfg, lz0_parse_t parser) {
    memset(cfg, 0, sizeof(*cfg));
    cfg->min_match = 2;
    cfg->max_chain = 8;
    cfg->max_candidates = 16;
    cfg->parser = parser;
    cfg->score_k = 8;
    cfg->max_states = 2;
    cfg->jump_levels = 0;
    cfg->bt_depth = 0;
    cfg->isolated = 0;
    cfg->level = 0;
    cfg->offset_lsb_bits = 8;
    cfg->len_code = 3;
    cfg->sa_win = 16;
    cfg->sa_sample = 1;
    cfg->sa_hybrid = 1;
    cfg->sa_adapt = 1;
    cfg->sa_csort_v2 = 1;
    cfg->sa_csort_smode = 1;
    cfg->sa_pf_look = 16;
    cfg->sa_count_mode = 1;
    cfg->sa_algo = 1;
    cfg->len2_max_off = 32;
    cfg->ultra_budget = (size_t)768 << 20;
    cfg->ultra_margin = 32;
    cfg->ultra_fine = 8;
}

void lz0_config_default(lz0_config *cfg, lz0_parse_t parser) {
    lz0_config_init_defaults(cfg, parser);
}

void lz0_config_level(lz0_config *cfg, int level) {
    if (level < 1) level = 1;
    if (level > 9) level = 9;

    lz0_config_init_defaults(cfg, LZ0_PARSE_SDP);
    cfg->isolated = 1;
    cfg->level = level;

    if (level == 1) {
        // Fast mode (hash-only Greedy, no SA-IS, minimal memory)
        cfg->min_match = 2;
        cfg->max_chain = 2;
        cfg->max_candidates = 4;
        cfg->parser = LZ0_PARSE_GREEDY;
        cfg->score_k = 8;
        cfg->max_states = 2;
        cfg->jump_levels = 0;
        cfg->bt_depth = 0;
        cfg->sa_win = 0;
        cfg->sa_adapt = 0;
        cfg->sdp_fine_matches = 0;
        cfg->deep_probe = 0;
        cfg->hash4_probe = 0;
    } else if (level == 2) {
        // Fast SDP (hash-only, zero SA-IS allocation)
        cfg->min_match = 2;
        cfg->max_chain = 4;
        cfg->max_candidates = 8;
        cfg->parser = LZ0_PARSE_SDP;
        cfg->score_k = 8;
        cfg->max_states = 2;
        cfg->jump_levels = 0;
        cfg->bt_depth = 0;
        cfg->sa_win = 0;
        cfg->sa_adapt = 0;
        cfg->sdp_fine_matches = 0;
        cfg->deep_probe = 0;
        cfg->hash4_probe = 0;
    } else if (level == 3) {
        // Balanced fast SA + SDP K=2
        cfg->min_match = 2;
        cfg->max_chain = 4;
        cfg->max_candidates = 8;
        cfg->parser = LZ0_PARSE_SDP;
        cfg->score_k = 8;
        cfg->max_states = 2;
        cfg->jump_levels = 0;
        cfg->bt_depth = 0;
        cfg->sa_win = 4;
        cfg->sa_adapt = 1;
        cfg->sdp_fine_matches = 0;
        cfg->deep_probe = 0;
        cfg->hash4_probe = 0;
    } else if (level == 4) {
        // Fast BT6 + hash chain (no SA-IS allocation, SDP K=2)
        cfg->min_match = 2;
        cfg->max_chain = 4;
        cfg->max_candidates = 16;
        cfg->parser = LZ0_PARSE_SDP;
        cfg->score_k = 8;
        cfg->max_states = 2;
        cfg->jump_levels = 0;
        cfg->bt_depth = 6;
        cfg->sa_win = 0;
        cfg->sa_hybrid = 0;
        cfg->sa_thresh = 0;
        cfg->sa_adapt = 0;
        cfg->sdp_fine_matches = 0;
        cfg->deep_probe = 0;
        cfg->hash4_probe = 0;
    } else if (level == 5) {
        // Balanced BT6 + SA2 (SDP K=2)
        cfg->min_match = 2;
        cfg->max_chain = 0;
        cfg->max_candidates = 16;
        cfg->parser = LZ0_PARSE_SDP;
        cfg->score_k = 8;
        cfg->max_states = 2;
        cfg->jump_levels = 0;
        cfg->bt_depth = 6;
        cfg->sa_win = 2;
        cfg->sa_hybrid = 0;
        cfg->sa_thresh = 8;
        cfg->sa_adapt = 4;
        cfg->sdp_fine_matches = 0;
        cfg->deep_probe = 0;
        cfg->hash4_probe = 0;
    } else if (level == 6) {
        // Balanced BT + fast SA (Default)
        cfg->min_match = 2;
        cfg->max_chain = 0;
        cfg->max_candidates = 16;
        cfg->parser = LZ0_PARSE_SDP;
        cfg->score_k = 8;
        cfg->max_states = 2;
        cfg->jump_levels = 0;
        cfg->bt_depth = 8;
        cfg->sa_win = 4;
        cfg->sa_hybrid = 0;
        cfg->sa_thresh = 10;
        cfg->sa_adapt = 6;
        cfg->sdp_fine_matches = 0;
        cfg->deep_probe = 0;
        cfg->hash4_probe = 0;
    } else if (level == 7) {
        // Fast Tiered-SoA Ultra K=8 + BT8 + SA4
        cfg->min_match = 2;
        cfg->max_chain = 0;
        cfg->max_candidates = 32;
        cfg->parser = LZ0_PARSE_ULTRA;
        cfg->score_k = 8;
        cfg->max_states = 8;
        cfg->jump_levels = 0;
        cfg->bt_depth = 8;
        cfg->sa_win = 4;
        cfg->sa_hybrid = 0;
        cfg->sa_thresh = 10;
        cfg->sa_adapt = 6;
        cfg->sdp_fine_matches = 0;
        cfg->deep_probe = 0;
        cfg->hash4_probe = 0;
        cfg->ultra_states = 8;
        cfg->ultra_margin = 4;
        cfg->ultra_fine = 0;
        cfg->ultra_inject = 0;
    } else if (level == 8) {
        // High compression (Ultra K=12 + BT10 + SA8)
        cfg->min_match = 2;
        cfg->max_chain = 0;
        cfg->max_candidates = 32;
        cfg->parser = LZ0_PARSE_ULTRA;
        cfg->score_k = 8;
        cfg->max_states = 12;
        cfg->jump_levels = 0;
        cfg->bt_depth = 10;
        cfg->sa_win = 8;
        cfg->sa_hybrid = 0;
        cfg->sa_thresh = 12;
        cfg->sa_adapt = 8;
        cfg->sdp_fine_matches = 0;
        cfg->deep_probe = 0;
        cfg->hash4_probe = 0;
        cfg->ultra_states = 12;
        cfg->ultra_margin = 6;
        cfg->ultra_fine = 0;
        cfg->ultra_inject = 0;
    } else {
        // Level 9: Ultra maximal compression (BT24 + SA16 + Ultra K=48)
        cfg->min_match = 2;
        cfg->max_chain = 0;
        cfg->max_candidates = 32;
        cfg->parser = LZ0_PARSE_ULTRA;
        cfg->score_k = 8;
        cfg->max_states = 32;
        cfg->jump_levels = LZ0_SKIP_LEVELS_HIGH;
        cfg->bt_depth = 24;
        cfg->sa_win = 16;
        cfg->sa_multiscale = 0;
        cfg->sa_hybrid = 0;
        cfg->sa_thresh = 12;
        cfg->sa_adapt = 8;
        cfg->sdp_fine_matches = 0;
        cfg->deep_probe = 0;
        cfg->hash4_probe = 0;
        cfg->len2_max_off = 0;
        cfg->rle_tail = 64;
        cfg->ultra_states = 48;
        cfg->ultra_margin = 8;
        cfg->ultra_fine = 0;
        cfg->ultra_inject = 0;
    }
}

void lz0_h2c8_apply(void) {
    lz0_chain_prune = 0;
    lz0_chain_noskip = 0;
    lz0_skip_thresh = 0;
    lz0_skip_stride = 0;
    lz0_hash4_probe = 0;
    lz0_deep_probe = 0;
    lz0_sa_win = 16;
    lz0_sa_lcp = 0;
    lz0_sa_sample = 1;
    lz0_sa_hybrid = 1;
    lz0_sa_thresh = 0;
    lz0_sa_adapt = 1;
    lz0_sa_multiscale = 0;
    lz0_sa_csort_v2 = 1;
    lz0_sa_csort_smode = 1;
    lz0_sa_pf_look = 16;
    lz0_sa_count_mode = 1;
    lz0_offset_lsb_bits = 8;
    lz0_len_code = 3;
    lz0_sa_algo = 1;
    lz0_sdp_census_out = NULL;
    lz0_len2_max_off = 32;
    lz0_rle_tail = 0;
}

#if defined(_WIN32)
#if !LZ0_HAVE_THREADS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
static double now_ms(void) {
    LARGE_INTEGER freq, cnt;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&cnt);
    return (double)cnt.QuadPart * 1000.0 / (double)freq.QuadPart;
}
#else
static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}
#endif

static int emit_single_literal(const unsigned char *in, uint32_t n, const lz0_config *cfg,
                               unsigned char **out, size_t *out_sz, lz0_bitacct *acct) {
    if (n > 0x3fffffffu)
        return -1;
    lz0_toklist single_tl;
    lz0_toklist_init(&single_tl);
    if (lz0_toklist_push(&single_tl, 0, n, 0) < 0) {
        lz0_toklist_free(&single_tl);
        return -1;
    }
    int rc = lz0_emit_cfg(in, n, &single_tl, out, out_sz, acct, cfg);
    lz0_toklist_free(&single_tl);
    return rc;
}

static void fill_compress_stats(lz0_stats *stats, const lz0_bitacct *acct, double t0,
                                double t1, double t2, double t3) {
    stats->finder_ms = t1 - t0;
    stats->parse_ms = t2 - t1;
    stats->emit_ms = t3 - t2;
    stats->total_ms = t3 - t0;
    stats->bits_decision = acct->bits_decision;
    stats->bits_elias_len = acct->bits_elias_len;
    stats->bits_offset = acct->bits_offset;
    stats->bits_literal = acct->bits_literal;
    stats->bits_total = acct->bits_decision + acct->bits_elias_len +
                        acct->bits_offset + acct->bits_literal;
}

typedef struct {
    unsigned char *data;
    size_t index;
    size_t cap;
    size_t bit_index;
    int bit_pos; /* bits still free in active control byte: 8 down to 0 */
    uint8_t cur_byte;
    uint32_t n_lit;
    uint32_t n_last;
    uint32_t n_new;
    lz0_bitacct acct;
} lz0_dwr_t;

typedef struct {
    uint32_t p0;
    uint32_t p1;
} lz0_l1_slot;

static inline int l1_clz32(uint32_t v) {
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_clz(v);
#else
    int n = 0;
    while ((v & 0x80000000u) == 0u) {
        v <<= 1;
        n++;
    }
    return n;
#endif
}

static inline int l1_ctz64(uint64_t v) {
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_ctzll(v);
#else
    int n = 0;
    while ((v & 1ull) == 0ull) {
        v >>= 1;
        n++;
    }
    return n;
#endif
}

static inline int l1_matchlen(const unsigned char *a, const unsigned char *b, int max) {
    int n = 0;
#if defined(LZ0_MATCHLEN_LE64)
    while (n + 8 <= max) {
        uint64_t x, y;
        memcpy(&x, a + n, 8);
        memcpy(&y, b + n, 8);
        uint64_t d = x ^ y;
        if (d)
            return n + (l1_ctz64(d) >> 3);
        n += 8;
    }
#endif
    while (n < max && a[n] == b[n])
        n++;
    return n;
}

static int l1_ensure(lz0_dwr_t *w, size_t need) {
    if (w->index + need <= w->cap)
        return 0;
    size_t ncap = w->cap * 2u + need + 64u;
    unsigned char *p = (unsigned char *)realloc(w->data, ncap);
    if (!p)
        return -1;
    w->data = p;
    w->cap = ncap;
    return 0;
}

static inline void l1_byte(lz0_dwr_t *w, unsigned char v) {
    w->data[w->index++] = v;
}

static inline void l1_bits(lz0_dwr_t *w, uint32_t code, int nbits, int cat) {
    if (cat == 0)
        w->acct.bits_decision += (uint64_t)nbits;
    else if (cat == 1)
        w->acct.bits_elias_len += (uint64_t)nbits;
    else if (cat == 2)
        w->acct.bits_offset += (uint64_t)nbits;
    if (nbits <= w->bit_pos) {
        w->bit_pos -= nbits;
        w->cur_byte |= (uint8_t)(code << w->bit_pos);
        w->data[w->bit_index] = w->cur_byte;
        return;
    }
    if (w->bit_pos > 0) {
        int sh = nbits - w->bit_pos;
        w->data[w->bit_index] = (uint8_t)(w->cur_byte | (code >> sh));
        nbits = sh;
    }
    while (nbits >= 8) {
        nbits -= 8;
        w->bit_index = w->index;
        w->data[w->index++] = (uint8_t)(code >> nbits);
    }
    if (nbits == 0) {
        w->bit_pos = 0;
        return;
    }
    w->bit_index = w->index;
    w->data[w->index++] = 0;
    w->bit_pos = 8 - nbits;
    w->cur_byte = (uint8_t)(code << w->bit_pos);
    w->data[w->bit_index] = w->cur_byte;
}

static inline void l1_elias(lz0_dwr_t *w, uint32_t value, int invert, int cat) {
    if (value < 256u) {
        const lz0_elias_lut_t *e = &lz0_elias_lut[value];
        l1_bits(w, invert ? e->inv_code : e->code, e->nbits, cat);
        return;
    }
    int hi = 31 - l1_clz32(value);
    for (int b = hi - 1; b >= 0; b--) {
        uint32_t bit = ((value >> b) & 1u) ^ (uint32_t)(invert != 0);
        l1_bits(w, bit, 2, cat);
    }
    l1_bits(w, 1u, 1, cat);
}

static inline void l1_emit_lit(lz0_dwr_t *w, const unsigned char *p, uint32_t L) {
    l1_bits(w, 0u, 1, 0);
    l1_elias(w, L, 0, 1);
    memcpy(w->data + w->index, p, L);
    w->index += L;
    w->acct.bits_literal += (uint64_t)L << 3;
    w->n_lit++;
}

static inline void l1_emit_last(lz0_dwr_t *w, uint32_t L) {
    l1_bits(w, 0u, 1, 0);
    l1_elias(w, L, 0, 1);
    w->n_last++;
}

static inline void l1_emit_new(lz0_dwr_t *w, uint32_t off, uint32_t L) {
    l1_bits(w, 3u, 2, 0); /* 1 decision + 1 offset present (acct split below) */
    /* Adjust per-category bit split while emitting via single multi-bit write */
    w->acct.bits_decision -= 1;
    w->acct.bits_offset += 1;
    uint32_t msb = ((off - 1u) >> 8) + 1u;
    uint32_t rem = (off - 1u) & 255u;
    l1_elias(w, msb, 1, 2);
    l1_byte(w, (unsigned char)(255u - rem));
    w->acct.bits_offset += 8;
    uint32_t v = L - 1u;
    if (v <= 7u) {
        l1_bits(w, v - 1u, 3, 1);
    } else {
        l1_bits(w, 7u, 3, 1);
        l1_elias(w, v - 7u, 0, 1);
    }
    w->n_new++;
}

static inline int l1_ebits(uint32_t v) {
    return ((32 - l1_clz32(v)) << 1) - 1;
}

static inline int l1_cost_last(uint32_t L) {
    return 1 + l1_ebits(L);
}

static inline int l1_cost_new(uint32_t off, uint32_t L) {
    uint32_t msb = ((off - 1u) >> 8) + 1u;
    return 10 + l1_ebits(msb) + (L <= 8u ? 3 : (3 + l1_ebits(L - 8u)));
}

static inline uint32_t l1_h3(const unsigned char *p, int shift) {
    uint32_t v = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
    return (v * 2654435761u) >> shift;
}

static inline void l1_ht_push(lz0_l1_slot *ht, const unsigned char *in, uint32_t pos, int shift) {
    uint32_t hv = l1_h3(in + pos, shift);
    ht[hv].p1 = ht[hv].p0;
    ht[hv].p0 = pos;
}

static inline uint32_t l1_insert_to(lz0_l1_slot *ht, const unsigned char *in, uint32_t n,
                                    uint32_t ins, uint32_t target, int shift) {
    const uint32_t cap = 12u;
    if (target - ins > cap) {
        for (uint32_t k = 0; k < 6u && ins + k + 2u < n; k++)
            l1_ht_push(ht, in, ins + k, shift);
        for (uint32_t k = 6u; k >= 1u; k--) {
            if (target >= k && target - k >= ins && target - k + 2u < n)
                l1_ht_push(ht, in, target - k, shift);
        }
        return target;
    }
    for (; ins < target && ins + 2u < n; ins++)
        l1_ht_push(ht, in, ins, shift);
    return ins;
}

static int l1_win_high_entropy(const unsigned char *in, uint32_t len) {
    uint32_t counts[256] = {0};
    uint32_t step = len > 2048u ? (len >> 11) : 1u;
    uint32_t sample = 0;
    for (uint32_t i = 0; i < len; i += step) {
        counts[in[i]]++;
        sample++;
    }
    int distinct = 0;
    uint32_t max_c = 0;
    for (int i = 0; i < 256; i++) {
        if (counts[i]) {
            distinct++;
            if (counts[i] > max_c)
                max_c = counts[i];
        }
    }
    return (distinct >= 250 && (uint64_t)max_c * 1000u < (uint64_t)sample * 18u);
}

static inline int l1_better(int bk, int bl, int bc, int L, int c) {
    if (bk < 0)
        return 1;
    long long lhs = (long long)c * bl;
    long long rhs = (long long)bc * L;
    return lhs < rhs || (lhs == rhs && L > bl);
}

static inline void l1_check_pos(const unsigned char *in, uint32_t i, int max_left,
                                uint32_t p, uint32_t w0, uint32_t last_off, uint32_t len2_lim,
                                int min_len, int allow_last, int *bk, int *bl, int *bc, uint32_t *bo) {
    uint32_t off = i - p;
    if (off == last_off)
        return;
    if (*bk >= 0 && (*bl >= max_left || in[p + *bl] != in[i + *bl]))
        return;
    if (lz0_ld16(in + p) != w0)
        return;
    int L = 2 + l1_matchlen(in + i + 2, in + p + 2, max_left - 2);
    if (L < min_len)
        return;
    if (L == 2 && (off > len2_lim || off > 256u))
        return;
    if (L == 3 && off > (allow_last ? 1792u : 3840u))
        return;
    int c = l1_cost_new(off, (uint32_t)L);
    if (((int64_t)L << 3) > (int64_t)(allow_last ? (c + 8) : c) &&
        l1_better(*bk, *bl, *bc, L, c)) {
        *bk = 2;
        *bl = L;
        *bo = off;
        *bc = c;
    }
}

static void l1_find_best(const unsigned char *in, uint32_t n, uint32_t i,
                         const lz0_l1_slot *ht, int shift, const uint32_t mru[4], int nmru,
                         uint32_t last_off, int allow_last, uint32_t len2_lim,
                         int *kind_out, uint32_t *len_out, uint32_t *off_out) {
    uint32_t rem = n - i;
    int max_left = rem > 0x3fffffffu ? 0x3fffffff : (int)rem;
    int bk = -1, bl = 0, bc = 0x3fffffff;
    uint32_t bo = 0;
    uint32_t w0 = lz0_ld16(in + i);

    if (allow_last && last_off >= 1u && last_off <= i && in[i] == in[i - last_off]) {
        int L = l1_matchlen(in + i, in + i - last_off, max_left);
        int c = l1_cost_last((uint32_t)L);
        if (((int64_t)L << 3) > (int64_t)c) {
            bk = 1;
            bl = L;
            bo = last_off;
            bc = c;
        }
    }
    if (i + 2u < n) {
        lz0_l1_slot sl = ht[l1_h3(in + i, shift)];
        if (sl.p0 < i)
            l1_check_pos(in, i, max_left, sl.p0, w0, last_off, len2_lim, 2, allow_last, &bk, &bl, &bc, &bo);
        if (sl.p1 < i)
            l1_check_pos(in, i, max_left, sl.p1, w0, last_off, len2_lim, 2, allow_last, &bk, &bl, &bc, &bo);
    }
    if (!allow_last) {
        for (int k = 0; k < nmru; k++) {
            uint32_t off = mru[k];
            if (off == 0u || off > i)
                continue;
            l1_check_pos(in, i, max_left, i - off, w0, last_off, len2_lim, 3, 0, &bk, &bl, &bc, &bo);
        }
    }
    *kind_out = bk;
    *len_out = (uint32_t)bl;
    *off_out = bo;
}

static inline uint32_t l1_sync_win(const unsigned char *in, uint32_t n, uint32_t i,
                                   uint32_t *next_win, uint32_t cur_lim) {
    if (i >= *next_win) {
        uint32_t widx = i >> LZ0_WIN_SHIFT;
        uint32_t off = widx << LZ0_WIN_SHIFT;
        uint32_t wlen = n - off;
        if (wlen > LZ0_WIN_SIZE)
            wlen = LZ0_WIN_SIZE;
        *next_win = off + LZ0_WIN_SIZE;
        return (wlen >= 1024u && l1_win_high_entropy(in + off, wlen)) ? 32u : 256u;
    }
    return cur_lim;
}

static inline void l1_mru_push(uint32_t mru[4], int *nmru, uint32_t off) {
    if (mru[0] != off) {
        for (int k = 3; k > 0; k--)
            mru[k] = mru[k - 1];
        mru[0] = off;
        if (*nmru < 4)
            (*nmru)++;
    }
}

/* Streaming low-RAM hash-greedy encoder for -1: bounded 2-slot hash buckets,
 * multi-bit LUT bitwriter, capped match-interior inserts, and deferred MRU
 * chaining (~1.0..2.4 B/B peak heap, >=1.5x faster than bytewise emission). */
static int compress_fast_greedy(const unsigned char *in, uint32_t n,
                                unsigned char **out, size_t *out_sz,
                                const lz0_config *cfg, lz0_stats *stats, double t0) {
    lz0_simd_init();
    int hb = 10;
    while (hb < 15 && ((size_t)1u << (hb + 1)) * 8u <= (size_t)n * 3u)
        hb++;
    uint32_t H = 1u << hb;
    int shift = 32 - hb;
    size_t hbytes = (size_t)H * sizeof(lz0_l1_slot);
    lz0_l1_slot *ht = (lz0_l1_slot *)malloc(hbytes);
    if (!ht)
        return -1;
    memset(ht, 0xff, hbytes);

    lz0_dwr_t w;
    memset(&w, 0, sizeof(w));
    w.cap = (size_t)n + 128u;
    w.data = (unsigned char *)malloc(w.cap);
    if (!w.data) {
        free(ht);
        return -1;
    }
    stats->peak_ram = hbytes + w.cap;

    double t1 = now_ms();
    uint32_t i = 0, last_off = LZ0_INITIAL_OFFSET, ins = 0;
    uint32_t next_win = 0, len2_lim = 256u;
    uint32_t mru[4] = {0, 0, 0, 0};
    int nmru = 0;

    while (i < n) {
        uint32_t lit_start = i++;
        uint32_t c_len = 0, c_off = 0;
        int c_kind = -1;
        uint32_t miss = 0;
        while (i < n) {
            len2_lim = l1_sync_win(in, n, i, &next_win, len2_lim);
            ins = l1_insert_to(ht, in, n, ins, i, shift);
            if (n - i < 2u) {
                i++;
                continue;
            }
            l1_find_best(in, n, i, ht, shift, mru, nmru, last_off, 1, len2_lim,
                         &c_kind, &c_len, &c_off);
            if (c_kind >= 0)
                break;
            uint32_t step = (len2_lim == 32u && miss >= 16u)
                                ? (2u + (miss >> 4))
                                : (miss >= 64u ? 2u : 1u);
            if (step > 16u)
                step = 16u;
            miss++;
            i += step;
            if (i > n)
                i = n;
        }
        if (l1_ensure(&w, (size_t)(i - lit_start) + 64u) < 0) {
            free(ht);
            free(w.data);
            return -1;
        }
        if (lit_start == 0u) {
            /* Initial literal decision tag is implicit in the LZ0 stream format. */
            uint32_t flen = i;
            l1_elias(&w, flen, 0, 1);
            memcpy(w.data + w.index, in, flen);
            w.index += flen;
            w.acct.bits_literal += (uint64_t)flen << 3;
            w.n_lit++;
        } else {
            l1_emit_lit(&w, in + lit_start, i - lit_start);
        }
        if (i >= n || c_kind < 0)
            continue;
        if (l1_ensure(&w, 64u) < 0) {
            free(ht);
            free(w.data);
            return -1;
        }
        if (c_kind == 1) {
            l1_emit_last(&w, c_len);
        } else {
            l1_emit_new(&w, c_off, c_len);
            last_off = c_off;
            l1_mru_push(mru, &nmru, c_off);
        }
        i += c_len;
        while (i < n && c_kind == 2) {
            len2_lim = l1_sync_win(in, n, i, &next_win, len2_lim);
            ins = l1_insert_to(ht, in, n, ins, i, shift);
            if (n - i < 2u)
                break;
            int nk = -1;
            uint32_t nl = 0, no = 0;
            l1_find_best(in, n, i, ht, shift, mru, nmru, last_off, 0, len2_lim,
                         &nk, &nl, &no);
            if (nk != 2)
                break;
            if (l1_ensure(&w, 64u) < 0) {
                free(ht);
                free(w.data);
                return -1;
            }
            l1_emit_new(&w, no, nl);
            last_off = no;
            l1_mru_push(mru, &nmru, no);
            i += nl;
        }
    }
    if (l1_ensure(&w, 16u) < 0) {
        free(ht);
        free(w.data);
        return -1;
    }
    l1_bits(&w, 1u, 1, 0);
    l1_bits(&w, 0u, 1, 2);
    free(ht);

    *out = w.data;
    *out_sz = w.index;
    stats->n_literals = w.n_lit;
    stats->n_last = w.n_last;
    stats->n_new = w.n_new;

    /* Zero-inflation safety net (same contract as the general path). */
    int kb = 0;
    size_t tmp = n;
    while (tmp >>= 1)
        kb++;
    size_t single_sz = (size_t)n + (size_t)(2 * kb + 10) / 8u;
    if (*out_sz > single_sz && n <= 0x3fffffffu) {
        unsigned char *alt_out = NULL;
        size_t alt_sz = 0;
        lz0_bitacct alt_acct;
        if (emit_single_literal(in, n, cfg, &alt_out, &alt_sz, &alt_acct) == 0 &&
            alt_sz < *out_sz) {
            free(*out);
            *out = alt_out;
            *out_sz = alt_sz;
            w.acct = alt_acct;
            stats->n_literals = 1;
            stats->n_last = 0;
            stats->n_new = 0;
        } else {
            free(alt_out);
        }
    }

    double t3 = now_ms();
    fill_compress_stats(stats, &w.acct, t0, t1, t3, t3);
    return 0;
}

/* Smallest p <= 8192 such that s[i] == s[i - p] for every i >= p, or 0.
 * KMP runs on at most 16 KiB (Fine & Wilf guarantees any period <= 8192 over
 * the full input equals the minimal period of its 16 KiB prefix) followed by
 * SIMD memcmp verification of the remaining buffer. */
static uint32_t pure_period(const unsigned char *s, uint32_t n) {
    if (n < 3)
        return 0;
    uint32_t km = n < 16384u ? n : 16384u;
    uint32_t *pi = (uint32_t *)malloc((size_t)km * sizeof(uint32_t));
    if (!pi)
        return 0;
    pi[0] = 0;
    uint32_t k = 0;
    for (uint32_t i = 1; i < km; i++) {
        while (k > 0 && s[k] != s[i])
            k = pi[k - 1];
        if (s[k] == s[i])
            k++;
        pi[i] = k;
    }
    uint32_t border = pi[km - 1];
    free(pi);
    if (border < 2)
        return 0;
    uint32_t p = km - border;
    if (p == 0 || p > 8192u || n < p + 2)
        return 0;
    if (p >= 2 && n < p + 4)
        return 0;
    if (n > km && memcmp(s, s + p, n - p) != 0)
        return 0;
    return p;
}

/* Level-9 ultra on a pure repeat whose first period is itself one literal
 * emits exactly that literal plus one match of the tail at offset p
 * (MatchLast when p == 1, because last_offset starts at 1). Doing it here
 * skips the O(n) DP when p == 1 or tail >= 4 (avoiding 2..3-byte edge tails
 * where literal extension / MatchLast(1) / high-entropy min_match differ). */
static int emit_pure_period(const unsigned char *in, uint32_t n, const lz0_config *cfg,
                            unsigned char **out, size_t *out_sz, lz0_stats *stats, double t0) {
    if (cfg->parser != LZ0_PARSE_ULTRA || cfg->len_code != 3 || cfg->offset_lsb_bits != 8 ||
        n > 0x00ffffffu || cfg->ultra_fine != 0 || cfg->ultra_inject != 0 ||
        (!cfg->isolated && (lz0_ultra_fine != 0 || lz0_ultra_inject != 0)) ||
        lz0_sdp_census_out || lz0_stream_census_out)
        return 0;
    uint32_t p = pure_period(in, n);
    if (p == 0)
        return 0;
    unsigned char *pref = NULL;
    size_t pref_sz = 0;
    if (lz0_compress(in, p, &pref, &pref_sz, cfg, NULL) < 0) {
        free(pref);
        return 0;
    }
    unsigned char *lit = NULL;
    size_t lit_sz = 0;
    lz0_bitacct lit_acct;
    int lit_rc = emit_single_literal(in, p, cfg, &lit, &lit_sz, &lit_acct);
    int prefix_is_lit = (lit_rc == 0 && lit_sz == pref_sz && memcmp(lit, pref, lit_sz) == 0);
    free(pref);
    free(lit);
    if (!prefix_is_lit)
        return 0;

    lz0_toklist tl;
    lz0_toklist_init(&tl);
    if (lz0_toklist_push(&tl, 0, p, 0) < 0 || lz0_toklist_push(&tl, p, n - p, p) < 0) {
        lz0_toklist_free(&tl);
        return 0;
    }
    lz0_bitacct acct;
    double t1 = now_ms();
    int rc = lz0_emit_cfg(in, n, &tl, out, out_sz, &acct, cfg);
    double t3 = now_ms();
    lz0_toklist_free(&tl);
    if (rc != 0)
        return -1;
    uint32_t km = n < 16384u ? n : 16384u;
    stats->peak_ram = (size_t)km * sizeof(uint32_t);
    stats->n_literals = 1;
    if (p == LZ0_INITIAL_OFFSET)
        stats->n_last = 1;
    else
        stats->n_new = 1;
    fill_compress_stats(stats, &acct, t0, t1, t1, t3);
    return 1;
}

static int parse_dispatch(lz0_finder *f, lz0_toklist *tl) {
    if (f->opts.parser == LZ0_PARSE_GREEDY)
        return lz0_parse_greedy(f, tl);
    if (f->opts.parser == LZ0_PARSE_SDP)
        return lz0_parse_sdp(f, tl);
    if (f->opts.parser == LZ0_PARSE_ULTRA)
        return lz0_parse_ultra(f, tl);
    return -1;
}

static int finish_from_toklist(const unsigned char *in, size_t in_sz,
                               const lz0_config *emit_cfg, lz0_toklist *tl,
                               unsigned char **out, size_t *out_sz,
                               lz0_stats *stats, double t0, double t1, double t2) {
    lz0_bitacct acct;
    int rc = lz0_emit_cfg(in, (uint32_t)in_sz, tl, out, out_sz, &acct, emit_cfg);
    double t3 = now_ms();

    /* Zero-inflation safety net: replace inflated output with a single LiteralRun. */
    if (rc == 0 && *out && in_sz > 0 && in_sz <= 0x3fffffffu) {
        int k = 0;
        size_t tmp = in_sz;
        while (tmp >>= 1)
            k++;
        size_t single_sz = in_sz + (size_t)(2 * k + 10) / 8;
        if (*out_sz > single_sz) {
            unsigned char *alt_out = NULL;
            size_t alt_sz = 0;
            lz0_bitacct alt_acct;
            if (emit_single_literal(in, (uint32_t)in_sz, emit_cfg, &alt_out, &alt_sz, &alt_acct) == 0 &&
                alt_sz < *out_sz) {
                free(*out);
                *out = alt_out;
                *out_sz = alt_sz;
                acct = alt_acct;
                tl->n = 1;
                tl->t[0].pos = 0;
                tl->t[0].length = (uint32_t)in_sz;
                tl->t[0].offset = 0;
            } else {
                free(alt_out);
            }
        }
    }

    uint32_t lo = LZ0_INITIAL_OFFSET;
    for (uint32_t i = 0; i < tl->n; i++) {
        if (!tl->t[i].offset)
            stats->n_literals++;
        else {
            int is_last = (tl->t[i].offset == lo);
            lo = tl->t[i].offset;
            if (is_last)
                stats->n_last++;
            else
                stats->n_new++;
        }
    }

    fill_compress_stats(stats, &acct, t0, t1, t2, t3);
    return rc;
}

#if LZ0_HAVE_THREADS
typedef struct {
    const lz0_finder *master;
    uint32_t start;
    uint32_t end;
    uint32_t bt_warmup;
    lz0_toklist tl;
    size_t peak_ram;
    int rc;
} lz0_chunk_job;

static int lz0_choose_threads(size_t in_sz, const lz0_config *cfg) {
    if (cfg->parser == LZ0_PARSE_GREEDY || cfg->sa_win <= 0 || cfg->sa_hybrid != 0 ||
        in_sz < (2u << 20) || in_sz >= 0x80000000u)
        return 1;
    if (!cfg->isolated && (lz0_sdp_census_out || lz0_stream_census_out))
        return 1;
    int ncores = 1;
#if defined(_WIN32)
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    ncores = (int)si.dwNumberOfProcessors;
#else
    long sc = sysconf(_SC_NPROCESSORS_ONLN);
    ncores = sc > 0 ? (int)sc : 1;
#endif
    const char *env = getenv("LZ0_THREADS");
    if (env && env[0]) {
        int ev = atoi(env);
        if (ev >= 1)
            ncores = ev;
    }
    if (ncores < 2)
        return 1;
    if (ncores > 8)
        ncores = 8;
    size_t min_chunk = (size_t)512u << 10;
    while (ncores > 1 && in_sz / (size_t)ncores < min_chunk)
        ncores--;
    return ncores;
}

static uint32_t lz0_chunk_bt_warmup(void) {
    uint32_t ov = 256u << 10;
    const char *env = getenv("LZ0_OVERLAP_KB");
    if (env && env[0]) {
        int kb = atoi(env);
        if (kb >= 0 && kb <= 4096)
            ov = (uint32_t)kb << 10;
    }
    return ov;
}

static void run_chunk_job(lz0_chunk_job *j) {
    lz0_toklist_init(&j->tl);
    j->rc = -1;
    j->peak_ram = 0;
    uint32_t m_len = j->end - j->start;
    uint32_t bbase = (j->start > j->bt_warmup) ? (j->start - j->bt_warmup) : 0u;
    uint32_t bt_span = j->end - bbase;
    lz0_finder f;
    if (lz0_finder_init_worker(&f, j->master, j->start, j->end, j->bt_warmup) < 0)
        return;
    size_t fram = (f.bt_son ? (size_t)bt_span * 2u * sizeof(uint32_t) : 0u);
    if (f.opts.parser == LZ0_PARSE_SDP) {
        int k = f.opts.max_states > 0 ? f.opts.max_states : 4;
        if (!(k > 2 && !f.census && m_len <= 0x00ffffffu))
            fram += lz0_ram_sdp(m_len, k);
    }
    int rc = parse_dispatch(&f, &j->tl);
    if (f.opts.parser == LZ0_PARSE_ULTRA ||
        (f.opts.parser == LZ0_PARSE_SDP && f.ultra_peak_ram > 0))
        fram += f.ultra_peak_ram;
    j->peak_ram = fram;
    lz0_finder_free(&f);
    if (rc < 0) {
        lz0_toklist_free(&j->tl);
        return;
    }
    j->rc = 0;
}

#if defined(_WIN32)
static unsigned __stdcall chunk_thread_entry(void *arg) {
    run_chunk_job((lz0_chunk_job *)arg);
    return 0;
}
#else
static void *chunk_thread_entry(void *arg) {
    run_chunk_job((lz0_chunk_job *)arg);
    return NULL;
}
#endif

static int compress_parallel(const unsigned char *in, size_t in_sz,
                             unsigned char **out, size_t *out_sz,
                             const lz0_config *cfg, lz0_stats *stats,
                             double t0, int T) {
    lz0_config wcfg;
    lz0_opts_from_globals(cfg, &wcfg);
    wcfg.isolated = 1;
    if (wcfg.ultra_budget > 0)
        wcfg.ultra_budget /= (size_t)T;

    lz0_finder master;
    if (lz0_finder_init_sa_master(&master, in, (uint32_t)in_sz, &wcfg) < 0)
        return -1;

    uint32_t bt_warm = lz0_chunk_bt_warmup();
    lz0_chunk_job jobs[8];
    memset(jobs, 0, sizeof(jobs));
    uint32_t chunk = (uint32_t)(in_sz / (size_t)T);
    for (int t = 0; t < T; t++) {
        uint32_t s = (uint32_t)t * chunk;
        uint32_t e = (t == T - 1) ? (uint32_t)in_sz : ((uint32_t)(t + 1) * chunk);
        jobs[t].master = &master;
        jobs[t].start = s;
        jobs[t].end = e;
        jobs[t].bt_warmup = bt_warm;
    }

    double t1 = now_ms();
#if defined(_WIN32)
    HANDLE tids[8];
    for (int t = 1; t < T; t++) {
        uintptr_t h = _beginthreadex(NULL, 0, chunk_thread_entry, &jobs[t], 0, NULL);
        if (!h) {
            run_chunk_job(&jobs[t]);
            tids[t] = NULL;
        } else {
            tids[t] = (HANDLE)h;
        }
    }
    run_chunk_job(&jobs[0]);
    for (int t = 1; t < T; t++) {
        if (tids[t]) {
            WaitForSingleObject(tids[t], INFINITE);
            CloseHandle(tids[t]);
        }
    }
#else
    pthread_t tids[8];
    int ok_thr[8];
    memset(ok_thr, 0, sizeof(ok_thr));
    for (int t = 1; t < T; t++) {
        if (pthread_create(&tids[t], NULL, chunk_thread_entry, &jobs[t]) == 0)
            ok_thr[t] = 1;
        else
            run_chunk_job(&jobs[t]);
    }
    run_chunk_job(&jobs[0]);
    for (int t = 1; t < T; t++) {
        if (ok_thr[t])
            pthread_join(tids[t], NULL);
    }
#endif
    double t2 = now_ms();

    lz0_config emit_cfg = master.opts;
    size_t master_ram = master.sa ? (size_t)master.sa_n * sizeof(uint32_t) * 2u : 0u;
    lz0_finder_free(&master);

    int fail = 0;
    uint32_t total_tok = 0;
    size_t peak = master_ram;
    for (int t = 0; t < T; t++) {
        if (jobs[t].rc != 0)
            fail = 1;
        total_tok += jobs[t].tl.n;
        peak += jobs[t].peak_ram;
    }
    stats->peak_ram = peak;
    if (fail) {
        for (int t = 0; t < T; t++)
            lz0_toklist_free(&jobs[t].tl);
        return -1;
    }

    lz0_toklist all_tl;
    lz0_toklist_init(&all_tl);
    if (lz0_toklist_extend(&all_tl, total_tok) == NULL) {
        for (int t = 0; t < T; t++)
            lz0_toklist_free(&jobs[t].tl);
        return -1;
    }
    uint32_t out_n = 0;
    for (int t = 0; t < T; t++) {
        const lz0_toklist *wt = &jobs[t].tl;
        for (uint32_t k = 0; k < wt->n; k++) {
            lz0_token tok = wt->t[k];
            if (out_n > 0 && tok.offset == 0 && all_tl.t[out_n - 1u].offset == 0)
                all_tl.t[out_n - 1u].length += tok.length;
            else
                all_tl.t[out_n++] = tok;
        }
        lz0_toklist_free(&jobs[t].tl);
    }
    all_tl.n = out_n;

    if (!lz0_tokens_valid(&all_tl, (uint32_t)in_sz)) {
        lz0_toklist_free(&all_tl);
        return -1;
    }
    int rc = finish_from_toklist(in, in_sz, &emit_cfg, &all_tl, out, out_sz, stats, t0, t1, t2);
    lz0_toklist_free(&all_tl);
    return rc;
}
#endif

int lz0_compress(const unsigned char *in, size_t in_sz,
                 unsigned char **out, size_t *out_sz,
                 const lz0_config *cfg, lz0_stats *stats) {
    if (!in || in_sz == 0 || in_sz > 0xffffffffu || !out || !out_sz)
        return -1;
    lz0_config local;
    if (!cfg) {
        lz0_config_level(&local, 6);
        cfg = &local;
    } else {
        local = *cfg;
        cfg = &local;
    }
    if (local.max_states >= 16 && in_sz <= 65536) {
        local.max_states = 32;
    }
    lz0_stats dummy;
    if (!stats)
        stats = &dummy;
    memset(stats, 0, sizeof(*stats));

    double t0 = now_ms();
    if (in_sz >= 4096u && in_sz <= 0x3fffffffu && lz0_is_early_incompressible(in, (uint32_t)in_sz)) {
        double t1 = now_ms();
        lz0_bitacct acct;
        int rc = emit_single_literal(in, (uint32_t)in_sz, cfg, out, out_sz, &acct);
        double t3 = now_ms();
        if (rc == 0) {
            stats->n_literals = 1;
            fill_compress_stats(stats, &acct, t0, t1, t1, t3);
        }
        return rc;
    }

    {
        int pr = emit_pure_period(in, (uint32_t)in_sz, cfg, out, out_sz, stats, t0);
        if (pr != 0)
            return pr > 0 ? 0 : -1;
    }

    if (cfg->parser == LZ0_PARSE_GREEDY && cfg->sa_win <= 0 &&
        cfg->bt_depth <= 0 && cfg->jump_levels <= 0 &&
        cfg->max_chain <= 2 && cfg->offset_lsb_bits == 8 &&
        cfg->len_code == 3 && !cfg->hash4_probe &&
        cfg->chain_prune == 0 &&
        (cfg->isolated || (!lz0_sdp_census_out && !lz0_stream_census_out))) {
        return compress_fast_greedy(in, (uint32_t)in_sz, out, out_sz, cfg, stats, t0);
    }

    if (cfg->parser != LZ0_PARSE_GREEDY && in_sz >= 0x80000000u)
        return -1;

#if LZ0_HAVE_THREADS
    {
        int nthr = lz0_choose_threads(in_sz, cfg);
        if (nthr > 1)
            return compress_parallel(in, in_sz, out, out_sz, cfg, stats, t0, nthr);
    }
#endif

    lz0_finder f;
    if (lz0_finder_init(&f, in, (uint32_t)in_sz, cfg) < 0)
        return -1;
    /* finder RAM without the skip list: it is only built on demand (see
     * lz0_find.c) and added below if it was */
    stats->peak_ram = lz0_ram_finder_c(&f.opts, (uint32_t)in_sz, 0);
    if (f.opts.parser == LZ0_PARSE_SDP) {
        int k = f.opts.max_states > 0 ? f.opts.max_states : 4;
        if (!(k > 2 && !f.census && in_sz <= 0x00ffffffu))
            stats->peak_ram += lz0_ram_sdp((uint32_t)in_sz, k);
    }

    lz0_toklist tl;
    lz0_toklist_init(&tl);

    double t1 = now_ms();
    int rc = parse_dispatch(&f, &tl);
    double t2 = now_ms();
    if (f.opts.parser == LZ0_PARSE_ULTRA ||
        (f.opts.parser == LZ0_PARSE_SDP && f.ultra_peak_ram > 0))
        stats->peak_ram += f.ultra_peak_ram;
    if (f.jmp)
        stats->peak_ram += (size_t)in_sz * (size_t)f.jmp_slots * sizeof(uint32_t);
    if (rc < 0 || !lz0_tokens_valid(&tl, (uint32_t)in_sz)) {
        lz0_toklist_free(&tl);
        lz0_finder_free(&f);
        return -1;
    }

    rc = finish_from_toklist(in, in_sz, &f.opts, &tl, out, out_sz, stats, t0, t1, t2);

    lz0_toklist_free(&tl);
    lz0_finder_free(&f);
    return rc;
}

int lz0_compress_container(const unsigned char *in, size_t in_sz,
                           unsigned char **out, size_t *out_sz,
                           const lz0_config *cfg, lz0_stats *stats) {
    if (!out || !out_sz || in_sz > 0xffffffffu)
        return -1;
    *out = NULL;
    *out_sz = 0;
    if (in_sz == 0) {
        unsigned char *hdr = (unsigned char *)malloc(LZ0_CONTAINER_HDR_SIZE);
        if (!hdr)
            return -1;
        hdr[0] = 'L';
        hdr[1] = 'Z';
        hdr[2] = '0';
        hdr[3] = '1';
        hdr[4] = hdr[5] = hdr[6] = hdr[7] = 0;
        if (stats)
            memset(stats, 0, sizeof(*stats));
        *out = hdr;
        *out_sz = LZ0_CONTAINER_HDR_SIZE;
        return 0;
    }
    if (!in)
        return -1;

    unsigned char *raw = NULL;
    size_t raw_sz = 0;
    if (lz0_compress(in, in_sz, &raw, &raw_sz, cfg, stats) != 0)
        return -1;

    unsigned char *cont = (unsigned char *)malloc(LZ0_CONTAINER_HDR_SIZE + raw_sz);
    if (!cont) {
        free(raw);
        return -1;
    }
    uint32_t sz32 = (uint32_t)in_sz;
    cont[0] = 'L';
    cont[1] = 'Z';
    cont[2] = '0';
    cont[3] = '1';
    cont[4] = (unsigned char)(sz32 & 0xffu);
    cont[5] = (unsigned char)((sz32 >> 8) & 0xffu);
    cont[6] = (unsigned char)((sz32 >> 16) & 0xffu);
    cont[7] = (unsigned char)((sz32 >> 24) & 0xffu);
    memcpy(cont + LZ0_CONTAINER_HDR_SIZE, raw, raw_sz);
    free(raw);
    *out = cont;
    *out_sz = LZ0_CONTAINER_HDR_SIZE + raw_sz;
    return 0;
}
