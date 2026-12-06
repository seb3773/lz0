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

/* Levier 1: Stride and periodic pattern auto-detection (single window) */
static int lz0_detect_strides_win(const unsigned char *win, uint32_t win_sz,
                                  uint32_t *strides, int n_existing, int max_strides) {
    if (win_sz < 64 || n_existing >= max_strides)
        return n_existing;
    uint32_t M = win_sz < 8192 ? win_sz : 8192;

    size_t base_matches = 0, base_total = 0;
    static const int primes[] = {19, 23, 29, 31};
    for (int k = 0; k < 4; k++) {
        int p = primes[k];
        if (p < (int)M) {
            uint32_t len = M - (uint32_t)p;
            base_matches += lz0_simd_count_eq(win + p, win, len, 4);
            base_total += (len + 3) / 4;
        }
    }
    double baseline = base_total ? (double)base_matches / (double)base_total : 0.05;
    double thresh = baseline * 2.5;
    if (thresh < 0.18)
        thresh = 0.18;

    int n_out = n_existing;
    uint32_t max_p = (M / 2 < 1024) ? (M / 2) : 1024;

    /* Levier 1: SQLite database page size detection */
    if (win_sz >= 18 && memcmp(win, "SQLite format 3\0", 16) == 0 && n_out < max_strides) {
        uint32_t page_sz = ((uint32_t)win[16] << 8) | (uint32_t)win[17];
        if (page_sz == 1)
            page_sz = 65536;
        if (page_sz >= 512 && page_sz <= 65536) {
            int exists = 0;
            for (int k = 0; k < n_out; k++) {
                if (strides[k] == page_sz) { exists = 1; break; }
            }
            if (!exists) {
                strides[n_out++] = page_sz;
            }
        }
    }

    /* Levier 3: Check for TAR container magic (ustar) */
    if (win_sz >= 512 && n_out < max_strides) {
        if (memcmp(win + 257, "ustar", 5) == 0) {
            int exists = 0;
            for (int k = 0; k < n_out; k++) {
                if (strides[k] == 512) { exists = 1; break; }
            }
            if (!exists) {
                strides[n_out++] = 512;
            }
        }
    }

    /* Check for MP3 CBR frame strides (e.g. 576, 417, 418, 626, 1044) */
    static const uint16_t mp3_candidates[] = {
        384, 417, 418, 576, 626, 627, 835, 836, 1044, 1045
    };
    uint32_t best_mp3_stride = 0;
    int best_mp3_matches = 0;
    for (int m = 0; m < 10; m++) {
        uint32_t p = (uint32_t)mp3_candidates[m];
        if (p + 4 < M) {
            int sync_matches = 0;
            for (uint32_t i = p; i + 4 <= M; i++) {
                if (win[i] == 0xFF && (win[i + 1] & 0xE0) == 0xE0 &&
                    memcmp(win + i, win + i - p, 4) == 0 &&
                    ((win[i + 1] >> 3) & 3) != 1 && ((win[i + 1] >> 1) & 3) == 1 &&
                    ((win[i + 2] >> 4) & 15) != 0 && ((win[i + 2] >> 4) & 15) != 15 &&
                    ((win[i + 2] >> 2) & 3) != 3) {
                    sync_matches++;
                }
            }
            if (sync_matches > best_mp3_matches && sync_matches >= 3) {
                best_mp3_matches = sync_matches;
                best_mp3_stride = p;
            }
        }
    }
    if (best_mp3_stride > 0 && n_out < max_strides) {
        int exists = 0;
        for (int k = 0; k < n_out; k++) {
            if (strides[k] == best_mp3_stride) { exists = 1; break; }
        }
        if (!exists) {
            strides[n_out++] = best_mp3_stride;
        }
    }

    /* Check for Ogg container page strides (OggS) */
    uint32_t last_oggs = 0;
    int oggs_count = 0;
    uint32_t oggs_stride = 0;
    for (uint32_t i = 0; i + 4 <= M; i++) {
        if (win[i] == 'O' && win[i + 1] == 'g' && win[i + 2] == 'g' && win[i + 3] == 'S') {
            if (oggs_count > 0 && oggs_stride == 0) {
                oggs_stride = i - last_oggs;
            }
            last_oggs = i;
            oggs_count++;
        }
    }
    if (oggs_stride >= 64 && oggs_stride <= 16384 && n_out < max_strides) {
        int exists = 0;
        for (int k = 0; k < n_out; k++) {
            if (strides[k] == oggs_stride) { exists = 1; break; }
        }
        if (!exists) {
            strides[n_out++] = oggs_stride;
        }
    }

    typedef struct {
        uint32_t p;
        double rate;
    } cand_p_t;
    cand_p_t cands[1024];
    int n_cands = 0;

    for (uint32_t p = 2; p <= max_p; p++) {
        uint32_t step = (p <= 32) ? 1 : 2;
        uint32_t len = M - p; /* p <= M / 2 */
        size_t matches = lz0_simd_count_eq(win + p, win, len, step);
        size_t total = (len + step - 1) / step;
        double rate = total ? (double)matches / (double)total : 0;
        if (rate >= thresh && n_cands < 1024) {
            cands[n_cands].p = p;
            cands[n_cands].rate = rate;
            n_cands++;
        }
    }

    /* Levier 1: Large stride candidates (database pages, uncompressed video pitches) */
    if (win_sz >= 8192) {
        static const uint32_t large_candidates[] = {2048, 4096, 5760, 7680, 8192};
        for (int lc = 0; lc < 5; lc++) {
            uint32_t p = large_candidates[lc];
            if (win_sz >= p + 2048) {
                uint32_t test_len = win_sz - p;
                if (test_len > 32768)
                    test_len = 32768;
                size_t matches = lz0_simd_count_eq(win + p, win, test_len, 4);
                size_t total = (test_len + 3) / 4;
                double rate = total ? (double)matches / (double)total : 0;
                if (rate >= thresh && n_cands < 1024) {
                    cands[n_cands].p = p;
                    cands[n_cands].rate = rate;
                    n_cands++;
                }
            }
        }
    }

    /* Sort candidates by correlation rate descending to prioritize dominant stride */
    for (int i = 0; i < n_cands - 1; i++) {
        for (int j = i + 1; j < n_cands; j++) {
            if (cands[j].rate > cands[i].rate) {
                cand_p_t tmp = cands[i];
                cands[i] = cands[j];
                cands[j] = tmp;
            }
        }
    }

    for (int i = 0; i < n_cands && n_out < max_strides; i++) {
        uint32_t p = cands[i].p;
        int exists = 0;
        for (int k = 0; k < n_out; k++) {
            uint32_t s = strides[k];
            if (s > 0) {
                if (p == s) {
                    exists = 1;
                    break;
                }
                if (p > s && (p % s == 0) && (p / s <= 8)) {
                    exists = 1;
                    break;
                }
                if (s > p && (s % p == 0) && (s / p <= 8)) {
                    exists = 1;
                    break;
                }
            }
        }
        if (!exists) {
            strides[n_out++] = p;
        }
    }
    return n_out;
}

