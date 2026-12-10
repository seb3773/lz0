#include "lz0_find_common.h"

static inline uint32_t hash3_s(const unsigned char *p, int shift) {
    return ((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16)) * 2654435761u >> shift;
}

static inline uint32_t hash2_s(const unsigned char *p, int shift) {
    return ((uint32_t)p[0] | ((uint32_t)p[1] << 8)) * 2654435761u >> shift;
}

static inline uint32_t hash4_s(const unsigned char *p, int shift) {
    return ((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
            ((uint32_t)p[3] << 24)) * 2654435761u >> shift;
}

static const int lz0_jmp_strides[4] = {4, 32, 256, 2048};

/* Out-of-line entry point for other translation units; the finder itself
 * calls the inline lz0_simd_matchlen() (8-byte scalar probe, then the
 * active vector tier). */
int lz0_matchlen(const unsigned char *a, const unsigned char *b, int max) {
    return lz0_simd_matchlen(a, b, max);
}

int lz0_force_chain_walk = 0;
int lz0_chain_prune = 0;
int lz0_chain_noskip = 0;
int lz0_skip_thresh = 0;
int lz0_skip_stride = 0;

/* Inputs shorter than this never build the hash-chain skip list (see
 * skip_activate()); larger ones build it on demand. */
#ifndef LZ0_SKIP_MIN_INPUT
#define LZ0_SKIP_MIN_INPUT 4096u
#endif
int lz0_hash4_probe = 0;
int lz0_deep_probe = 0;
int lz0_sa_win = 0;
int lz0_sa_lcp = 0;
int lz0_sa_sample = 1;
int lz0_sa_hybrid = 0;
int lz0_sa_thresh = 0;
int lz0_sa_adapt = 0;
int lz0_sa_multiscale = 0;
int lz0_sa_csort_v2 = 1;
int lz0_sa_csort_smode = 1;
int lz0_sa_pf_look = 16;
int lz0_sa_count_mode = 1;
int lz0_sa_algo = 1;
double lz0_sa_build_ms = 0;

void lz0_opts_from_globals(const lz0_config *cfg, lz0_config *out) {
    if (cfg)
        *out = *cfg;
    else {
        memset(out, 0, sizeof(*out));
        out->min_match = 2;
        out->max_chain = 8;
        out->max_candidates = 16;
        out->score_k = 8;
        out->max_states = 2;
    }
    if (out->isolated)
        return;
    out->offset_lsb_bits = lz0_offset_lsb_bits;
    out->len_code = lz0_len_code;
    out->chain_prune = lz0_chain_prune;
    out->chain_noskip = lz0_chain_noskip;
    out->skip_thresh = lz0_skip_thresh;
    out->skip_stride = lz0_skip_stride;
    out->hash4_probe = lz0_hash4_probe;
    out->deep_probe = lz0_deep_probe;
    out->sa_win = lz0_sa_win;
    out->sa_lcp = lz0_sa_lcp;
    out->sa_sample = lz0_sa_sample;
    out->sa_hybrid = lz0_sa_hybrid;
    out->sa_thresh = lz0_sa_thresh;
    out->sa_adapt = lz0_sa_adapt;
    out->sa_multiscale = lz0_sa_multiscale;
    out->sa_csort_v2 = lz0_sa_csort_v2;
    out->sa_csort_smode = lz0_sa_csort_smode;
    out->sa_pf_look = lz0_sa_pf_look;
    out->sa_count_mode = lz0_sa_count_mode;
    out->sa_algo = lz0_sa_algo;
    out->sdp_fine_matches = lz0_sdp_fine_matches;
    out->len2_max_off = lz0_len2_max_off;
    out->rle_tail = lz0_rle_tail;
    out->ultra_states = lz0_ultra_states;
    out->ultra_budget = lz0_ultra_budget;
    out->ultra_margin = lz0_ultra_margin;
    out->ultra_fine = lz0_ultra_fine;
    out->ultra_inject = lz0_ultra_inject;
    out->legacy_single_window_scan = lz0_legacy_single_window_scan;
}

static int cheap_ml_a(const unsigned char *in, uint32_t cur, uint32_t pos, int maxl) {
    if (maxl >= 2 && in[cur + 1] != in[pos + 1])
        return 1;
    if (maxl >= 3 && in[cur + 2] != in[pos + 2])
        return 2;
    if (maxl <= 3)
        return maxl;
    if (in[cur + 3] != in[pos + 3])
        return 3;
    return -1;
}

static inline void lz0_finder_sync_win(lz0_finder *f, uint32_t pos) {
    if (!f->wins || f->n_wins == 0)
        return;
    uint32_t w = pos >> LZ0_WIN_SHIFT;
    if (w >= f->n_wins)
        w = f->n_wins - 1u;
    if (w == f->cur_win)
        return;
    f->cur_win = w;
    lz0_detect_apply_win_info(f, &f->wins[w]);
}

static int alloc_bt_slice(lz0_finder *f, uint32_t bt_base, uint32_t end_n) {
    if (f->opts.bt_depth <= 0 || end_n <= bt_base)
        return 0;
    uint32_t span = end_n - bt_base;
    f->bt_depth = f->opts.bt_depth;
    int bhb = 11;
    int max_bhb = (span < 262144u) ? 16 : 21;
    while (bhb < max_bhb && (1u << bhb) < span)
        bhb++;
    f->bt_hbits = bhb;
    int bh2b = 11;
    while (bh2b < 16 && (1u << bh2b) < span)
        bh2b++;
    f->bt_h2bits = bh2b;
    f->bt_son = (uint32_t *)malloc((size_t)span * 2u * sizeof(uint32_t));
    f->bt_head = (uint32_t *)malloc(((size_t)1 << bhb) * sizeof(uint32_t));
    f->bt_head2 = (uint32_t *)malloc(((size_t)1 << bh2b) * sizeof(uint32_t));
    if (!f->bt_son || !f->bt_head || !f->bt_head2)
        return -1;
    memset(f->bt_head, 0xff, ((size_t)1 << bhb) * sizeof(uint32_t));
    memset(f->bt_head2, 0xff, ((size_t)1 << bh2b) * sizeof(uint32_t));
    f->bt_base = bt_base;
    f->bt_next = bt_base;
    return 0;
}

static int lz0_finder_init_core(lz0_finder *f, const unsigned char *in, uint32_t n,
                                const lz0_config *cfg, const lz0_buf_profile *ext_prof,
                                int alloc_bt) {
    memset(f, 0, sizeof(*f));
    lz0_simd_init();
    lz0_opts_from_globals(cfg, &f->opts);
    if (!f->opts.isolated)
        f->census = lz0_sdp_census_out;
    f->in = in;
    f->n = n;
    f->in_n = n;
    f->min_match = f->opts.min_match < 2 ? 2 : f->opts.min_match;
    f->max_chain = f->opts.max_chain < 1 ? 1 : f->opts.max_chain;
    f->max_candidates = f->opts.max_candidates < 1 ? 1 : f->opts.max_candidates;
    f->score_k = f->opts.score_k > 0 ? f->opts.score_k : 8;
    f->max_states = f->opts.max_states > 0 ? f->opts.max_states : 2;
    f->jump_levels = f->opts.jump_levels;
    if (f->jump_levels < 0)
        f->jump_levels = 0;
    if (f->jump_levels > LZ0_JUMP_LEVELS)
        f->jump_levels = LZ0_JUMP_LEVELS;
    if (n < LZ0_SKIP_MIN_INPUT)
        f->jump_levels = 0;
    f->jmp_slots = 0;
    if (f->jump_levels > 0) {
        int max_s = (n < 262144u) ? 3 : 4;
        f->jmp_slots = f->jump_levels < max_s ? f->jump_levels : max_s;
    }
    f->jmp_walked = 0;
    f->last_insert = 0;
    f->prev = NULL;
    f->head = NULL;
    f->jmp = NULL;
    f->head3 = NULL;
    f->head4 = NULL;
    f->sa = NULL;
    f->rank = NULL;
    f->lcp = NULL;
    f->sa_n = 0;
    f->sa_win = f->opts.sa_win;
    f->sa_sample = f->opts.sa_sample > 0 ? f->opts.sa_sample : 1;
    f->sa_build_ms = 0;
    if (!f->opts.isolated)
        lz0_sa_build_ms = 0;
    int need_hash = (f->opts.sa_hybrid != 0) || (f->opts.sa_win <= 0);
    int need_sa = (f->opts.sa_win > 0);
    uint32_t pre_nw = 0;
    lz0_win_info *pre_wins = NULL;
    if (n > LZ0_WIN_SIZE && !f->opts.legacy_single_window_scan) {
        pre_nw = (n + LZ0_WIN_SIZE - 1u) >> LZ0_WIN_SHIFT;
        pre_wins = (lz0_win_info *)calloc((size_t)pre_nw, sizeof(lz0_win_info));
        if (pre_wins) {
            f->wins = pre_wins;
            f->n_wins = pre_nw;
            uint32_t hi_cnt = 0;
            for (uint32_t w = 0; w < pre_nw; w++) {
                uint32_t off = w << LZ0_WIN_SHIFT;
                uint32_t wlen = n - off;
                if (wlen > LZ0_WIN_SIZE)
                    wlen = LZ0_WIN_SIZE;
                uint8_t hi = (wlen >= 1024u)
                                 ? (uint8_t)lz0_detect_high_entropy(in + off, wlen)
                                 : (w > 0 ? pre_wins[w - 1u].is_high_entropy : 0);
                pre_wins[w].is_high_entropy = hi;
                if (hi)
                    hi_cnt++;
            }
            /* When BT is active and >= 55% of 16 KiB windows are high-entropy
             * (e.g. mixed PDF/PNG/DOCX/FLAC containers), skip building SA-IS. */
            if (need_sa && f->opts.bt_depth > 0 && pre_nw >= 4u &&
                hi_cnt * 100u >= pre_nw * 55u) {
                need_sa = 0;
            }
        }
    }
    int hb = LZ0_HASH_BITS;
    if (f->opts.sa_win >= 16) {
        hb = 11;
        uint32_t hlim = n + (n >> 1);
        while (hb < LZ0_HASH_BITS && (1u << (hb + 1)) <= hlim)
            hb++;
    }
    f->hash_bits = hb;
    f->hash_shift = 32 - hb;
    size_t hsz = (size_t)1u << hb;
    if (need_hash) {
        f->prev = (uint32_t *)malloc((size_t)n * sizeof(uint32_t));
        f->head = (uint32_t *)malloc(hsz * sizeof(uint32_t));
        if (f->opts.hash4_probe != 0) {
            f->head4 = (uint32_t *)malloc(hsz * sizeof(uint32_t));
            if (!f->head4) {
                lz0_finder_free(f);
                return -1;
            }
            memset(f->head4, 0xff, hsz * sizeof(uint32_t));
        }
        if (f->opts.chain_prune == 4) {
            f->head3 = (uint32_t *)malloc(hsz * sizeof(uint32_t));
            if (!f->head3) {
                lz0_finder_free(f);
                return -1;
            }
            memset(f->head3, 0xff, hsz * sizeof(uint32_t));
        }
        /* The skip list (jmp) is not allocated here: chain_skip() builds it
         * on demand, see skip_activate(). */
        if (!f->prev || !f->head) {
            lz0_finder_free(f);
            return -1;
        }
        memset(f->head, 0xff, hsz * sizeof(uint32_t));
    }
    if (need_sa) {
        double t0 = sa_now_ms();
        if (lz0_sa_build_full(f) != 0) {
            lz0_finder_free(f);
            return -1;
        }
        if (f->opts.sa_lcp && f->sa_sample <= 1) {
            if (lz0_sa_build_lcp(f) != 0) {
                lz0_finder_free(f);
                return -1;
            }
        }
        if (f->sa_sample > 1) {
            if (lz0_sa_build_sample(f, f->sa_sample) != 0) {
                lz0_finder_free(f);
                return -1;
            }
        }
        f->sa_build_ms = sa_now_ms() - t0;
        if (!f->opts.isolated) {
            lz0_sa_build_ms = f->sa_build_ms;
            if (f->census)
                ((lz0_sdp_census *)f->census)->ms_sa_build = f->sa_build_ms;
        }
    }
    if (alloc_bt && alloc_bt_slice(f, 0u, n) < 0) {
        lz0_finder_free(f);
        return -1;
    }
    f->cur_win = UINT32_MAX;
    f->num_strides = 0;
    f->bpp = 0;
    f->is_stereo_16 = 0;
    f->is_high_entropy = 0;
    f->num_diag = 0;

    lz0_buf_profile prof;
    if (ext_prof)
        prof = *ext_prof;
    else
        lz0_detect_profile(in, n, &prof);
    f->data_family = (uint8_t)prof.family;
    lz0_detect_analyze_windows(f, &prof, pre_wins, pre_nw);
    return 0;
}

int lz0_finder_init_prof(lz0_finder *f, const unsigned char *in, uint32_t n,
                         const lz0_config *cfg, const lz0_buf_profile *ext_prof) {
    return lz0_finder_init_core(f, in, n, cfg, ext_prof, 1);
}

int lz0_finder_init_sa_master(lz0_finder *f, const unsigned char *in, uint32_t n,
                              const lz0_config *cfg) {
    return lz0_finder_init_core(f, in, n, cfg, NULL, 0);
}

int lz0_finder_init_worker(lz0_finder *f, const lz0_finder *master, uint32_t start,
                           uint32_t end, uint32_t bt_warmup) {
    memset(f, 0, sizeof(*f));
    f->opts = master->opts;
    f->in = master->in;
    f->n = end;
    f->in_n = master->n;
    f->parse_start = start;
    f->min_match = master->min_match;
    f->max_chain = master->max_chain;
    f->max_candidates = master->max_candidates;
    f->score_k = master->score_k;
    f->max_states = master->max_states;
    f->sa = master->sa;
    f->rank = master->rank;
    f->lcp = master->lcp;
    f->sa_n = master->sa_n;
    f->sa_win = master->sa_win;
    f->sa_sample = master->sa_sample;
    f->borrowed_sa = 1;
    f->wins = master->wins;
    f->n_wins = master->n_wins;
    f->borrowed_wins = 1;
    f->data_family = master->data_family;
    f->cur_win = UINT32_MAX;
    if (f->wins && f->n_wins > 0) {
        lz0_finder_sync_win(f, start < end ? start : 0u);
    } else {
        f->is_high_entropy = master->is_high_entropy;
        f->is_stereo_16 = master->is_stereo_16;
        f->local_tab = master->local_tab;
        f->bpp = master->bpp;
        f->num_strides = master->num_strides;
        for (int i = 0; i < master->num_strides; i++)
            f->strides[i] = master->strides[i];
        f->num_diag = master->num_diag;
        for (int i = 0; i < master->num_diag; i++)
            f->diag_offsets[i] = master->diag_offsets[i];
    }
    uint32_t bbase = (start > bt_warmup) ? (start - bt_warmup) : 0u;
    if (alloc_bt_slice(f, bbase, end) < 0) {
        lz0_finder_free(f);
        return -1;
    }
    return 0;
}

int lz0_finder_init(lz0_finder *f, const unsigned char *in, uint32_t n,
                    const lz0_config *cfg) {
    return lz0_finder_init_core(f, in, n, cfg, NULL, 1);
}

void lz0_finder_free(lz0_finder *f) {
    if (!f->borrowed_wins)
        free(f->wins);
    f->wins = NULL;
    f->n_wins = 0;
    f->cur_win = UINT32_MAX;
    free(f->bt_son);
    free(f->bt_head);
    free(f->bt_head2);
    f->bt_son = NULL;
    f->bt_head = NULL;
    f->bt_head2 = NULL;
    free(f->prev);
    free(f->head);
    free(f->head3);
    free(f->head4);
    free(f->jmp);
    if (!f->borrowed_sa) {
        free(f->sa);
        free(f->rank);
        free(f->lcp);
    }
    f->prev = NULL;
    f->head = NULL;
    f->head3 = NULL;
    f->head4 = NULL;
    f->jmp = NULL;
    f->sa = NULL;
    f->rank = NULL;
    f->lcp = NULL;
}


static inline uint32_t hash_at(lz0_finder *f, uint32_t i) {
    int sh = f->hash_shift;
    if ((f->opts.chain_prune == 3 || f->opts.chain_prune == 4) && i + 3 < f->n)
        return hash4_s(f->in + i, sh);
    if (i + 2 < f->n)
        return hash3_s(f->in + i, sh);
    if (i + 1 < f->n)
        return hash2_s(f->in + i, sh);
    return 0;
}

static inline void jmp_fill_row(lz0_finder *f, uint32_t *jmp, int L, uint32_t i, uint32_t p) {
    uint32_t *row = jmp + (size_t)i * (size_t)L;
    uint32_t c = p;
    for (int t = 1; t < 4 && c != LZ0_CHAIN_NIL; t++)
        c = f->prev[c];
    row[0] = c;
    for (int k = 1; k < L; k++) {
        if (c == LZ0_CHAIN_NIL) {
            for (; k < L; k++)
                row[k] = LZ0_CHAIN_NIL;
            return;
        }
        int km1 = k - 1;
        for (int t = 1; t < 8 && c != LZ0_CHAIN_NIL; t++)
            c = jmp[(size_t)c * (size_t)L + (size_t)km1];
        row[k] = c;
    }
}

void lz0_finder_insert_upto(lz0_finder *f, uint32_t pos) {
    if (f->bt_son) {
        while (f->bt_next < pos)
            lz0_bt_update(f, f->bt_next++, NULL, 0);
    }
    if (!f->head || !f->prev)
        return;
    uint32_t i = f->last_insert;
    uint32_t n = f->n;
    if (pos > n)
        pos = n;
    int sh = f->hash_shift;
    for (; i < pos && i + 1 < n; i++) {
        uint32_t h = hash_at(f, i);
        uint32_t p = f->head[h];
        f->prev[i] = p;
        f->head[h] = i;
        if (f->head3 && i + 2 < n)
            f->head3[hash3_s(f->in + i, sh)] = i;
        if (f->head4 && i + 3 < n)
            f->head4[hash4_s(f->in + i, sh)] = i;
        if (f->jmp && f->jmp_slots > 0)
            jmp_fill_row(f, f->jmp, f->jmp_slots, i, p);
    }
    f->last_insert = i;
}

/*
 * Adaptive compact skip table: stores 3..4 stride levels {4, 32, 256, 2048}
 * (12..16 B/byte instead of 48 B/byte), skipping up to 2048 prev[] links
 * per step on demand when long hash-chain walks happen. Exact bit-for-bit.
 */
static void skip_activate(lz0_finder *f) {
    int L = f->jmp_slots;
    if (L <= 0) {
        f->jump_levels = 0;
        return;
    }
    uint32_t *jmp = (uint32_t *)malloc((size_t)f->n * (size_t)L * sizeof(uint32_t));
    if (!jmp) {
        f->jump_levels = 0;
        f->jmp_slots = 0;
        return;
    }
    for (uint32_t i = 0; i < f->last_insert; i++)
        jmp_fill_row(f, jmp, L, i, f->prev[i]);
    f->jmp = jmp;
}

static uint32_t chain_skip(lz0_finder *f, uint32_t cur, int steps, int *taken) {
    int t = 0;
    int L = f->jmp ? f->jmp_slots : 0;
    if (L <= 0 || steps < 4) {
        while (t < steps && cur != LZ0_CHAIN_NIL) {
            cur = f->prev[cur];
            t++;
        }
        *taken = t;
        if (steps >= 2 && f->jmp_slots > 0 && !f->jmp) {
            f->jmp_walked += (uint64_t)t;
            uint64_t mult = (f->sa_win >= 128) ? 8u : 2u;
            if (f->jmp_walked > (uint64_t)f->jmp_slots * (f->last_insert + 4096u) * mult)
                skip_activate(f);
        }
        return cur;
    }
    const uint32_t *jmp = f->jmp;
    for (int k = L - 1; k >= 0 && cur != LZ0_CHAIN_NIL; k--) {
        int st = lz0_jmp_strides[k];
        while (steps - t >= st && cur != LZ0_CHAIN_NIL) {
            uint32_t nx = jmp[(size_t)cur * (size_t)L + (size_t)k];
            if (nx == LZ0_CHAIN_NIL)
                break;
            cur = nx;
            t += st;
        }
    }
    while (t < steps && cur != LZ0_CHAIN_NIL) {
        cur = f->prev[cur];
        t++;
    }
    *taken = t;
    return cur;
}

int lz0_len2_max_off = 32;
int lz0_rle_tail = 0;

int lz0_is_len2_allowed(const lz0_finder *f, uint32_t off) {
    if (f && f->is_high_entropy && off > 32u)
        return 0;
    int max_off = f ? f->opts.len2_max_off : lz0_len2_max_off;
    if (max_off <= 0)
        return 1;
    if (off <= (uint32_t)max_off)
        return 1;
    if (f) {
        if (!f->is_high_entropy && f->bpp == 0 && off <= 256)
            return 1;
        if (f->num_strides > 0) {
            for (int i = 0; i < f->num_strides; i++) {
                uint32_t s = f->strides[i];
                /* off is one of s, 2s, ..., 8s; the range test runs first so
                 * the division is only reached for plausible offsets */
                if (s > 0 && off >= s && (uint64_t)off <= (uint64_t)s * 8u && off % s == 0)
                    return 1;
            }
        }
    }
    return 0;
}

static LZ0_NOINLINE int keep_candidate_cold(lz0_finder *f, lz0_match *out, int max_c, lz0_match m,
                                            int m_score, int worst, uint32_t bh, uint64_t bbit,
                                            uint64_t bval) {
    /* On saturated strided non-raster blocks (e.g. fixed-width tables), drop
     * redundant candidates already strictly Pareto-dominated by >= 2 entries. */
    if (max_c >= 32 && f->local_tab) {
        int dom = 0;
        for (int j = 0; j < max_c; j++) {
            if (out[j].offset <= m.offset && out[j].length >= m.length && ++dom >= 2)
                return 0;
        }
    }
    out[worst] = m;
    f->kc_off[worst] = m.offset;
    f->kc_score[worst] = m_score;
    f->kc_bloom[bh >> 6] = bval | bbit;
    f->kc_worst = -1;
    return 1;
}

LZ0_NOINLINE int lz0_keep_candidate_slow(lz0_finder *f, lz0_match *out, int *n, int max_c,
                                            lz0_match m, int m_score, int worst) {
    int cnt = *n;
    uint32_t bh = (m.offset * 2654435761u) >> 24;
    uint64_t bbit = 1ull << (bh & 63u);
    uint64_t bval = f->kc_bloom[bh >> 6];
    int i = -1;
    if (bval & bbit) {
        if (cnt <= LZ0_KC_SCALAR_MAX) {
            /* short lists (fast levels): an inline scan beats a kernel call.
             * Branch-free over the whole fixed-size window (no data-dependent
             * exit), masked to the live entries: same first match index as an
             * early-exit loop. Slots >= cnt hold stale but initialised offsets
             * (the finder is zeroed at init). */
            uint32_t eq = 0;
            for (int j = 0; j < LZ0_KC_SCALAR_MAX; j++)
                eq |= (uint32_t)(f->kc_off[j] == m.offset) << j;
            eq &= (uint32_t)((1ull << cnt) - 1u);
            i = eq ? lz0_kc_ctz32(eq) : -1;
        } else {
            i = lz0_simd_find_u32(f->kc_off, cnt, m.offset);
        }
    }
    if (i >= 0) {
        if (m.length > out[i].length) {
            out[i].length = m.length;
            f->kc_score[i] = (m_score >= 0) ? m_score : match_score(out[i]);
            f->kc_worst = -1;
        }
        return 1;
    }
    if (cnt < max_c) {
        out[cnt] = m;
        f->kc_off[cnt] = m.offset;
        f->kc_score[cnt] = (m_score >= 0) ? m_score : match_score(m);
        f->kc_bloom[bh >> 6] = bval | bbit;
        f->kc_worst = -1;
        *n = cnt + 1;
        return 1;
    }
    return keep_candidate_cold(f, out, max_c, m, m_score, worst, bh, bbit, bval);
}


void lz0_sa_note_period(lz0_finder *f, uint32_t pos, uint32_t src, int ml) {
    if (f->census || ml < 64 || src >= pos)
        return;
    uint32_t p = pos - src;
    const unsigned char *in = f->in;
    uint32_t n = f->n;
    if (p == 0 || p > 4096 || p >= n)
        return;
    uint32_t end = pos + (uint32_t)ml;
    if (end > n)
        end = n;
    if (f->per_p && pos < f->per_end && !(end >= f->per_end && p < f->per_p))
        return;
    if (end < n && in[end] == in[end - p])
        return;
    uint32_t base = src;
    while (base > 0 && in[base - 1] == in[base - 1 + p])
        base--;
    f->per_p = p;
    f->per_lo = base;
    f->per_end = end;
}

int lz0_find_last_len(lz0_finder *f, uint32_t pos, uint32_t last_offset) {
    lz0_sdp_census *cen = (lz0_sdp_census *)f->census;
    if (cen)
        cen->n_last_len++;
    if (pos >= f->n)
        return 0;
    lz0_finder_sync_win(f, pos);
    int max_left = (int)(f->n - pos);
    if (max_left < 1)
        return 0;
    if (last_offset >= 1 && last_offset <= pos) {
        if (pos >= f->rle_start && pos < f->rle_end && last_offset <= pos - f->rle_start) {
            int ml = (int)(f->rle_end - pos);
            if (ml > max_left)
                ml = max_left;
            census_ml(cen, ml);
            return ml;
        }
        if (f->in[pos] != f->in[pos - last_offset])
            return 0;
        int ml = lz0_simd_matchlen(f->in + pos, f->in + pos - last_offset, max_left);
        census_ml(cen, ml);
        return ml;
    }
    return 0;
}

/*
 * Fixed-offset and hash-chain probing (power-of-two, binary-aligned, stride,
 * MRU, hash-chain walk, deep and hash4 probes).
 *
 * Exactness contract: the candidate list, best_len and every census counter
 * are those of the straightforward per-source loop
 *
 *     if (in[src] == in[pos] && probe byte matches) { ml = matchlen; keep }
 *
 * run over the same sources in the same order (bit-exact streams, v0.4.0).
 * The transformations used:
 *
 *  - Early-reject prefix test on a 16-bit word (bytes 0 and 1) instead of
 *    byte 0 alone. min_match is >= 2 (lz0_finder_init clamps it), so a source
 *    whose first two bytes differ has ml < 2 <= minm: the baseline computes
 *    its matchlen and drops it without touching best_len or the list. The
 *    census path (with_cen) keeps the byte-0-only test so that the matchlen
 *    counters it reports are unchanged.
 *  - Batching: for fixed offset lists (power-of-two, binary, stride, MRU) the
 *    source list never depends on probe results, so all prefix tests run
 *    first, branch-free (independent loads, no mispredicts), into a hit mask.
 *    Hits then take the order-dependent part (probe byte from the current
 *    best_len, matchlen, keep_candidate) in increasing list order, which is
 *    the baseline order.
 *  - Chain-walk run-ahead: the next prev[] link is loaded, and the payload it
 *    points to prefetched, before the data-dependent checks of the current
 *    node; the chain head slot of pos + 1 is prefetched for the next call.
 *  - Deep probe from checkpoints: the deep probe needs the nodes 31..255
 *    links behind the head, which the chain walk has (mostly) just crossed.
 *    The walk records, per deep target, its last node at or before that
 *    link depth; the deep probe resumes from there (skip list if present)
 *    instead of re-walking up to 255 dependent links from the head.
 */
/* lz0_ld16() mask of the early-reject prefix test (see above). */
static inline uint32_t lz0_prefix_mask(const int with_cen) {
    if (!with_cen)
        return 0xffffu;
    const unsigned char b0[2] = {0xff, 0x00};
    uint16_t m;
    memcpy(&m, b0, sizeof(m));
    return m;
}

static inline int lz0_ctz64(uint64_t v) {
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_ctzll(v);
#else
    int k = 0;
    while (!(v & 1u)) {
        v >>= 1;
        k++;
    }
    return k;
#endif
}

/* Number of powers of two <= pos (0 for pos == 0). */
static inline int lz0_pow2_count(uint32_t pos) {
#if defined(__GNUC__) || defined(__clang__)
    return pos ? 32 - __builtin_clz(pos) : 0;
#else
    int k = 0;
    while (pos) {
        pos >>= 1;
        k++;
    }
    return k;
#endif
}

/* Order-dependent tail of one probe, for a source that passed the prefix
 * test: probe byte at the current best_len, matchlen, keep. Returns ml, or
 * -1 when the probe byte rejected the source. */
static LZ0_ALWAYS_INLINE int probe_tail(lz0_finder *f, const unsigned char *in, uint32_t pos,
                                        uint32_t src, uint32_t off, int minm, int maxl,
                                        int *best_len, lz0_match *out, int *nout,
                                        lz0_sdp_census *cen) {
    int probe = *best_len > 0 ? *best_len : (minm - 1);
    if (probe > 0 && probe < maxl && in[src + probe] != in[pos + probe])
        return -1;
    int per = lz0_per_ml(f, pos, src, maxl);
    int ml;
    if (per >= 0)
        ml = per;
    else {
        ml = lz0_simd_matchlen(in + pos, in + src, maxl);
        if (ml >= 64)
            lz0_sa_note_period(f, pos, src, ml);
    }
    census_ml(cen, ml);
    if (ml >= minm) {
        lz0_match m;
        m.offset = off;
        m.length = (uint32_t)ml;
        if (ml > *best_len)
            *best_len = ml;
        /* keep_candidate() starts with this test and returns at once when it
         * fails (nothing touched): skip the call for those candidates */
        if (is_valid_candidate(f, m.length, m.offset))
            keep_candidate(f, out, nout, f->max_candidates, m);
    }
    return ml;
}

/* Stride multiplier schedules: 1..L step 1, then doubling up to 1024. */
#define LZ0_STRIDE_NM8 15
#define LZ0_STRIDE_NM32 37
static const uint16_t lz0_stride_mul8[LZ0_STRIDE_NM8] = {
    1, 2, 3, 4, 5, 6, 7, 8, 16, 32, 64, 128, 256, 512, 1024
};
static const uint16_t lz0_stride_mul32[LZ0_STRIDE_NM32] = {
    1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
    17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32,
    64, 128, 256, 512, 1024
};

static const uint16_t lz0_bin_offsets[40] = {
    4, 8, 12, 16, 20, 24, 28, 32, 36, 40, 44, 48, 52, 56, 60, 64,
    72, 80, 88, 96, 104, 112, 120, 128, 136, 144, 152, 160, 168, 176,
    184, 192, 200, 208, 216, 224, 232, 240, 248, 256
};

/* Node `steps` prev[] links behind cur (NIL when the chain is shorter):
 * the plain walk  while (steps-- && cur != NIL) cur = prev[cur];  computed
 * with the skip list when it exists. Read-only: unlike chain_skip() it
 * never feeds the skip-list build heuristic, so callers that did not walk
 * in the baseline do not change when the table gets built. */
static uint32_t chain_node_at(const lz0_finder *f, uint32_t cur, int steps) {
    const uint32_t *jmp = f->jmp;
    if (!jmp || steps < 4) {
        while (steps > 0 && cur != LZ0_CHAIN_NIL) {
            cur = f->prev[cur];
            steps--;
        }
        return cur;
    }
    const int L = f->jmp_slots;
    for (int k = L - 1; k >= 0 && cur != LZ0_CHAIN_NIL; k--) {
        int st = lz0_jmp_strides[k];
        while (steps >= st && cur != LZ0_CHAIN_NIL) {
            uint32_t nx = jmp[(size_t)cur * (size_t)L + (size_t)k];
            if (nx == LZ0_CHAIN_NIL)
                break;
            cur = nx;
            steps -= st;
        }
    }
    while (steps > 0 && cur != LZ0_CHAIN_NIL) {
        cur = f->prev[cur];
        steps--;
    }
    return cur;
}

/* Deep-probe depths (lz0_deep_probe = 1..4): the node at depth d is the
 * one d - 1 links behind the chain head. */
static const int lz0_deep_d1[] = {64};
static const int lz0_deep_d2[] = {64, 128};
static const int lz0_deep_d3[] = {32, 64, 128};
static const int lz0_deep_d4[] = {32, 64, 128, 256};

static inline int deep_depths(const lz0_config *opts, const int **ds) {
    switch (opts->deep_probe) {
    case 1: *ds = lz0_deep_d1; return 1;
    case 2: *ds = lz0_deep_d2; return 2;
    case 3: *ds = lz0_deep_d3; return 3;
    case 4: *ds = lz0_deep_d4; return 4;
    default: *ds = NULL; return 0;
    }
}

/* Deep-probe checkpoints recorded by the hash-chain walk: for each deep
 * target t[i] (links behind the head), node[i] is the walk's last node at
 * link depth links[i] <= t[i]. The deep probe then resumes from there
 * instead of re-walking the chain from the head. */
typedef struct {
    int nd, dt;
    int t[4];
    int links[4];
    uint32_t node[4];
} deep_track;

static LZ0_ALWAYS_INLINE void deep_track_at(deep_track *d, uint32_t cur, int links) {
    while (d->dt < d->nd && links > d->t[d->dt]) {
        d->dt++;
        if (d->dt < d->nd) {
            d->node[d->dt] = d->node[d->dt - 1];
            d->links[d->dt] = d->links[d->dt - 1];
        }
    }
    if (d->dt < d->nd) {
        d->node[d->dt] = cur;
        d->links[d->dt] = links;
    }
}

/* with_cen is a compile-time constant at both call sites (see
 * lz0_find_matches): the census-free path carries no census code. */
static LZ0_ALWAYS_INLINE void hash_probe_core(lz0_finder *f, uint32_t pos, int minm, int maxl,
                                              int *best_len_io, lz0_match *out, int *nout_io,
                                              lz0_sdp_census *cen, const int with_cen) {
    const unsigned char *in = f->in;
    const uint32_t n = f->n;
    int best_len = *best_len_io;
    int nout = *nout_io;
    lz0_sdp_census *cc = with_cen ? cen : NULL;
    const uint32_t pm = lz0_prefix_mask(with_cen);
    /* pos + minm <= n and minm >= 2: both prefix bytes of pos are in range,
     * and so are those of every source src < pos */
    const uint32_t w0 = lz0_ld16(in + pos) & pm;

    /* Deep-probe targets, tracked by the chain walk (census-free path; the
     * census path runs the deep probe's own walk so its counters stay). */
    deep_track dtk;
    const int *ds = NULL;
    int nd = f->head ? deep_depths(&f->opts, &ds) : 0;
    const int track = !with_cen && nd > 0;
    uint32_t chain_head = LZ0_CHAIN_NIL;
    int have_ck = 0;
    dtk.nd = nd;
    dtk.dt = 0;
    for (int i = 0; i < nd; i++)
        dtk.t[i] = ds[i] - 1;

    /* Run-ahead for the next position (the parsers query every position in
     * order): its chain head slot is a likely miss of the next call. */
    if (!with_cen && f->head && pos + 1 < n)
        LZ0_PREFETCH_R(&f->head[hash_at(f, pos + 1)]);

    double t_pow0 = 0, t_ch0 = 0;
    if (with_cen)
        t_pow0 = sa_now_ms();
    if (f->opts.sa_win <= 0 || f->opts.sa_hybrid) {
        /* power-of-two offsets 1, 2, 4, ... <= pos */
        int np = lz0_pow2_count(pos);
        uint64_t hits = 0;
        for (int k = 0; k < np; k++)
            hits |= (uint64_t)((lz0_ld16(in + pos - (1u << k)) & pm) == w0) << k;
        if (with_cen)
            cen->n_pow2 += (uint64_t)np;
        while (hits) {
            uint32_t off = 1u << lz0_ctz64(hits);
            hits &= hits - 1;
            int ml = probe_tail(f, in, pos, pos - off, off, minm, maxl, &best_len, out, &nout, cc);
            if (with_cen && ml >= 0) {
                cen->n_pow2_ml++;
                if (ml >= minm)
                    cen->n_pow2_ok++;
            }
        }
    }
    if (with_cen)
        cen->ms_hash_pow2 += sa_now_ms() - t_pow0;

    /* Levier 2: 4-byte and 8-byte aligned small offset probes for executable binaries */
    if (f->max_candidates >= 32) {
        uint64_t hits = 0;
        if (pos >= 256u) {
            hits = lz0_simd_bin40_hits(in + pos - 256u, w0, pm);
        } else {
            for (int b = 0; b < 40 && (uint32_t)lz0_bin_offsets[b] <= pos; b++)
                hits |= (uint64_t)((lz0_ld16(in + pos - lz0_bin_offsets[b]) & pm) == w0) << b;
        }
        while (hits) {
            uint32_t off = lz0_bin_offsets[lz0_ctz64(hits)];
            hits &= hits - 1;
            probe_tail(f, in, pos, pos - off, off, minm, maxl, &best_len, out, &nout, cc);
        }
    }

    /* Levier 1: Periodic stride match probing. Offsets are stride times
     * the multipliers 1, 2, .., L (L = 8, or 32 for strides >= 512), then
     * 2L, 4L, .., 1024, up to pos. */
    for (int s = 0; s < f->num_strides; s++) {
        uint32_t stride = f->strides[s];
        if (stride < 2)
            continue;
        const uint16_t *mul = stride >= 512 ? lz0_stride_mul32 : lz0_stride_mul8;
        const int nm = stride >= 512 ? LZ0_STRIDE_NM32 : LZ0_STRIDE_NM8;
        uint64_t hits = 0;
        /* exactly the former loop: it stopped at the first product (as a
         * uint32_t) beyond pos */
        for (int i = 0; i < nm; i++) {
            uint32_t off = (uint32_t)mul[i] * stride;
            if (off > pos)
                break;
            hits |= (uint64_t)((lz0_ld16(in + pos - off) & pm) == w0) << i;
        }
        while (hits) {
            uint32_t off = (uint32_t)mul[lz0_ctz64(hits)] * stride;
            hits &= hits - 1;
            probe_tail(f, in, pos, pos - off, off, minm, maxl, &best_len, out, &nout, cc);
        }
    }

    /* Piste B: 2D Raster neighborhood & Multichannel Audio Probing */
    if (f->num_diag > 0) {
        uint64_t hits = 0;
        for (int i = 0; i < f->num_diag; i++) {
            uint32_t off = f->diag_offsets[i];
            if (off <= pos) {
                hits |= (uint64_t)((lz0_ld16(in + pos - off) & pm) == w0) << i;
            }
        }
        while (hits) {
            uint32_t off = f->diag_offsets[lz0_ctz64(hits)];
            hits &= hits - 1;
            probe_tail(f, in, pos, pos - off, off, minm, maxl, &best_len, out, &nout, cc);
        }
    }

    /* Levier 2: Bridge matching via MRU cache of recent match offsets. The
     * fixed 8-slot window is tested branch-free; slots past n_mru, empty
     * (0) or beyond pos are masked out (their test reads pos itself). */
    if (f->n_mru > 0) {
        uint32_t hits = 0;
        for (int m = 0; m < 8; m++) {
            uint32_t off = f->mru[m];
            uint32_t ok = (uint32_t)((m < f->n_mru) & (off != 0) & (off <= pos));
            uint32_t src = ok ? pos - off : pos;
            hits |= (ok & (uint32_t)((lz0_ld16(in + src) & pm) == w0)) << m;
        }
        while (hits) {
            uint32_t off = f->mru[lz0_ctz64(hits)];
            hits &= hits - 1;
            probe_tail(f, in, pos, pos - off, off, minm, maxl, &best_len, out, &nout, cc);
        }
    }

    if (f->opts.chain_prune == 4 && f->head3 && pos + 2 < n) {
        uint32_t c3 = f->head3[hash3_s(in + pos, f->hash_shift)];
        if (c3 != LZ0_CHAIN_NIL && c3 < pos) {
            if (with_cen)
                cen->n_chain_visit++;
            if ((lz0_ld16(in + c3) & pm) == w0) {
                int ml = probe_tail(f, in, pos, c3, pos - c3, minm, maxl, &best_len, out, &nout, cc);
                if (with_cen && ml >= 0)
                    cen->n_chain_check++;
            }
        }
    }

    if ((f->opts.sa_win <= 0 || f->opts.sa_hybrid) && f->head) {
        if (with_cen)
            t_ch0 = sa_now_ms();
        const uint32_t *prev = f->prev;
        uint32_t h = hash_at(f, pos);
        uint32_t cur = f->head[h];
        chain_head = cur;
        have_ck = 1;
        dtk.node[0] = cur;
        dtk.links[0] = 0;
        int links = 0; /* prev[] links from the head to cur */
        if (with_cen) {
            cen->n_hash_comp++;
            cen->n_head++;
        }
        int checks = 0;
        int gap = 1;
        int near = 4;
        int visited = 0;
        int visit_lim = 1 << 16;

        while (cur != LZ0_CHAIN_NIL && checks < f->max_chain && visited < visit_lim) {
            if (track)
                deep_track_at(&dtk, cur, links);
            if (cur >= pos) {
                cur = prev[cur];
                links++;
                visited++;
                if (with_cen) {
                    cen->n_chain_visit++;
                    cen->n_prev++;
                }
                continue;
            }
            visited++;
            if (with_cen)
                cen->n_chain_visit++;
            if (f->opts.chain_prune == 2) {
                int hit4 = 0;
                if (maxl >= 4 &&
                    in[cur] == in[pos] &&
                    in[cur + 1] == in[pos + 1] &&
                    in[cur + 2] == in[pos + 2] &&
                    in[cur + 3] == in[pos + 3])
                    hit4 = 1;
                if (!hit4) {
                    cur = prev[cur];
                    links++;
                    continue;
                }
            }
            /* Run-ahead: issue the next link (always the first step of the
             * advance below: cur != NIL) and the payload of the node it
             * points to before the data-dependent checks, so the dependent
             * chain load overlaps them instead of following a mispredict.
             * A NIL link prefetches the current (hot) line instead. */
            uint32_t nxt = prev[cur];
            LZ0_PREFETCH_R(in + (nxt < pos ? nxt : cur));
            if ((lz0_ld16(in + cur) & pm) == w0) {
                int probe = best_len > 0 ? best_len : (minm - 1);
                if (!(probe > 0 && probe < maxl && in[cur + probe] != in[pos + probe])) {
                    int ml;
                    int used_matchlen = 1;
                    if (f->opts.chain_prune == 1) {
                        int cheap = cheap_ml_a(in, cur, pos, maxl);
                        if (cheap >= 0) {
                            ml = cheap;
                            used_matchlen = 0;
                        } else {
                            ml = lz0_simd_matchlen(in + pos, in + cur, maxl);
                        }
                    } else {
                        ml = lz0_simd_matchlen(in + pos, in + cur, maxl);
                    }
                    if (used_matchlen)
                        census_ml(cc, ml);
                    if (with_cen) {
                        cen->n_chain_check++;
                        cen->n_chain_ml++;
                        if (ml >= minm)
                            cen->n_chain_ok++;
                    }
                    if (ml >= minm) {
                        lz0_match m;
                        m.offset = pos - cur;
                        m.length = (uint32_t)ml;
                        if (ml > best_len)
                            best_len = ml;
                        keep_candidate(f, out, &nout, f->max_candidates, m);
                        if (best_len >= 65536 && nout >= 2)
                            break;
                    }
                } else if (with_cen)
                    cen->n_chain_rej_probe++;
            } else if (with_cen)
                cen->n_chain_rej_b0++;
            checks++;
            if (f->opts.chain_noskip ||
                (f->opts.skip_thresh > 0 && best_len < f->opts.skip_thresh)) {
                cur = nxt;
                links++;
                visited++;
                if (with_cen) {
                    cen->n_chain_visit++;
                    cen->n_prev++;
                }
            } else if (f->opts.skip_stride > 0) {
                int taken = 0;
                cur = chain_skip(f, cur, f->opts.skip_stride, &taken);
                links += taken;
                visited += taken;
                if (with_cen) {
                    cen->n_chain_visit += (uint64_t)taken;
                    cen->n_prev += (uint64_t)taken;
                }
            } else {
                int jmpn = (near > 0) ? 1 : gap;
                if (near > 0)
                    near--;
                else if (gap < (1 << 20))
                    gap <<= 1;
                if (jmpn == 1) {
                    /* one plain link: what both walks below do */
                    cur = nxt;
                    links++;
                    visited++;
                    if (with_cen) {
                        cen->n_chain_visit++;
                        cen->n_prev++;
                    }
                } else if (lz0_force_chain_walk) {
                    for (int j = 0; j < jmpn; j++) {
                        if (cur == LZ0_CHAIN_NIL)
                            break;
                        cur = prev[cur];
                        links++;
                        visited++;
                        if (with_cen) {
                            cen->n_chain_visit++;
                            cen->n_prev++;
                        }
                    }
                } else {
                    int taken = 0;
                    cur = chain_skip(f, cur, jmpn, &taken);
                    links += taken;
                    visited += taken;
                    if (with_cen) {
                        cen->n_chain_visit += (uint64_t)taken;
                        cen->n_prev += (uint64_t)taken;
                    }
                }
            }
        }
        if (track)
            deep_track_at(&dtk, cur, links); /* final state (cur may be NIL) */
        if (with_cen)
            cen->ms_hash_chain += sa_now_ms() - t_ch0;
    }
    if (nd > 0 && with_cen) {
        uint32_t cur = f->head[hash_at(f, pos)];
        int depth = 0;
        int next_i = 0;
        int maxd = ds[nd - 1];
        while (cur != LZ0_CHAIN_NIL && depth < maxd && next_i < nd) {
            depth++;
            cen->n_deep_visit++;
            if (depth == ds[next_i]) {
                if (cur < pos && (lz0_ld16(in + cur) & pm) == w0) {
                    int ml = probe_tail(f, in, pos, cur, pos - cur, minm, maxl, &best_len, out, &nout, cc);
                    if (ml >= 0)
                        cen->n_chain_check++;
                }
                next_i++;
            }
            cur = f->prev[cur];
        }
    } else if (nd > 0) {
        /* Same nodes as the walk above (the one d - 1 links behind the head
         * for each depth d, in order, stopping at the end of the chain),
         * reached from the chain walk's checkpoints: exact, and the 64..256
         * link pointer chase is mostly gone. */
        uint32_t pc = have_ck ? chain_head : f->head[hash_at(f, pos)];
        int pl = 0;
        for (int i = 0; i < nd; i++) {
            int t = dtk.t[i];
            if (have_ck) {
                int j = i < dtk.dt ? i : dtk.dt;
                if (j < nd && dtk.links[j] > pl) {
                    pc = dtk.node[j];
                    pl = dtk.links[j];
                }
            }
            uint32_t c = chain_node_at(f, pc, t - pl);
            if (c == LZ0_CHAIN_NIL)
                break;
            if (c < pos && (lz0_ld16(in + c) & pm) == w0)
                probe_tail(f, in, pos, c, pos - c, minm, maxl, &best_len, out, &nout, cc);
            pc = c;
            pl = t;
        }
    }
    if (f->opts.hash4_probe != 0 && f->head4 && pos + 3 < n) {
        int trig = (f->opts.hash4_probe == 1) || (best_len >= f->opts.hash4_probe);
        if (trig) {
            if (with_cen)
                cen->n_hash4_probe++;
            uint32_t c4 = f->head4[hash4_s(in + pos, f->hash_shift)];
            if (c4 != LZ0_CHAIN_NIL && c4 < pos && (lz0_ld16(in + c4) & pm) == w0) {
                int ml = probe_tail(f, in, pos, c4, pos - c4, minm, maxl, &best_len, out, &nout, cc);
                if (with_cen && ml >= 0)
                    cen->n_chain_check++;
            }
        }
    }
    *best_len_io = best_len;
    *nout_io = nout;
}

int lz0_find_matches(lz0_finder *f, uint32_t pos, uint32_t last_offset,
                     lz0_match *out, int *last_len) {
    int nout = 0;
    *last_len = 0;
    lz0_sdp_census *cen = (lz0_sdp_census *)f->census;
    if (cen)
        cen->n_find++;
    if (pos >= f->n)
        return 0;
    lz0_finder_sync_win(f, pos);

    const unsigned char *in = f->in;
    uint32_t n = f->n;
    int minm = f->min_match;
    int max_left = (int)(n - pos);
    if (max_left < 2)
        return 0;
    memset(f->kc_bloom, 0, sizeof(f->kc_bloom));

    int maxl = max_left;

    /* Levier 5: RLE / Run-length fast path for repeated bytes */
    int rlen = 0;
    if (pos < f->rle_end) {
        rlen = (int)(f->rle_end - pos);
    } else if (pos > 0 && in[pos] == in[pos - 1]) {
        rlen = lz0_simd_matchlen(in + pos, in + pos - 1, maxl);
        if (rlen >= 16) {
            f->rle_start = pos - 1u;
            f->rle_end = pos + (uint32_t)rlen;
        }
    }

    if (last_offset >= 1 && last_offset <= pos) {
        if (pos >= f->rle_start && pos < f->rle_end && last_offset <= pos - f->rle_start) {
            int ml = (int)(f->rle_end - pos);
            if (ml > max_left)
                ml = max_left;
            *last_len = ml;
            census_ml(cen, ml);
        } else {
            int ml = lz0_simd_matchlen(in + pos, in + pos - last_offset, max_left);
            *last_len = ml;
            census_ml(cen, ml);
        }
    }

    if (rlen >= 16) {
        lz0_match m;
        m.offset = 1;
        m.length = (uint32_t)rlen;
        keep_candidate(f, out, &nout, f->max_candidates, m);
        if (f->opts.rle_tail <= 0 || rlen > f->opts.rle_tail)
            return nout;
    }

    if (pos + (uint32_t)minm > n)
        return nout;

    int best_len = minm - 1;

    if (cen)
        hash_probe_core(f, pos, minm, maxl, &best_len, out, &nout, cen, 1);
    else
        hash_probe_core(f, pos, minm, maxl, &best_len, out, &nout, NULL, 0);
    if (cen)
        cen->n_cand_hash += (uint64_t)nout;
    lz0_match bm[64];
    int nb = -1;
    if (f->bt_son) {
        while (f->bt_next < pos)
            lz0_bt_update(f, f->bt_next++, NULL, 0);
        if (f->bt_next == pos) {
            nb = lz0_bt_update(f, pos, bm, 64);
            f->bt_next = pos + 1;
            /* Expose deep binary-tree matches to sa_thresh / sa_adapt before
             * touching SA arrays, while deferring list merge until after SA. */
            for (int k = 0; k < nb; k++) {
                if ((int)bm[k].length >= minm && (int)bm[k].length > best_len)
                    best_len = (int)bm[k].length;
            }
        }
    }
    int do_sa = (f->opts.sa_win > 0 && f->sa && f->rank && !f->is_high_entropy);
    if (do_sa && f->opts.sa_thresh > 0 && best_len >= f->opts.sa_thresh)
        do_sa = 0;
    if (do_sa)
        lz0_sa_probe_neighbors_timed(f, pos, minm, maxl, &best_len, out, &nout, cen);
    if (cen) {
        cen->n_cand += (uint64_t)nout;
        if (nout >= f->max_candidates)
            cen->n_pos_full++;
        for (int i = 0; i < nout; i++) {
            cen->sum_cand_len += out[i].length;
            if (out[i].length > cen->max_cand_len)
                cen->max_cand_len = out[i].length;
        }
    }
    if (nb > 0) {
        for (int k = 0; k < nb; k++) {
            uint32_t off = bm[k].offset;
            uint32_t bh = (off * 2654435761u) >> 24;
            uint64_t bbit = 1ull << (bh & 63u);
            uint64_t bval = f->kc_bloom[bh >> 6];
            int dup = (bval & bbit) ? lz0_simd_find_u32(f->kc_off, nout, off) : -1;
            if (dup >= 0) {
                if (bm[k].length > out[dup].length)
                    out[dup].length = bm[k].length;
            } else if (nout < 64) {
                out[nout] = bm[k];
                f->kc_off[nout] = off;
                f->kc_bloom[bh >> 6] = bval | bbit;
                nout++;
            }
        }
        /* In 2-state SDP with SA (-5/-6), entries strictly Pareto-dominated by the
         * closest best_len match tie/pollute the 2-slot row and MRU cache. */
        if (f->opts.parser != LZ0_PARSE_ULTRA && f->opts.max_states <= 2 &&
            f->opts.sa_win > 0 && nout > 4) {
            uint32_t best_off = UINT32_MAX;
            for (int j = 0; j < nout; j++) {
                if ((int)out[j].length == best_len && out[j].offset < best_off)
                    best_off = out[j].offset;
            }
            int w = 0;
            for (int j = 0; j < nout; j++) {
                if (out[j].offset > best_off && (int)out[j].length <= best_len)
                    continue;
                out[w++] = out[j];
            }
            nout = w;
        }
    }
    /* move-to-front of the useful offsets into the MRU list (vector kernel,
     * the list stays in registers for the whole batch) */
    if (nout > 0)
        lz0_simd_mru_batch(f->mru, &f->n_mru, out, nout);
    return nout;
}
