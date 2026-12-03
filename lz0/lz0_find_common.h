#ifndef LZ0_FIND_COMMON_H
#define LZ0_FIND_COMMON_H

#include "lz0_internal.h"
#include "lz0_simd.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(__GNUC__) || defined(__clang__)
#define LZ0_PREFETCH_R(p) __builtin_prefetch((const void *)(p), 0, 3)
#define LZ0_ALWAYS_INLINE inline __attribute__((always_inline))
#define LZ0_NOINLINE __attribute__((noinline))
#else
#define LZ0_PREFETCH_R(p) ((void)(p))
#define LZ0_ALWAYS_INLINE inline
#define LZ0_NOINLINE
#endif

static inline double sa_now_ms(void) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__)
    return (double)__builtin_ia32_rdtsc() / 2.5e6;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
#endif
}

static inline void census_ml(lz0_sdp_census *cen, int ml) {
    if (!cen)
        return;
    cen->n_matchlen++;
    cen->sum_ml += (uint64_t)ml;
    if ((uint64_t)ml > cen->max_ml)
        cen->max_ml = (uint64_t)ml;
    unsigned u = ml > 0 ? (unsigned)ml : 0u;
    int b = 0;
    if (u) {
#ifdef __GNUC__
        b = 31 - __builtin_clz(u);
#else
        while (u > 1u) {
            u >>= 1;
            b++;
        }
#endif
        if (b > 31)
            b = 31;
    }
    cen->hist_ml[b]++;
}

static inline int already_has_offset(const lz0_match *out, int n, uint32_t off) {
    for (int i = 0; i < n; i++)
        if (out[i].offset == off)
            return 1;
    return 0;
}

static LZ0_ALWAYS_INLINE int match_score(lz0_match m) {
    int L = (int)m.length;
    uint32_t off = m.offset;
    if (L < 2 || off == 0)
        return -1000;
    int msb = ((off - 1) >> 8) + 1;
#ifdef __GNUC__
    int msb_elias = (msb <= 1) ? 1 : ((32 - __builtin_clz((unsigned)msb)) << 1) - 1;
    int len_cost = (L <= 8) ? 3 : (3 + ((32 - __builtin_clz((unsigned)(L - 7))) << 1) - 1);
#else
    int msb_elias = (msb <= 1) ? 1 : 7;
    int len_cost = (L <= 8) ? 3 : 7;
#endif
    int cost = 10 + msb_elias + len_cost;
    int savings = (L << 3) - cost;
    if (off <= 256)
        savings += 4;
    if ((off & 3) == 0)
        savings += 2;
    if ((off & 7) == 0)
        savings += 2;
    return savings;
}

static inline int is_valid_candidate(const lz0_finder *f, uint32_t len, uint32_t off) {
    if (len < 2 || off == 0)
        return 0;
    /* lz0_is_len2_allowed() with its two early accepts folded into a single
     * (mostly not taken) branch in front of the stride scan */
    int mo = f->opts.len2_max_off;
    if ((len == 2) & (mo > 0) & (off > (uint32_t)mo))
        return lz0_is_len2_allowed(f, off);
    return 1;
}

static inline int lz0_kc_ctz32(uint32_t v) {
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_ctz(v);
#else
    int k = 0;
    while (!(v & 1u)) {
        v >>= 1;
        k++;
    }
    return k;
#endif
}

/* Candidate lists up to this size are searched with inline scalar code. */
#ifndef LZ0_KC_SCALAR_MAX
#define LZ0_KC_SCALAR_MAX 8
#endif

/* Scores of the current candidate list, kept in sync by keep_candidate()
 * inside f->kc_score[], together with f->kc_off[] (offsets, contiguous for
 * vector search), f->kc_bloom[] (256-bit presence filter), and f->kc_worst
 * (cached worst slot, -1 when stale). Every write to the list during a
 * lz0_find_matches() call goes through keep_candidate(), so the caches never
 * go stale while they are read. */


/* Cross-TU finder internals shared across lz0_find.c, lz0_sa.c, and lz0_bt.c. */
void lz0_opts_from_globals(const lz0_config *cfg, lz0_config *out);
LZ0_NOINLINE int lz0_keep_candidate_slow(lz0_finder *f, lz0_match *out, int *n, int max_c,
                                         lz0_match m, int m_score, int worst);
void lz0_sa_note_period(lz0_finder *f, uint32_t pos, uint32_t src, int ml);

int lz0_sa_build_full(lz0_finder *f);
int lz0_sa_build_lcp(lz0_finder *f);
int lz0_sa_build_sample(lz0_finder *f, int sample);
void lz0_sa_probe_neighbors_timed(lz0_finder *f, uint32_t pos, int minm, int maxl,
                                  int *best_len, lz0_match *out, int *nout,
                                  lz0_sdp_census *cen);

int lz0_bt_update(lz0_finder *f, uint32_t pos, lz0_match *out, int maxout);

static LZ0_ALWAYS_INLINE int keep_candidate(lz0_finder *f, lz0_match *out, int *n, int max_c,
                                            lz0_match m) {
    if (!is_valid_candidate(f, m.length, m.offset))
        return 0;
    if (max_c > 64)
        max_c = 64;
    int cnt = *n;
    int m_score = -1;
    int worst = -1;

    if (cnt == max_c) {
        worst = f->kc_worst;
        if (worst < 0) {
            worst = cnt <= LZ0_KC_SCALAR_MAX ? lz0_kc_worst_c(f->kc_score, out, cnt)
                                             : lz0_simd_kc_worst(f->kc_score, out, cnt);
            f->kc_worst = worst;
        }
        int worst_score = f->kc_score[worst];
        m_score = match_score(m);
        if (m_score <= worst_score)
            return 0;
    }
    return lz0_keep_candidate_slow(f, out, n, max_c, m, m_score, worst);
}

static LZ0_ALWAYS_INLINE int keep_candidate_gt2(lz0_finder *f, lz0_match *out, int *n, int max_c,
                                                lz0_match m) {
    int cnt = *n;
    int m_score = -1;
    int worst = -1;

    if (cnt == max_c) {
        worst = f->kc_worst;
        if (worst < 0) {
            worst = cnt <= LZ0_KC_SCALAR_MAX ? lz0_kc_worst_c(f->kc_score, out, cnt)
                                             : lz0_simd_kc_worst(f->kc_score, out, cnt);
            f->kc_worst = worst;
        }
        int worst_score = f->kc_score[worst];
        m_score = match_score(m);
        if (m_score <= worst_score)
            return 0;
    } else {
        uint32_t bh = (m.offset * 2654435761u) >> 24;
        uint64_t bbit = 1ull << (bh & 63u);
        uint64_t bval = f->kc_bloom[bh >> 6];
        if (!(bval & bbit)) {
            out[cnt] = m;
            f->kc_off[cnt] = m.offset;
            f->kc_score[cnt] = match_score(m);
            f->kc_bloom[bh >> 6] = bval | bbit;
            f->kc_worst = -1;
            *n = cnt + 1;
            return 1;
        }
    }
    return lz0_keep_candidate_slow(f, out, n, max_c, m, m_score, worst);
}

/* Install or refine a verified periodic segment [base, end) of period p. */

#endif /* LZ0_FIND_COMMON_H */