int lz0_legacy_single_window_scan = 0;

/* Multi-window stride scanning across the entire buffer */
static int lz0_detect_strides(const unsigned char *in, uint32_t n, uint32_t *strides, int max_strides,
                              int single_window) {
    if (n < 64 || max_strides <= 0)
        return 0;
    int n_out = 0;
    /* Window 0 at the start */
    n_out = lz0_detect_strides_win(in, n, strides, 0, max_strides);

    if (single_window)
        return n_out;

    /* For buffers > 32 KB (e.g. multi-resource blobs), sample additional windows */
    if (n > 32768 && n_out < max_strides) {
        uint32_t step = n / 4;
        if (step < 32768)
            step = 32768;
        for (uint32_t off = step; off < n && n_out < max_strides; off += step) {
            n_out = lz0_detect_strides_win(in + off, n - off, strides, n_out, max_strides);
        }
    }
    return n_out;
}

static int lz0_detect_high_entropy(const unsigned char *in, uint32_t n) {
    if (n < 1024)
        return 0;
    size_t sample = n < 16384 ? n : 16384;
    uint32_t counts[256] = {0};
    for (size_t i = 0; i < sample; i++)
        counts[in[i]]++;
    int distinct = 0;
    uint32_t max_c = 0;
    for (int i = 0; i < 256; i++) {
        if (counts[i] > 0)
            distinct++;
        if (counts[i] > max_c)
            max_c = counts[i];
    }
    return (distinct >= 250 && (uint64_t)max_c * 1000u < (uint64_t)sample * 18u);
}

