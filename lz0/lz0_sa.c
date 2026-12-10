#include "lz0_find_common.h"

static void sa_counting_sort(uint32_t *sa, uint32_t *out, const int *key, int n, int maxk,
                             lz0_sdp_census *cen, int smode, const lz0_config *opts) {
    double t0 = cen ? sa_now_ms() : 0;
    int *cnt = (int *)calloc((size_t)maxk + 1, sizeof(int));
    double t1 = cen ? sa_now_ms() : 0;
    if (!cnt)
        return;
    const int cmode = opts->sa_count_mode;
    const int look = opts->sa_pf_look;
    if (cmode == 1) {
        for (int i = 0; i < n; i++) {
            if (i + look < n)
                __builtin_prefetch(&key[sa[i + look]], 0, 1);
            cnt[key[sa[i]]]++;
        }
    } else if (cmode == 2) {
        for (int i = 0; i < n; i++) {
            if (i + look < n) {
                __builtin_prefetch(&sa[i + look], 0, 3);
                __builtin_prefetch(&key[sa[i + look]], 0, 1);
            }
            cnt[key[sa[i]]]++;
        }
    } else if (cmode == 3) {
        for (int i = 0; i < n; i++) {
            if (i + look < n) {
                uint32_t s = sa[i + look];
                __builtin_prefetch(&key[s], 0, 1);
                __builtin_prefetch(&cnt[key[s]], 1, 1);
            }
            cnt[key[sa[i]]]++;
        }
    } else {
        for (int i = 0; i < n; i++)
            cnt[key[sa[i]]]++;
    }
    double t2 = cen ? sa_now_ms() : 0;
    for (int i = 1; i <= maxk; i++)
        cnt[i] += cnt[i - 1];
    double t3 = cen ? sa_now_ms() : 0;
    if (smode == 1) {
        for (int i = n - 1; i >= 0; i--) {
            if (i - look >= 0)
                __builtin_prefetch(&out[cnt[key[sa[i - look]]] - 1], 1, 1);
            int k = key[sa[i]];
            out[--cnt[k]] = sa[i];
        }
    } else {
        for (int i = n - 1; i >= 0; i--) {
            int k = key[sa[i]];
            out[--cnt[k]] = sa[i];
        }
    }
    if (cen) {
        double t4 = sa_now_ms();
        cen->ms_cs_clear += t1 - t0;
        cen->ms_cs_count += t2 - t1;
        cen->ms_cs_prefix += t3 - t2;
        cen->ms_cs_scatter += t4 - t3;
    }
    free(cnt);
}

static int sa_build_full_impl(lz0_finder *f, int v2) {
    lz0_sdp_census *cen = (lz0_sdp_census *)f->census;
    int n = (int)f->n;
    double t0 = sa_now_ms();
    uint32_t *sa = (uint32_t *)malloc((size_t)n * sizeof(uint32_t));
    int *rank = (int *)malloc((size_t)n * sizeof(int));
    uint32_t *tmp = (uint32_t *)malloc((size_t)n * sizeof(uint32_t));
    int *nr = (int *)malloc((size_t)n * sizeof(int));
    int *k2 = (int *)malloc((size_t)n * sizeof(int));
    if (!sa || !rank || !tmp || !nr || !k2) {
        free(sa);
        free(rank);
        free(tmp);
        free(nr);
        free(k2);
        return -1;
    }
    for (int i = 0; i < n; i++) {
        sa[i] = (uint32_t)i;
        rank[i] = (int)f->in[i] + 1;
    }
    int maxk = 256;
    if (cen)
        cen->ms_sa_init += sa_now_ms() - t0;
    uint32_t npass = 0;
    for (int k = 1; k < n; k <<= 1) {
        npass++;
        double ta = sa_now_ms();
        int use_shift = (v2 && npass > 1);
        if (!use_shift) {
            for (int i = 0; i < n; i++)
                k2[i] = (i + k < n) ? rank[i + k] + 1 : 0;
            double tb = sa_now_ms();
            sa_counting_sort(sa, tmp, k2, n, maxk + 1, cen, 0, &f->opts);
            double tc = sa_now_ms();
            memcpy(sa, tmp, (size_t)n * sizeof(uint32_t));
            double td = sa_now_ms();
            sa_counting_sort(sa, tmp, rank, n, maxk, cen, 0, &f->opts);
            double te = sa_now_ms();
            memcpy(sa, tmp, (size_t)n * sizeof(uint32_t));
            double tf = sa_now_ms();
            if (cen) {
                cen->ms_sa_k2 += tb - ta;
                cen->ms_sa_csort += (tc - tb) + (te - td);
                cen->ms_sa_copy += (td - tc) + (tf - te);
                cen->n_sa_csort_n += (uint64_t)n * 2u;
            }
        } else {
            int m = 0;
            for (int j = 0; j < n; j++) {
                uint32_t p = sa[j];
                if (p >= (uint32_t)(n - k))
                    tmp[m++] = p;
            }
            for (int j = 0; j < n; j++) {
                uint32_t p = sa[j];
                if (p >= (uint32_t)k)
                    tmp[m++] = p - (uint32_t)k;
            }
            double tb = sa_now_ms();
            sa_counting_sort(tmp, sa, rank, n, maxk, cen, f->opts.sa_csort_smode, &f->opts);
            double tc = sa_now_ms();
            if (cen) {
                cen->ms_sa_k2 += tb - ta;
                cen->ms_sa_csort += tc - tb;
                cen->n_sa_csort_n += (uint64_t)n;
            }
        }
        double tf = sa_now_ms();
        nr[sa[0]] = 1;
        maxk = 1;
        for (int i = 1; i < n; i++) {
            int a = (int)sa[i - 1], b = (int)sa[i];
            int a2 = (a + k < n) ? rank[a + k] : -1;
            int b2 = (b + k < n) ? rank[b + k] : -1;
            if (rank[a] != rank[b] || a2 != b2)
                maxk++;
            nr[b] = maxk;
        }
        memcpy(rank, nr, (size_t)n * sizeof(int));
        double tg = sa_now_ms();
        if (cen)
            cen->ms_sa_rerank += tg - tf;
        if (maxk == n)
            break;
    }
    double th = sa_now_ms();
    uint32_t *rnk = (uint32_t *)malloc((size_t)n * sizeof(uint32_t));
    if (!rnk) {
        free(sa);
        free(rank);
        free(tmp);
        free(nr);
        free(k2);
        return -1;
    }
    for (int i = 0; i < n; i++)
        rnk[i] = (uint32_t)(rank[i] - 1);
    f->sa = sa;
    f->rank = rnk;
    f->sa_n = (uint32_t)n;
    free(rank);
    free(tmp);
    free(nr);
    free(k2);
    if (cen) {
        cen->ms_sa_final += sa_now_ms() - th;
        cen->n_sa_passes = npass;
    }
    return 0;
}

