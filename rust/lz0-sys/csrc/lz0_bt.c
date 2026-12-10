#include "lz0_find_common.h"

/* Binary-tree match finder. The tree for each 3-byte hash bucket is ordered
 * lexicographically and rooted at the most recent position. The search path
 * visits strictly older positions, yielding the offset/length Pareto frontier. */
static inline uint32_t bt_hash(const lz0_finder *f, const unsigned char *p) {
    uint32_t v = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
    return (v * 2654435761u) >> (32 - f->bt_hbits);
}

int lz0_bt_update(lz0_finder *f, uint32_t pos, lz0_match *out, int maxout) {
    const unsigned char *in = f->in;
    uint32_t n = f->n;
    int nout = 0;
    if (f->bt_head2 && pos + 1 < n) {
        uint32_t h2 = ((uint32_t)in[pos] << 8) | in[pos + 1];
        if (f->bt_h2bits < 16)
            h2 = (h2 * 2654435761u) >> (32 - f->bt_h2bits);
        uint32_t c2 = f->bt_head2[h2];
        f->bt_head2[h2] = pos;
        if (out && c2 != LZ0_CHAIN_NIL && maxout > 0) {
            int max2 = (int)(n - pos);
            if (lz0_ld16(in + pos) == lz0_ld16(in + c2)) {
                int ml = 2;
                if (max2 >= 3 && in[pos + 2] == in[c2 + 2])
                    ml = max2 > 3 ? 3 + lz0_simd_matchlen(in + pos + 3, in + c2 + 3, max2 - 3) : 3;
                if (ml > 2 || lz0_is_len2_allowed(f, pos - c2)) {
                    out[nout].offset = pos - c2;
                    out[nout].length = (uint32_t)ml;
                    nout++;
                }
            }
        }
    }
    const uint32_t bt_base = f->bt_base;
    if (pos + 2 >= n) {
        f->bt_son[2u * (pos - bt_base)] = f->bt_son[2u * (pos - bt_base) + 1u] = LZ0_CHAIN_NIL;
        return nout;
    }
    uint32_t h = bt_hash(f, in + pos);
    if (pos + 3 < n)
        __builtin_prefetch(&f->bt_head[bt_hash(f, in + pos + 1)], 0, 3);
    uint32_t cur = f->bt_head[h];
    f->bt_head[h] = pos;
    uint32_t *p0 = &f->bt_son[2u * (pos - bt_base) + 1u];
    uint32_t *p1 = &f->bt_son[2u * (pos - bt_base)];
    int len0 = 0, len1 = 0;
    int best = nout ? (int)out[0].length : 1;
    int maxl = (int)(n - pos);
    int depth = (f->is_high_entropy && f->bt_depth > 2) ? 2 : f->bt_depth;
    for (;;) {
        if (cur == LZ0_CHAIN_NIL || depth-- <= 0) {
            *p0 = *p1 = LZ0_CHAIN_NIL;
            break;
        }
        int len = len0 < len1 ? len0 : len1;
        if (len < maxl && in[cur + len] == in[pos + len]) {
            int per = lz0_per_ml(f, pos, cur, maxl);
            if (per >= 0)
                len = per;
            else {
                len++;
                len += lz0_simd_matchlen(in + pos + len, in + cur + len, maxl - len);
                if (len >= 64)
                    lz0_sa_note_period(f, pos, cur, len);
            }
        }
        if (len > best) {
            best = len;
            if (out && nout < maxout) {
                if (len > 2 || lz0_is_len2_allowed(f, pos - cur)) {
                    if (nout && out[nout - 1].offset == pos - cur)
                        out[nout - 1].length = (uint32_t)len;
                    else {
                        out[nout].offset = pos - cur;
                        out[nout].length = (uint32_t)len;
                        nout++;
                    }
                }
            }
            if (len >= maxl) {
                *p1 = f->bt_son[2u * (cur - bt_base)];
                *p0 = f->bt_son[2u * (cur - bt_base) + 1u];
                break;
            }
        }
        if (len >= maxl) {
            *p1 = f->bt_son[2u * (cur - bt_base)];
            *p0 = f->bt_son[2u * (cur - bt_base) + 1u];
            break;
        }
        if (in[cur + len] < in[pos + len]) {
            *p1 = cur;
            p1 = &f->bt_son[2u * (cur - bt_base) + 1u];
            cur = *p1;
            len1 = len;
        } else {
            *p0 = cur;
            p0 = &f->bt_son[2u * (cur - bt_base)];
            cur = *p0;
            len0 = len;
        }
    }
    return nout;
}