static inline void win_add_diag_offset(lz0_win_info *wi, uint32_t off) {
    if (off < 2 || wi->num_diag >= 16)
        return;
    for (int i = 0; i < (int)wi->num_diag; i++) {
        if (wi->diag_offsets[i] == off)
            return;
    }
    wi->diag_offsets[wi->num_diag++] = off;
}

static void lz0_populate_win_diag(lz0_win_info *wi) {
    wi->bpp = 0;
    wi->is_stereo_16 = 0;
    wi->num_diag = 0;
    for (int i = 0; i < (int)wi->num_strides; i++) {
        uint32_t s = wi->strides[i];
        if (s >= 2 && s <= 8 && wi->bpp == 0)
            wi->bpp = s;
        if (s == 4)
            wi->is_stereo_16 = 1;
    }
    if (wi->bpp > 0) {
        uint32_t bpp = wi->bpp;
        for (int s = 0; s < (int)wi->num_strides && wi->num_diag < 12; s++) {
            uint32_t stride = wi->strides[s];
            if (stride >= 64 && stride > 2 * bpp) {
                /* Row 1 diagonals */
                win_add_diag_offset(wi, stride - bpp);
                win_add_diag_offset(wi, stride + bpp);
                if (stride > 4 * bpp) {
                    win_add_diag_offset(wi, stride - 2 * bpp);
                    win_add_diag_offset(wi, stride + 2 * bpp);
                }
                /* Row 2 diagonals */
                win_add_diag_offset(wi, 2 * stride - bpp);
                win_add_diag_offset(wi, 2 * stride + bpp);
                if (stride > 4 * bpp) {
                    win_add_diag_offset(wi, 2 * stride - 2 * bpp);
                    win_add_diag_offset(wi, 2 * stride + 2 * bpp);
                }
            }
        }
        if (wi->is_stereo_16) {
            win_add_diag_offset(wi, 2);
            win_add_diag_offset(wi, 6);
        }
    } else if (!wi->is_high_entropy && wi->num_strides > 0) {
        /* Piste E: Skewed strides & column offsets for tabular and structured data */
        for (int s = 0; s < (int)wi->num_strides && wi->num_diag < 12; s++) {
            uint32_t stride = wi->strides[s];
            if (stride >= 16 && stride <= 4096) {
                win_add_diag_offset(wi, stride - 1);
                win_add_diag_offset(wi, stride + 1);
                win_add_diag_offset(wi, stride - 2);
                win_add_diag_offset(wi, stride + 2);
                win_add_diag_offset(wi, stride - 3);
                win_add_diag_offset(wi, stride + 3);
                win_add_diag_offset(wi, stride - 4);
                win_add_diag_offset(wi, stride + 4);
            }
        }
    }
}

static uint32_t lz0_win_detect_bpp(const unsigned char *win, uint32_t wlen) {
    uint32_t m = wlen < 4096u ? wlen : 4096u;
    if (m < 128u)
        return 0;
    double best_rate = 0.18;
    uint32_t best_p = 0;
    for (uint32_t p = 2u; p <= 8u; p++) {
        uint32_t cmp_len = m - p;
        size_t matches = lz0_simd_count_eq(win + p, win, cmp_len, 1u);
        double rate = (double)matches / (double)cmp_len;
        if (rate > best_rate) {
            best_rate = rate;
            best_p = p;
        }
    }
    return best_p;
}

static void lz0_apply_win_info(lz0_finder *f, const lz0_win_info *wi) {
    f->is_high_entropy = wi->is_high_entropy;
    f->is_stereo_16 = wi->is_stereo_16;
    f->local_tab = wi->local_tab;
    f->bpp = wi->bpp;
    f->num_strides = wi->num_strides;
    for (int i = 0; i < (int)wi->num_strides; i++)
        f->strides[i] = wi->strides[i];
    f->num_diag = wi->num_diag;
    for (int i = 0; i < (int)wi->num_diag; i++)
        f->diag_offsets[i] = wi->diag_offsets[i];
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
    lz0_apply_win_info(f, &f->wins[w]);
}