static void sais_get_counts(const int *s, int *C, int n, int k) {
    memset(C, 0, (size_t)k * sizeof(int));
    for (int i = 0; i < n; i++)
        C[s[i]]++;
}

static void sais_get_buckets(const int *C, int *B, int k, int end) {
    int sum = 0;
    if (end) {
        for (int i = 0; i < k; i++) {
            sum += C[i];
            B[i] = sum;
        }
    } else {
        for (int i = 0; i < k; i++) {
            sum += C[i];
            B[i] = sum - C[i];
        }
    }
}

/* L/S suffix types packed 8 per byte (1 = S-type): n / 8 bytes per level
 * instead of n, and a smaller footprint for the random-order lookups of the
 * induction passes. */
#define SAIS_T(t, i) ((unsigned)((t)[(size_t)(i) >> 3] >> ((unsigned)(i) & 7u)) & 1u)
#define SAIS_SET_S(t, i) ((t)[(size_t)(i) >> 3] |= (unsigned char)(1u << ((unsigned)(i) & 7u)))
#define SAIS_LMS(t, i) (SAIS_T(t, i) && !SAIS_T(t, (i) - 1))

static void sais_induce(const int *s, int *sa, const unsigned char *t, const int *C, int *B,
                        int n, int k) {
    sais_get_buckets(C, B, k, 0);
    for (int i = 0; i < n; i++) {
        if (i + 16 < n) {
            int jpf = sa[i + 16] - 1;
            if (jpf >= 0) {
                LZ0_PREFETCH_R(&s[jpf]);
                LZ0_PREFETCH_R(&t[(size_t)jpf >> 3]);
            }
        }
        int j = sa[i] - 1;
        if (j >= 0 && !SAIS_T(t, j))
            sa[B[s[j]]++] = j;
    }
    sais_get_buckets(C, B, k, 1);
    for (int i = n - 1; i >= 0; i--) {
        if (i >= 16) {
            int jpf = sa[i - 16] - 1;
            if (jpf >= 0) {
                LZ0_PREFETCH_R(&s[jpf]);
                LZ0_PREFETCH_R(&t[(size_t)jpf >> 3]);
            }
        }
        int j = sa[i] - 1;
        if (j >= 0 && SAIS_T(t, j))
            sa[--B[s[j]]] = j;
    }
}

static int sais_lms_diff(const int *s, const unsigned char *t, int a, int b) {
    for (int d = 0;; d++) {
        if (s[a + d] != s[b + d] || SAIS_T(t, a + d) != SAIS_T(t, b + d))
            return 1;
        if (d > 0 && SAIS_LMS(t, a + d))
            return 0;
    }
}

/*
 * SA-IS core. ws/ws_len: optional scratch ints owned by the caller and free
 * for the whole call (the recursive call receives the part of its parent's
 * sa that lies between the reduced suffix array sa[0, n1) and the reduced
 * string sa[n - n1, n), which the parent does not touch until the call
 * returns). The bucket arrays C and B are carved from it when they fit, so
 * the recursion does not allocate up to 2 x n1 ints on top of the input.
 * Returns 0, or -1 if a work buffer could not be allocated (sa is then left
 * incomplete and must not be used).
 */