int lz0_is_early_incompressible(const unsigned char *in, uint32_t n) {
    if (!in || n < 4096u)
        return 0;
    lz0_simd_init();

    /* 1. Every 4 KiB slice (plus overlapping tail if needed) must have flat byte
     * distribution and almost no 4-byte constant runs. */
    uint32_t total_r4 = 0;
    uint32_t max_total_r4 = 4u + (n >> 18);
    for (uint32_t off = 0; off < n; off += 4096u) {
        const unsigned char *s = in + off;
        uint32_t slen = n - off;
        if (slen > 4096u) {
            slen = 4096u;
        } else if (slen < 1024u) {
            /* Short unaligned tail: re-check the final 4 KiB window and finish. */
            s = in + n - 4096u;
            slen = 4096u;
        }
        uint32_t counts[256] = {0};
        for (uint32_t j = 0; j < slen; j++)
            counts[s[j]]++;
        int distinct = 0;
        uint32_t max_c = 0;
        for (int i = 0; i < 256; i++) {
            if (counts[i] > 0)
                distinct++;
            if (counts[i] > max_c)
                max_c = counts[i];
        }
        if (distinct < 250 || (uint64_t)max_c * 1000u >= (uint64_t)slen * 18u)
            return 0;

        uint32_t local_r4 = 0;
        for (uint32_t j = 0; j + 3u < slen; j++) {
            if (s[j] == s[j + 1] && s[j] == s[j + 2] && s[j] == s[j + 3])
                local_r4++;
        }
        total_r4 += local_r4;
        if (local_r4 >= 3u || total_r4 >= max_total_r4)
            return 0;
        if (n - off < 4096u)
            break;
    }

    /* 2. Reject periodic byte correlations (noisy PCM audio or raw RGB raster). */
    for (uint32_t p = 2u; p <= 16u; p++) {
        uint32_t len = 4096u - p;
        if (lz0_simd_count_eq(in + p, in, len, 1u) * 10u >= len)
            return 0;
    }

    /* 3. Content-defined 4-byte anchor sampling (modulo-aliasing free for any
     * period, catching periodic waveforms and duplicated compressed/random chunks). */
    uint32_t ht[4096];
    memset(ht, 0, sizeof(ht));
    uint32_t hits6 = 0;
    uint32_t max_hits6 = (n >> 14) + 3u;
    for (uint32_t pos = 0; pos + 12u <= n; pos++) {
        uint32_t v;
        memcpy(&v, in + pos, 4u);
        uint32_t h = v * 0x9E3779B1u;
        if ((h & 31u) != 0)
            continue;
        uint32_t slot = (h >> 20) & 4095u;
        uint32_t prev1 = ht[slot];
        if (prev1) {
            uint32_t prev = prev1 - 1u;
            if (memcmp(in + prev, in + pos, 6u) == 0) {
                if (memcmp(in + prev, in + pos, 12u) == 0)
                    return 0;
                hits6++;
                if (hits6 > max_hits6)
                    return 0;
            }
        }
        ht[slot] = pos + 1u;
    }
    return 1;
}

int lz0_finder_init(lz0_finder *f, const unsigned char *in, uint32_t n,
                    const lz0_config *cfg) {
    memset(f, 0, sizeof(*f));
    lz0_simd_init();
    lz0_opts_from_globals(cfg, &f->opts);
    if (!f->opts.isolated)
        f->census = lz0_sdp_census_out;
    f->in = in;
    f->n = n;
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
    if (f->opts.bt_depth > 0) {
        f->bt_depth = f->opts.bt_depth;
        int bhb = 11;
        int max_bhb = (n < 262144u) ? 16 : 21;
        while (bhb < max_bhb && (1u << bhb) < n)
            bhb++;
        f->bt_hbits = bhb;
        int bh2b = 11;
        while (bh2b < 16 && (1u << bh2b) < n)
            bh2b++;
        f->bt_h2bits = bh2b;
        f->bt_son = (uint32_t *)malloc((size_t)n * 2u * sizeof(uint32_t));
        f->bt_head = (uint32_t *)malloc(((size_t)1 << bhb) * sizeof(uint32_t));
        f->bt_head2 = (uint32_t *)malloc(((size_t)1 << bh2b) * sizeof(uint32_t));
        if (!f->bt_son || !f->bt_head || !f->bt_head2) {
            lz0_finder_free(f);
            return -1;
        }
        memset(f->bt_head, 0xff, ((size_t)1 << bhb) * sizeof(uint32_t));
        memset(f->bt_head2, 0xff, ((size_t)1 << bh2b) * sizeof(uint32_t));
        f->bt_next = 0;
    }
    f->cur_win = UINT32_MAX;
    f->wins = NULL;
    f->n_wins = 0;
    f->num_strides = 0;
    f->bpp = 0;
    f->is_stereo_16 = 0;
    f->is_high_entropy = 0;
    f->num_diag = 0;

    if (n <= LZ0_WIN_SIZE || f->opts.legacy_single_window_scan) {
        lz0_win_info wi;
        memset(&wi, 0, sizeof(wi));
        wi.is_high_entropy = (uint8_t)lz0_detect_high_entropy(in, n);
        if (f->opts.max_candidates >= 16) {
            int single_win = f->opts.legacy_single_window_scan;
            wi.num_strides =
                (uint8_t)lz0_detect_strides(in, n, wi.strides, single_win ? 4 : 8, single_win);
            lz0_populate_win_diag(&wi);
            wi.local_tab = (!wi.is_high_entropy && wi.num_strides > 0 && wi.bpp == 0) ? 1u : 0u;
        }
        lz0_apply_win_info(f, &wi);
    } else {
        uint32_t g_strides[8] = {0};
        uint8_t g_num_strides = 0;
        uint32_t g_bpp = 0;
        if (f->opts.max_candidates >= 16) {
            g_num_strides = (uint8_t)lz0_detect_strides(in, n, g_strides, 8, 0);
            for (int i = 0; i < (int)g_num_strides; i++) {
                if (g_strides[i] >= 2u && g_strides[i] <= 8u && g_bpp == 0)
                    g_bpp = g_strides[i];
            }
        }
        uint32_t nw = (n + LZ0_WIN_SIZE - 1u) >> LZ0_WIN_SHIFT;
        lz0_win_info *wins = (lz0_win_info *)calloc((size_t)nw, sizeof(lz0_win_info));
        if (wins) {
            for (uint32_t w = 0; w < nw; w++) {
                uint32_t off = w << LZ0_WIN_SHIFT;
                uint32_t wlen = n - off;
                if (wlen > LZ0_WIN_SIZE)
                    wlen = LZ0_WIN_SIZE;
                lz0_win_info *wi = &wins[w];
                wi->is_high_entropy =
                    (wlen >= 1024u)
                        ? (uint8_t)lz0_detect_high_entropy(in + off, wlen)
                        : (w > 0 ? wins[w - 1u].is_high_entropy : 0);
                if (f->opts.max_candidates >= 16) {
                    uint32_t local_bpp = lz0_win_detect_bpp(in + off, wlen);
                    if (local_bpp > 0 && g_bpp == 0) {
                        /* Local interleaved raster/audio slice missed by global coarse scan */
                        wi->num_strides = (uint8_t)lz0_detect_strides_win(in + off, wlen,
                                                                          wi->strides, 0, 8);
                    } else if (g_bpp > 0 && local_bpp == 0) {
                        /* Non-raster slice within a buffer that elsewhere contains pixel/audio bpp */
                        int kept = 0;
                        for (int i = 0; i < (int)g_num_strides; i++) {
                            if (g_strides[i] > 8u)
                                wi->strides[kept++] = g_strides[i];
                        }
                        wi->num_strides = (uint8_t)kept;
                    } else {
                        wi->num_strides = g_num_strides;
                        memcpy(wi->strides, g_strides, sizeof(g_strides));
                    }
                    lz0_populate_win_diag(wi);
                    if (!wi->is_high_entropy && wi->bpp == 0 && local_bpp == 0 &&
                        g_num_strides > 0 && wlen >= 512u) {
                        uint32_t ls[4];
                        int ln = lz0_detect_strides_win(in + off, wlen, ls, 0, 4);
                        for (int k = 0; k < ln; k++) {
                            if (ls[k] > 8u) {
                                wi->local_tab = 1u;
                                break;
                            }
                        }
                    }
                }
            }
            f->wins = wins;
            f->n_wins = nw;
            lz0_finder_sync_win(f, 0);
        } else {
            lz0_win_info wi;
            memset(&wi, 0, sizeof(wi));
            wi.is_high_entropy = (uint8_t)lz0_detect_high_entropy(in, n);
            wi.num_strides = g_num_strides;
            memcpy(wi.strides, g_strides, sizeof(g_strides));
            lz0_populate_win_diag(&wi);
            wi.local_tab = (!wi.is_high_entropy && wi.num_strides > 0 && wi.bpp == 0) ? 1u : 0u;
            lz0_apply_win_info(f, &wi);
        }
    }
    return 0;
}

void lz0_finder_free(lz0_finder *f) {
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
    free(f->sa);
    free(f->rank);
    free(f->lcp);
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
    int do_sa = (f->opts.sa_win > 0 && f->sa && f->rank);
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