static int sais_core(const int *s, int *sa, int n, int k, int *ws, size_t ws_len) {
    if (n == 1) {
        sa[0] = 0;
        return 0;
    }
    unsigned char *t = (unsigned char *)calloc(((size_t)n + 7u) >> 3, 1);
    int *C = NULL, *B = NULL, *C_own = NULL, *B_own = NULL;
    if (ws && ws_len >= 2u * (size_t)k) {
        C = ws;
        B = ws + k;
    } else if (ws && ws_len >= (size_t)k) {
        B = ws;
        C = C_own = (int *)malloc((size_t)k * sizeof(int));
    } else {
        C = C_own = (int *)malloc((size_t)k * sizeof(int));
        B = B_own = (int *)malloc((size_t)k * sizeof(int));
    }
    if (!t || !C || !B) {
        free(t);
        free(C_own);
        free(B_own);
        return -1;
    }
    SAIS_SET_S(t, n - 1);
    for (int i = n - 2; i >= 0; i--) {
        if (s[i] < s[i + 1] || (s[i] == s[i + 1] && SAIS_T(t, i + 1)))
            SAIS_SET_S(t, i);
    }
    sais_get_counts(s, C, n, k);
    memset(sa, 0xff, (size_t)n * sizeof(int));
    sais_get_buckets(C, B, k, 1);
    for (int i = n - 1; i >= 1; i--)
        if (SAIS_LMS(t, i))
            sa[--B[s[i]]] = i;
    sais_induce(s, sa, t, C, B, n, k);

    int n1 = 0;
    for (int i = 0; i < n; i++) {
        int p = sa[i];
        if (p > 0 && SAIS_LMS(t, p))
            sa[n1++] = p;
    }
    if (n1 > 0) {
        for (int i = n1; i < n; i++)
            sa[i] = -1;
        int name = 0, prev = -1;
        for (int i = 0; i < n1; i++) {
            int pos = sa[i];
            if (prev < 0 || sais_lms_diff(s, t, pos, prev))
                name++;
            sa[n1 + pos / 2] = name - 1;
            prev = pos;
        }
        int *s1 = sa + n - n1;
        for (int i = n - 1, j = n1 - 1; i >= n1; i--) {
            if (sa[i] >= 0)
                s1[j--] = sa[i];
        }
        int *sa1 = sa;
        if (name < n1) {
            /* n1 <= n / 2, so sa[n1, n - n1) is free scratch for the child */
            if (sais_core(s1, sa1, n1, name, sa + n1, (size_t)(n - 2 * n1)) != 0) {
                free(t);
                free(C_own);
                free(B_own);
                return -1;
            }
        } else {
            for (int i = 0; i < n1; i++)
                sa1[s1[i]] = i;
        }
        {
            int j = 0;
            for (int i = 1; i < n; i++)
                if (SAIS_LMS(t, i))
                    s1[j++] = i;
        }
        for (int i = 0; i < n1; i++)
            sa1[i] = s1[sa1[i]];
        for (int i = n1; i < n; i++)
            sa[i] = -1;
        sais_get_buckets(C, B, k, 1);
        for (int i = n1 - 1; i >= 0; i--) {
            int p = sa[i];
            sa[i] = -1;
            sa[--B[s[p]]] = p;
        }
    } else {
        memset(sa, 0xff, (size_t)n * sizeof(int));
    }
    sais_induce(s, sa, t, C, B, n, k);
    free(t);
    free(C_own);
    free(B_own);
    return 0;
}

/*
 * SA-IS over s = in[i] + 1 followed by a 0 sentinel, built in the two
 * buffers that are kept afterwards (f->sa, f->rank) instead of two extra
 * working arrays:
 *   - the rank buffer first holds the integer text s (n + 1 ints),
 *   - the sa buffer receives the (n + 1)-entry suffix array of s, which is
 *     then compacted in place (the sentinel suffix is dropped; out <= i, so
 *     every entry is read before its slot is overwritten),
 *   - once s is dead, the rank buffer is overwritten with the inverse SA.
 * Peak: 2 x (n + 1) x 4 bytes + sais_core's own work buffers (type bits,
 * recursion buckets carved from sa's free middle when they fit), instead of
 * 4 x (n + 1) x 4 bytes + n type bytes per level + malloc'd buckets. The suffix array of a string is
 * unique, so f->sa and f->rank are identical, element for element.
 */
static int sa_build_sais(lz0_finder *f) {
    int n = (int)f->n;
    if (n <= 0 || n == INT_MAX)
        return -1;
    uint32_t *sa = (uint32_t *)malloc(((size_t)n + 1) * sizeof(uint32_t));
    uint32_t *rnk = (uint32_t *)malloc(((size_t)n + 1) * sizeof(uint32_t));
    if (!sa || !rnk) {
        free(sa);
        free(rnk);
        return -1;
    }
    int *s = (int *)rnk;  /* text, dead once sais_core returns */
    int *isa = (int *)sa; /* suffix array of s, compacted below */
    for (int i = 0; i < n; i++)
        s[i] = (int)f->in[i] + 1;
    s[n] = 0;
    if (sais_core(s, isa, n + 1, 257, NULL, 0) != 0) {
        free(sa);
        free(rnk);
        return -1;
    }
    int out = 0;
    for (int i = 0; i < n + 1; i++) {
        int p = isa[i];
        if (p < 0 || p > n) {
            free(sa);
            free(rnk);
            return -1;
        }
        if (p == n)
            continue;
        sa[out] = (uint32_t)p;
        rnk[p] = (uint32_t)out;
        out++;
    }
    if (out != n) {
        free(sa);
        free(rnk);
        return -1;
    }
    f->sa = sa;
    f->rank = rnk;
    f->sa_n = (uint32_t)n;
    return 0;
}

int lz0_sa_build_full(lz0_finder *f) {
    if (f->opts.sa_algo == 1)
        return sa_build_sais(f);
    return sa_build_full_impl(f, f->opts.sa_csort_v2);
}

int lz0_sa_debug_build(const unsigned char *in, size_t n, int v2,
                       uint32_t **sa_out, uint32_t **rank_out) {
    lz0_finder f;
    memset(&f, 0, sizeof(f));
    lz0_opts_from_globals(NULL, &f.opts);
    f.census = lz0_sdp_census_out;
    f.in = in;
    f.n = (uint32_t)n;
    if (sa_build_full_impl(&f, v2) != 0)
        return -1;
    *sa_out = f.sa;
    *rank_out = f.rank;
    return 0;
}

int lz0_sa_debug_build_algo(const unsigned char *in, size_t n, int algo,
                            uint32_t **sa_out, uint32_t **rank_out) {
    lz0_finder f;
    memset(&f, 0, sizeof(f));
    lz0_opts_from_globals(NULL, &f.opts);
    f.census = lz0_sdp_census_out;
    f.in = in;
    f.n = (uint32_t)n;
    int rc;
    if (algo == 1)
        rc = sa_build_sais(&f);
    else
        rc = sa_build_full_impl(&f, f.opts.sa_csort_v2);
    if (rc != 0)
        return -1;
    *sa_out = f.sa;
    *rank_out = f.rank;
    return 0;
}

int lz0_sa_build_lcp(lz0_finder *f) {
    int n = (int)f->n;
    uint32_t *lcp = (uint32_t *)malloc((size_t)n * sizeof(uint32_t));
    if (!lcp)
        return -1;
    memset(lcp, 0, (size_t)n * sizeof(uint32_t));
    int k = 0;
    for (int i = 0; i < n; i++) {
        uint32_t r = f->rank[i];
        if (r == 0) {
            k = 0;
            continue;
        }
        int j = (int)f->sa[r - 1];
        while (i + k < n && j + k < n && f->in[i + k] == f->in[j + k])
            k++;
        lcp[r] = (uint32_t)k;
        if (k > 0)
            k--;
    }
    f->lcp = lcp;
    return 0;
}

int lz0_sa_build_sample(lz0_finder *f, int sample) {
    int n = (int)f->n;
    int ns = 0;
    for (int i = 0; i < n; i++) {
        if ((int)f->sa[i] % sample == 0)
            ns++;
    }
    uint32_t *ssa = (uint32_t *)malloc((size_t)ns * sizeof(uint32_t));
    uint32_t *srnk = (uint32_t *)malloc((size_t)n * sizeof(uint32_t));
    if (!ssa || !srnk) {
        free(ssa);
        free(srnk);
        return -1;
    }
    memset(srnk, 0xff, (size_t)n * sizeof(uint32_t));
    int k = 0;
    for (int i = 0; i < n; i++) {
        uint32_t p = f->sa[i];
        if ((int)p % sample == 0) {
            ssa[k] = p;
            srnk[p] = (uint32_t)k;
            k++;
        }
    }
    free(f->sa);
    free(f->rank);
    f->sa = ssa;
    f->rank = srnk;
    f->sa_n = (uint32_t)ns;
    return 0;
}

static int sa_probe_side(lz0_finder *f, uint32_t pos, uint32_t src, int known,
                         int minm, int maxl, int *best_len, lz0_match *out, int *nout,
                         lz0_sdp_census *cen) {
    const unsigned char *in = f->in;
    int ml;
    /* Every caller has maxl >= minm >= 2. A differing prefix cannot
     * change the candidate list or best_len. Census must still measure
     * the exact (possibly zero or one byte) match as before. */
    if (!cen && known == 0) {
        if (lz0_ld16(in + pos) != lz0_ld16(in + src))
            return 0;
        known = 2;
    }
    int per = lz0_per_ml(f, pos, src, maxl);
    if (per >= 0)
        ml = per;
    else if (known >= maxl)
        ml = maxl;
    else if (known > 0)
        ml = known + lz0_simd_matchlen(in + pos + known, in + src + known, maxl - known);
    else
        ml = lz0_simd_matchlen(in + pos, in + src, maxl);
    if (per < 0 && ml >= 64)
        lz0_sa_note_period(f, pos, src, ml);
    if (cen) {
        census_ml(cen, ml);
        cen->n_chain_check++;
        cen->n_sa_ml++;
        cen->sum_sa_ml += (uint64_t)ml;
        if ((uint64_t)ml > cen->max_sa_ml)
            cen->max_sa_ml = (uint64_t)ml;
        cen->n_sa_ml_bytes += (uint64_t)(ml > known ? ml - known : 0);
        if (ml >= minm)
            cen->n_sa_ml_ok++;
    }
    if (ml >= minm) {
        lz0_match m;
        m.offset = pos - src;
        m.length = (uint32_t)ml;
        if (ml > *best_len)
            *best_len = ml;
        if (cen) {
            int had = already_has_offset(out, *nout, m.offset);
            int kept = keep_candidate(f, out, nout, f->max_candidates, m);
            if (had)
                cen->n_sa_dup++;
            else if (kept)
                cen->n_sa_new_kept++;
            else
                cen->n_sa_new_drop++;
        } else {
            keep_candidate(f, out, nout, f->max_candidates, m);
        }
    }
    return ml;
}

/* Census-free specialization of sa_probe_side with known prefix length (2 or 3). */
static LZ0_ALWAYS_INLINE int sa_probe_side_known(lz0_finder *f, const unsigned char *in,
                                                 uint32_t pos, uint32_t src, const int known,
                                                 int minm, int maxl, int *best_len,
                                                 lz0_match *out, int *nout, int max_c,
                                                 const int gt2) {
    int per = lz0_per_ml(f, pos, src, maxl);
    int ml;
    if (per >= 0)
        ml = per;
    else {
        ml = (known >= maxl) ? maxl
                             : known + lz0_simd_matchlen(in + pos + known, in + src + known,
                                                         maxl - known);
        if (ml >= 64)
            lz0_sa_note_period(f, pos, src, ml);
    }
    if (ml >= minm) {
        lz0_match m;
        m.offset = pos - src;
        m.length = (uint32_t)ml;
        if (ml > *best_len)
            *best_len = ml;
        if (gt2)
            keep_candidate_gt2(f, out, nout, max_c, m);
        else
            keep_candidate(f, out, nout, max_c, m);
    }
    return ml;
}

static LZ0_ALWAYS_INLINE int sa_probe_side_fast(lz0_finder *f, const unsigned char *in,
                                                uint32_t pos, uint32_t src, int minm, int maxl,
                                                int *best_len, lz0_match *out, int *nout,
                                                int max_c) {
    return sa_probe_side_known(f, in, pos, src, 3, minm, maxl, best_len, out, nout, max_c, 1);
}

/* ---- suffix-array neighbour probe -------------------------------------
 *
 * For d = 1, 2, ... the probe reads src = sa[r - d] and sa[r + d] (r is the
 * rank of pos) and compares in + pos with in + src. The comparison is
 * latency-bound: in + src is a random earlier position of the input, so its
 * first bytes are usually a cache miss. While distance d is compared, the
 * probe runs LZ0_SA_PF_K distances ahead: it reads sa[r -/+ (d + K)] (the
 * same or the next cache line of sa[], already streaming in) and issues a
 * read prefetch for in + src. The run-ahead only covers the unit-stride part
 * of the d schedule and, with lz0_sa_adapt, never crosses the next early
 * stop checkpoint (d = 4, then d = 8) until that stop has been ruled out.
 *
 * Prefetches are hints only: every SA index is bounds-checked against
 * [0, sa_n) and every source against [0, n) before use, and the
 * comparisons, their order, the candidate list and the adapt stops are
 * exactly those of the plain loop, so the bitstream is unchanged.
 *
 * The run-ahead only pays off once the input, sa[] and rank[] (9n bytes)
 * outgrow the private caches: on cache-resident inputs the out-of-order
 * core already overlaps these loads and the extra instructions cost more
 * than they hide. It is therefore enabled from LZ0_SA_PF_MIN_INPUT (>= 1)
 * bytes of input on. LZ0_SA_PF_K = 0 compiles the run-ahead out. */
#ifndef LZ0_SA_PF_K
#define LZ0_SA_PF_K 8
#endif
#ifndef LZ0_SA_PF_MIN_INPUT
#define LZ0_SA_PF_MIN_INPUT (2u << 20)
#endif

/* Prefetch and always-inline macros defined above keep_candidate(). */

/* Next probe distance (lz0_sa_multiscale stride schedule). */
static inline int sa_next_d(int d, int ms) {
    if (ms == 0)
        return d + 1;
    if (ms == 1)
        return d < 128 ? d + 1 : d < 256 ? d + 32 : d + 64;
    return d < 48 ? d + 1 : d < 128 ? d + 8 : d < 256 ? d + 16 : d < 512 ? d + 32 : d + 64;
}

/* Prefetch the input bytes both neighbours at distance d point to. Only
 * sources that will actually be compared (src < pos) are fetched; any other
 * value (later positions, or out of range, which a valid SA never produces)
 * is replaced by hot = pos (clamped into [0, n)), whose line is already in
 * L1, so neither a branch nor a wasted L1 fill is spent on it. */
static inline void sa_pf_payload(const uint32_t *sa, const unsigned char *in, uint32_t hot,
                                 int r, int ns, int d) {
    int L = r - d, R = r + d;
    if (L >= 0) {
        uint32_t s = sa[L];
        LZ0_PREFETCH_R(in + (s < hot ? s : hot));
    }
    if (R < ns) {
        uint32_t s = sa[R];
        LZ0_PREFETCH_R(in + (s < hot ? s : hot));
    }
}

/* One side of distance d (rk = r - d or r + d, lcp_ix the LCP slot between
 * rk and its neighbour towards r). with_cen is a compile-time constant at
 * both call sites, so the census-free path carries no census branches. */
static LZ0_ALWAYS_INLINE void sa_probe_one(lz0_finder *f, uint32_t pos, int rk, int lcp_ix,
                                           int *acc, int use_lcp, int minm, int maxl,
                                           int *best_len, lz0_match *out, int *nout,
                                           lz0_sdp_census *cen, const int with_cen) {
    uint32_t src = f->sa[rk];
    if (with_cen)
        cen->n_sa_cmp++;
    if (use_lcp) {
        int v = (int)f->lcp[lcp_ix];
        if (v < *acc)
            *acc = v;
    }
    if (src < pos) {
        int known = 0;
        if (use_lcp) {
            known = *acc;
            if (known < 0)
                known = 0;
            if (known > maxl)
                known = maxl;
        }
        sa_probe_side(f, pos, src, known, minm, maxl, best_len, out, nout,
                      with_cen ? cen : NULL);
    } else if (with_cen) {
        cen->n_sa_src_skip++;
    }
}

/* Batch the common, non-LCP interior pair. Invalid sources are mapped to
 * pos before the prefix load: no future/end-of-input suffix is read.
 * The two independent loads build a hit mask without branching on
 * src < pos. Consume it left first, exactly as in the scalar loop; shorter
 * matches remain candidates even when they cannot improve best_len. */
static LZ0_ALWAYS_INLINE void sa_probe_pair(lz0_finder *f, uint32_t pos, int left,
                                            int right, uint32_t prefix, int minm, int maxl,
                                            int *best_len, lz0_match *out, int *nout) {
    uint32_t srcL = f->sa[left], srcR = f->sa[right];
    uint32_t okL = (uint32_t)(srcL < pos), okR = (uint32_t)(srcR < pos);
    uint32_t safeL = okL ? srcL : pos, safeR = okR ? srcR : pos;
    uint32_t hits = (okL & (uint32_t)(lz0_ld16(f->in + safeL) == prefix)) |
                    ((okR & (uint32_t)(lz0_ld16(f->in + safeR) == prefix)) << 1);
    while (hits) {
        uint32_t src = (hits & 1u) ? srcL : srcR;
        hits &= hits - 1u;
        sa_probe_side_known(f, f->in, pos, src, 2, minm, maxl, best_len, out, nout,
                            f->max_candidates, 0);
    }
}

/* with_cen and with_pf are compile-time constants at every call site: the
 * census-free path carries no census branches, and inputs below
 * LZ0_SA_PF_MIN_INPUT run a loop with no prefetch code at all. */
static inline int sa_max_score(int ml) {
    return (ml << 3) - (ml <= 8 ? 6 : 9);
}

static LZ0_ALWAYS_INLINE void sa_probe_core(lz0_finder *f, uint32_t pos, int minm, int maxl,
                                            int *best_len, lz0_match *out, int *nout,
                                            lz0_sdp_census *cen, const int with_cen,
                                            const int with_pf) {
    (void)with_pf; /* unused when LZ0_SA_PF_K == 0 */
    if (f->opts.sa_win <= 0 || !f->sa || !f->rank)
        return;
    uint32_t n = f->n;
    uint32_t full_n = f->in_n ? f->in_n : n;
    int win = f->sa_win;
    uint32_t qpos = pos;
    if (f->sa_sample > 1) {
        uint32_t rem = pos % (uint32_t)f->sa_sample;
        if (rem)
            qpos = pos - rem;
    }
    uint32_t rr = (qpos < n) ? f->rank[qpos] : 0xffffffffu;
    if (rr == 0xffffffffu || rr >= f->sa_n)
        return;
    int r = (int)rr;
    int ns = (int)f->sa_n;
    int accL = INT_MAX;
    int accR = INT_MAX;
    int use_lcp = (f->opts.sa_lcp && f->lcp && f->sa_sample <= 1 && !f->opts.sa_multiscale);
    const uint32_t prefix = (!with_cen && !use_lcp) ? lz0_ld16(f->in + pos) : 0;
    int adapt = f->opts.sa_adapt;
    int ms = f->opts.sa_multiscale;
    int stop_at = 0;
    if (with_cen)
        cen->n_sa_invoke++;
    int max_d = win;
    if (ms == 1 && max_d < 512)
        max_d = 512;
    if (ms == 2 && max_d < 1024)
        max_d = 1024;

    int left_on = 1;
    int right_on = 1;
    int left_l2 = 0;
    int right_l2 = 0;
    const int can_stop =
        (!with_cen && !use_lcp && f->sa_sample <= 1 && minm >= 2 && maxl >= 2 && max_d > 32);
    const unsigned char *in_p = f->in;
    if (!with_cen && !use_lcp && !can_stop && f->sa_sample <= 1 && minm >= 2 && maxl >= 2 &&
        ms == 0 && max_d <= 16 && r - max_d >= 0 && r + max_d < ns) {
        /* Interior window, plain pair schedule: stop each side once the sorted
         * SA exits the 2-byte prefix (exact whenever s < pos) and skip known
         * len=2 mismatches when the candidate list is saturated with >=3B hits. */
        const uint32_t *sa0 = f->sa;
        const int adapt_th = (adapt == 2) ? 12 : (adapt >= 3) ? adapt : 16;
        const int max_c = f->max_candidates > 64 ? 64 : f->max_candidates;
        int stop_l2 = 0;
        if (*nout == max_c && minm <= 2) {
            int w = f->kc_worst;
            if (w < 0) {
                w = max_c <= LZ0_KC_SCALAR_MAX
                        ? lz0_kc_worst_c(f->kc_score, out, max_c)
                        : lz0_simd_kc_worst(f->kc_score, out, max_c);
                f->kc_worst = w;
            }
            if (f->kc_score[w] >= 10 && *best_len >= 2)
                stop_l2 = 1;
        }
        int lo = 1;
        int l_on = 1, r_on = 1;
        while (lo <= max_d && (l_on || r_on)) {
            int hi = adapt ? (lo <= 4 ? 4 : lo <= 8 ? 8 : max_d) : max_d;
            if (hi > max_d)
                hi = max_d;
            uint32_t srcs[32];
            int nb = 0;
            for (int dd = lo; dd <= hi && (l_on || r_on); dd++) {
                if (l_on) {
                    uint32_t sL = sa0[r - dd];
                    if (sL < pos) {
                        if (lz0_ld16(in_p + sL) == prefix)
                            srcs[nb++] = sL;
                        else
                            l_on = 0;
                    }
                }
                if (r_on) {
                    uint32_t sR = sa0[r + dd];
                    if (sR < pos) {
                        if (lz0_ld16(in_p + sR) == prefix)
                            srcs[nb++] = sR;
                        else
                            r_on = 0;
                    }
                }
            }
            for (int j = 0; j < nb; j++) {
                uint32_t src = srcs[j];
                if (stop_l2 && maxl >= 3 && in_p[src + 2] != in_p[pos + 2])
                    continue;
                sa_probe_side_known(f, in_p, pos, src, 2, minm, maxl, best_len, out, nout,
                                    max_c, 0);
            }
            if (adapt && (hi == 4 || hi == 8) && *best_len >= adapt_th)
                return;
            lo = hi + 1;
        }
        return;
    }
    int d = 1;
#if LZ0_SA_PF_K > 0
    const uint32_t *sa = f->sa;
    const unsigned char *in = f->in;
    const uint32_t hot = pos < n ? pos : 0; /* every prefetch stays in [0, n) */
    /* last distance of the unit-stride part of the schedule */
    int unit_d = ms == 0 ? max_d : ms == 1 ? 128 : 48;
    if (unit_d > max_d)
        unit_d = max_d;
    /* with adapt, the probe may stop right after d = 4 or d = 8: run ahead
     * only up to the next checkpoint until that stop is ruled out */
    int pf_lim = (adapt && unit_d > 4) ? 4 : unit_d;
    /* prologue: distances 2 .. K (d = 1 is used immediately) */
    if (with_pf)
        for (int k = 2; k <= LZ0_SA_PF_K && k <= pf_lim; k++)
            sa_pf_payload(sa, in, hot, r, ns, k);
#endif

    while (d <= max_d) {
        if (d == 9 && can_stop && ms == 0 && max_d - 8 <= 128 && LZ0_SIMD_HAS_SA_SCAN()) {
            uint32_t srcL[128], srcR[128];
            uint8_t kL[128], kR[128];
            int max_c = f->max_candidates > 64 ? 64 : f->max_candidates;
            int ws_init = INT_MIN;
            if (*nout == max_c) {
                int w = f->kc_worst;
                if (w < 0) {
                    w = max_c <= LZ0_KC_SCALAR_MAX
                            ? lz0_kc_worst_c(f->kc_score, out, max_c)
                            : lz0_simd_kc_worst(f->kc_score, out, max_c);
                    f->kc_worst = w;
                }
                ws_init = f->kc_score[w];
            }
            uint8_t stop_l2 = (uint8_t)(*nout == max_c && ws_init >= 10 && *best_len >= 2);
            uint32_t l2_cut =
                stop_l2 ? 0u : (*nout == max_c && ws_init >= 4) ? 257u : 0xffffffffu;
            uint8_t ge3_ok = (uint8_t)(maxl >= 3);
            uint8_t b2 = ge3_ok ? in_p[pos + 2] : 0;
            int nhL = 0, nhR = 0;
            if (left_on && r >= 9) {
                int cntL = max_d - 8;
                if (cntL > r - 8)
                    cntL = r - 8;
                lz0_sa_scan_args aL = {f->sa + r - 9, in_p, pos, full_n, cntL, -1,
                                       (uint16_t)prefix, b2, (uint8_t)left_l2, stop_l2,
                                       ge3_ok, l2_cut, 0, srcL, kL};
                nhL = lz0_simd_sa_scan_side(&aL);
            }
            if (right_on && r + 9 < ns) {
                int cntR = max_d - 8;
                if (cntR > ns - r - 9)
                    cntR = ns - r - 9;
                lz0_sa_scan_args aR = {f->sa + r + 9, in_p, pos, full_n, cntR, 1,
                                       (uint16_t)prefix, b2, (uint8_t)right_l2, stop_l2,
                                       ge3_ok, l2_cut, 0, srcR, kR};
                nhR = lz0_simd_sa_scan_side(&aR);
            }
            int iL = 0, iR = 0;
            while ((iL < nhL && left_on) || (iR < nhR && right_on)) {
                int takeL;
                if (!(iR < nhR && right_on))
                    takeL = 1;
                else if (!(iL < nhL && left_on))
                    takeL = 0;
                else
                    takeL = ((kL[iL] & 0x7fu) <= (kR[iR] & 0x7fu));
                uint32_t src;
                uint8_t kb;
                int *side_on;
                if (takeL) {
                    src = srcL[iL];
                    kb = kL[iL];
                    iL++;
                    side_on = &left_on;
                    if (iL + 1 < nhL && (kL[iL + 1] & 0x80u))
                        LZ0_PREFETCH_R(in_p + srcL[iL + 1]);
                } else {
                    src = srcR[iR];
                    kb = kR[iR];
                    iR++;
                    side_on = &right_on;
                    if (iR + 1 < nhR && (kR[iR + 1] & 0x80u))
                        LZ0_PREFETCH_R(in_p + srcR[iR + 1]);
                }
                if (!(kb & 0x80u)) {
                    if (minm <= 2) {
                        if (2 > *best_len)
                            *best_len = 2;
                        if (*nout == max_c) {
                            int w = f->kc_worst;
                            if (w < 0) {
                                w = max_c <= LZ0_KC_SCALAR_MAX
                                        ? lz0_kc_worst_c(f->kc_score, out, max_c)
                                        : lz0_simd_kc_worst(f->kc_score, out, max_c);
                                f->kc_worst = w;
                            }
                            if (f->kc_score[w] >= 10) {
                                *side_on = 0;
                                continue;
                            }
                        }
                        lz0_match m;
                        m.offset = pos - src;
                        m.length = 2u;
                        keep_candidate(f, out, nout, max_c, m);
                    }
                    if (*nout == max_c) {
                        int w = f->kc_worst;
                        if (w < 0) {
                            w = max_c <= LZ0_KC_SCALAR_MAX
                                    ? lz0_kc_worst_c(f->kc_score, out, max_c)
                                    : lz0_simd_kc_worst(f->kc_score, out, max_c);
                            f->kc_worst = w;
                        }
                        if (2 <= *best_len && 10 <= f->kc_score[w])
                            *side_on = 0;
                    }
                    continue;
                }
                if (*nout == max_c) {
                    int w = f->kc_worst;
                    if (w < 0) {
                        w = max_c <= LZ0_KC_SCALAR_MAX
                                ? lz0_kc_worst_c(f->kc_score, out, max_c)
                                : lz0_simd_kc_worst(f->kc_score, out, max_c);
                        f->kc_worst = w;
                    }
                    int ws = f->kc_score[w];
                    if (ws >= 18 && maxl >= 4 && in_p[src + 3] != in_p[pos + 3]) {
                        if (minm <= 3 && 3 > *best_len)
                            *best_len = 3;
                        *side_on = 0;
                        continue;
                    }
                }
                int ml = sa_probe_side_fast(f, in_p, pos, src, minm, maxl, best_len, out,
                                            nout, max_c);
                if (*nout == max_c) {
                    int w = f->kc_worst;
                    if (w < 0) {
                        w = max_c <= LZ0_KC_SCALAR_MAX
                                ? lz0_kc_worst_c(f->kc_score, out, max_c)
                                : lz0_simd_kc_worst(f->kc_score, out, max_c);
                        f->kc_worst = w;
                    }
                    if (ml <= *best_len && sa_max_score(ml) <= f->kc_score[w])
                        *side_on = 0;
                }
            }
            break;
        }
#if LZ0_SA_PF_K > 0
        if (with_pf && d + LZ0_SA_PF_K <= pf_lim)
            sa_pf_payload(sa, in, hot, r, ns, d + LZ0_SA_PF_K);
#endif
        if (can_stop) {
            int mlL = -1, mlR = -1;
            if (left_on && right_on && r - d >= 0 && r + d < ns) {
                uint32_t srcL = f->sa[r - d];
                uint32_t srcR = f->sa[r + d];
                uint32_t eqL = (srcL + 1u < full_n) && (lz0_ld16(in_p + srcL) == prefix);
                uint32_t eqR = (srcR + 1u < full_n) && (lz0_ld16(in_p + srcR) == prefix);
                uint32_t hits =
                    ((uint32_t)(srcL < pos) & eqL) | (((uint32_t)(srcR < pos) & eqR) << 1);
                if (hits & 1u)
                    mlL = sa_probe_side(f, pos, srcL, 2, minm, maxl, best_len, out, nout, NULL);
                if (hits & 2u)
                    mlR = sa_probe_side(f, pos, srcR, 2, minm, maxl, best_len, out, nout, NULL);
                if (!eqL)
                    left_on = 0;
                if (!eqR)
                    right_on = 0;
            } else {
                if (left_on && r - d >= 0) {
                    uint32_t srcL = f->sa[r - d];
                    uint32_t eqL = (srcL + 1u < full_n) && (lz0_ld16(in_p + srcL) == prefix);
                    if (eqL && srcL < pos)
                        mlL = sa_probe_side(f, pos, srcL, 2, minm, maxl, best_len, out, nout, NULL);
                    if (!eqL)
                        left_on = 0;
                } else {
                    left_on = 0;
                }
                if (right_on && r + d < ns) {
                    uint32_t srcR = f->sa[r + d];
                    uint32_t eqR = (srcR + 1u < full_n) && (lz0_ld16(in_p + srcR) == prefix);
                    if (eqR && srcR < pos)
                        mlR = sa_probe_side(f, pos, srcR, 2, minm, maxl, best_len, out, nout, NULL);
                    if (!eqR)
                        right_on = 0;
                } else {
                    right_on = 0;
                }
            }
            if (mlL == 2)
                left_l2 = 1;
            if (mlR == 2)
                right_l2 = 1;
            if ((mlL >= 0 || mlR >= 0)) {
                int max_c = f->max_candidates > 64 ? 64 : f->max_candidates;
                if (*nout == max_c) {
                    int w = f->kc_worst;
                    if (w < 0) {
                        w = max_c <= LZ0_KC_SCALAR_MAX
                                ? lz0_kc_worst_c(f->kc_score, out, max_c)
                                : lz0_simd_kc_worst(f->kc_score, out, max_c);
                        f->kc_worst = w;
                    }
                    int ws = f->kc_score[w];
                    int bl = *best_len;
                    if (mlL >= 0 && mlL <= bl && sa_max_score(mlL) <= ws)
                        left_on = 0;
                    if (mlR >= 0 && mlR <= bl && sa_max_score(mlR) <= ws)
                        right_on = 0;
                }
            }
            if (!left_on && !right_on)
                break;
        } else if (!with_cen && !use_lcp && r - d >= 0 && r + d < ns) {
            sa_probe_pair(f, pos, r - d, r + d, prefix, minm, maxl, best_len, out, nout);
        } else {
            if (r - d >= 0)
                sa_probe_one(f, pos, r - d, r - d + 1, &accL, use_lcp, minm, maxl, best_len, out,
                             nout, cen, with_cen);
            if (r + d < ns)
                sa_probe_one(f, pos, r + d, r + d, &accR, use_lcp, minm, maxl, best_len, out, nout,
                             cen, with_cen);
        }
        if (adapt && (d == 4 || d == 8)) {
            int adapt_th = (adapt == 2) ? 12 : (adapt >= 3) ? adapt : 16;
            if (*best_len >= adapt_th) {
                stop_at = d;
                break;
            }
#if LZ0_SA_PF_K > 0
            if (with_pf) {
                /* no early stop: widen the run-ahead to the next checkpoint
                 * and catch up on the distances skipped meanwhile */
                int lim = (d == 4 && unit_d > 8) ? 8 : unit_d;
                for (int k = pf_lim + 1; k <= d + LZ0_SA_PF_K && k <= lim; k++)
                    sa_pf_payload(sa, in, hot, r, ns, k);
                pf_lim = lim;
            }
#endif
        }
        d = sa_next_d(d, ms);
    }
    if (with_cen) {
        if (stop_at == 4)
            cen->n_sa_stop4++;
        else if (stop_at == 8)
            cen->n_sa_stop8++;
        else
            cen->n_sa_stop16++;
    }
}

static void sa_probe_neighbors(lz0_finder *f, uint32_t pos, int minm, int maxl,
                               int *best_len, lz0_match *out, int *nout,
                               lz0_sdp_census *cen) {
    if (f->opts.sa_win <= 0 || !f->sa || !f->rank)
        return;
    if (cen)
        sa_probe_core(f, pos, minm, maxl, best_len, out, nout, cen, 1, 0);
    else if (LZ0_SA_PF_K > 0 && f->n >= LZ0_SA_PF_MIN_INPUT)
        sa_probe_core(f, pos, minm, maxl, best_len, out, nout, NULL, 0, 1);
    else
        sa_probe_core(f, pos, minm, maxl, best_len, out, nout, NULL, 0, 0);
}

void lz0_sa_probe_neighbors_timed(lz0_finder *f, uint32_t pos, int minm, int maxl,
                                     int *best_len, lz0_match *out, int *nout,
                                     lz0_sdp_census *cen) {
    double t0 = 0;
    if (cen)
        t0 = sa_now_ms();
    sa_probe_neighbors(f, pos, minm, maxl, best_len, out, nout, cen);
    if (cen)
        cen->ms_sa_probe += sa_now_ms() - t0;
}
