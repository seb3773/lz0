#include <limits.h>
#include <stddef.h>
#include <stdint.h>

extern unsigned char __heap_base;

#define WASM_PAGE_SIZE 65536u
#define BLK_INUSE 1u
#define BLK_PREV_FREE 2u
#define BLK_SIZE_MASK (~7u)
#define MIN_BLK_SIZE 16u

typedef struct blk {
    uint32_t hdr;
    struct blk *next;
    struct blk *prev;
} blk_t;

static blk_t *free_head = NULL;
static uint8_t *heap_epilogue = NULL;

static inline uint32_t *blk_ftr(blk_t *b, uint32_t sz) {
    return (uint32_t *)((uint8_t *)b + sz - 4u);
}

static inline blk_t *blk_next(blk_t *b, uint32_t sz) {
    return (blk_t *)((uint8_t *)b + sz);
}

static inline void fl_insert(blk_t *b) {
    b->prev = NULL;
    b->next = free_head;
    if (free_head)
        free_head->prev = b;
    free_head = b;
}

static inline void fl_remove(blk_t *b) {
    if (b->prev)
        b->prev->next = b->next;
    else
        free_head = b->next;
    if (b->next)
        b->next->prev = b->prev;
}

static int heap_init(void) {
    uintptr_t start = ((uintptr_t)&__heap_base + 7u) & ~(uintptr_t)7u;
    size_t cur_bytes = (size_t)__builtin_wasm_memory_size(0) * WASM_PAGE_SIZE;
    if (start + 32u > cur_bytes) {
        size_t need_bytes = start + 32u - cur_bytes;
        size_t pages = (need_bytes + WASM_PAGE_SIZE - 1u) / WASM_PAGE_SIZE;
        if (__builtin_wasm_memory_grow(0, pages) == (size_t)-1)
            return -1;
        cur_bytes = (size_t)__builtin_wasm_memory_size(0) * WASM_PAGE_SIZE;
    }
    /* Place blocks at 8k+4 so every user payload (blk + 4) is 8-byte aligned. */
    uint8_t *first = (uint8_t *)(start + 4u);
    uint8_t *epi = (uint8_t *)(cur_bytes - 4u);
    uint32_t sz = (uint32_t)(epi - first) & BLK_SIZE_MASK;
    if (sz < MIN_BLK_SIZE)
        return -1;
    epi = first + sz;
    blk_t *b = (blk_t *)first;
    b->hdr = sz;
    *blk_ftr(b, sz) = sz;
    fl_insert(b);
    blk_t *e = (blk_t *)epi;
    e->hdr = 4u | BLK_INUSE | BLK_PREV_FREE;
    heap_epilogue = epi;
    return 0;
}

static int heap_grow(uint32_t need) {
    if (!heap_epilogue && heap_init() < 0)
        return -1;
    uint32_t pages = (need + WASM_PAGE_SIZE - 1u) / WASM_PAGE_SIZE;
    if (pages < 4u)
        pages = 4u;
    size_t old_pages = __builtin_wasm_memory_grow(0, pages);
    if (old_pages == (size_t)-1) {
        pages = (need + WASM_PAGE_SIZE - 1u) / WASM_PAGE_SIZE;
        old_pages = __builtin_wasm_memory_grow(0, pages);
        if (old_pages == (size_t)-1)
            return -1;
    }
    size_t new_bytes = (size_t)__builtin_wasm_memory_size(0) * WASM_PAGE_SIZE;
    uint8_t *old_epi = heap_epilogue;
    uint32_t prev_free = ((blk_t *)old_epi)->hdr & BLK_PREV_FREE;
    uint8_t *new_epi = (uint8_t *)(new_bytes - 4u);
    uint32_t add_sz = (uint32_t)(new_epi - old_epi) & BLK_SIZE_MASK;
    new_epi = old_epi + add_sz;

    blk_t *b = (blk_t *)old_epi;
    if (prev_free) {
        uint32_t psz = *((uint32_t *)old_epi - 1);
        b = (blk_t *)(old_epi - psz);
        fl_remove(b);
        add_sz += psz;
    }
    b->hdr = add_sz;
    *blk_ftr(b, add_sz) = add_sz;
    fl_insert(b);
    blk_t *e = (blk_t *)new_epi;
    e->hdr = 4u | BLK_INUSE | BLK_PREV_FREE;
    heap_epilogue = new_epi;
    return 0;
}

static blk_t *alloc_block(uint32_t req_sz) {
    if (!heap_epilogue && heap_init() < 0)
        return NULL;
    for (int pass = 0; pass < 2; pass++) {
        for (blk_t *b = free_head; b; b = b->next) {
            uint32_t bsz = b->hdr & BLK_SIZE_MASK;
            if (bsz < req_sz)
                continue;
            fl_remove(b);
            uint32_t rem = bsz - req_sz;
            if (rem >= MIN_BLK_SIZE) {
                blk_t *r = blk_next(b, req_sz);
                r->hdr = rem;
                *blk_ftr(r, rem) = rem;
                fl_insert(r);
                b->hdr = req_sz | BLK_INUSE;
                blk_next(r, rem)->hdr |= BLK_PREV_FREE;
            } else {
                b->hdr = bsz | BLK_INUSE;
                blk_next(b, bsz)->hdr &= ~BLK_PREV_FREE;
            }
            return b;
        }
        if (pass == 0 && heap_grow(req_sz + 64u) < 0)
            return NULL;
    }
    return NULL;
}

void *malloc(size_t n) {
    if (n > (size_t)UINT32_MAX - 16u)
        return NULL;
    uint32_t req = (uint32_t)((n + 4u + 7u) & ~7u);
    if (req < MIN_BLK_SIZE)
        req = MIN_BLK_SIZE;
    blk_t *b = alloc_block(req);
    return b ? (void *)((uint8_t *)b + 4u) : NULL;
}

void free(void *p) {
    if (!p)
        return;
    blk_t *b = (blk_t *)((uint8_t *)p - 4u);
    uint32_t sz = b->hdr & BLK_SIZE_MASK;
    uint32_t prev_free = b->hdr & BLK_PREV_FREE;

    if (prev_free) {
        uint32_t psz = *((uint32_t *)b - 1);
        b = (blk_t *)((uint8_t *)b - psz);
        fl_remove(b);
        sz += psz;
    }
    blk_t *nxt = blk_next(b, sz);
    if (!(nxt->hdr & BLK_INUSE)) {
        uint32_t nsz = nxt->hdr & BLK_SIZE_MASK;
        fl_remove(nxt);
        sz += nsz;
        nxt = blk_next(b, sz);
    }
    b->hdr = sz;
    *blk_ftr(b, sz) = sz;
    nxt->hdr |= BLK_PREV_FREE;
    fl_insert(b);
}

void *memset(void *dst, int c, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    uint8_t v = (uint8_t)c;
    while (n >= 8u) {
        uint64_t w = (uint64_t)v * 0x0101010101010101ULL;
        d[0] = v;
        d[1] = v;
        d[2] = v;
        d[3] = v;
        d[4] = v;
        d[5] = v;
        d[6] = v;
        d[7] = v;
        (void)w;
        d += 8;
        n -= 8u;
    }
    while (n--)
        *d++ = v;
    return dst;
}

void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n >= 8u) {
        d[0] = s[0];
        d[1] = s[1];
        d[2] = s[2];
        d[3] = s[3];
        d[4] = s[4];
        d[5] = s[5];
        d[6] = s[6];
        d[7] = s[7];
        d += 8;
        s += 8;
        n -= 8u;
    }
    while (n--)
        *d++ = *s++;
    return dst;
}

void *memmove(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (d == s || n == 0)
        return dst;
    if (d < s || d >= s + n)
        return memcpy(dst, src, n);
    d += n;
    s += n;
    while (n--)
        *--d = *--s;
    return dst;
}

int memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *pa = (const uint8_t *)a;
    const uint8_t *pb = (const uint8_t *)b;
    for (size_t i = 0; i < n; i++) {
        if (pa[i] != pb[i])
            return (int)pa[i] - (int)pb[i];
    }
    return 0;
}

int bcmp(const void *a, const void *b, size_t n) {
    return memcmp(a, b, n);
}

void *calloc(size_t n, size_t sz) {
    if (n != 0 && sz > (size_t)UINT32_MAX / n)
        return NULL;
    size_t total = n * sz;
    void *p = malloc(total);
    if (p)
        memset(p, 0, total);
    return p;
}

void *realloc(void *p, size_t n) {
    if (!p)
        return malloc(n);
    if (n == 0) {
        free(p);
        return NULL;
    }
    if (n > (size_t)UINT32_MAX - 16u)
        return NULL;
    uint32_t req = (uint32_t)((n + 4u + 7u) & ~7u);
    if (req < MIN_BLK_SIZE)
        req = MIN_BLK_SIZE;

    blk_t *b = (blk_t *)((uint8_t *)p - 4u);
    uint32_t old_sz = b->hdr & BLK_SIZE_MASK;
    uint32_t prev_flag = b->hdr & BLK_PREV_FREE;

    if (old_sz >= req) {
        uint32_t rem = old_sz - req;
        if (rem >= MIN_BLK_SIZE) {
            b->hdr = req | BLK_INUSE | prev_flag;
            blk_t *r = blk_next(b, req);
            blk_t *nxt = blk_next(b, old_sz);
            uint32_t rsz = rem;
            if (!(nxt->hdr & BLK_INUSE)) {
                uint32_t nsz = nxt->hdr & BLK_SIZE_MASK;
                fl_remove(nxt);
                rsz += nsz;
                nxt = blk_next(r, rsz);
            }
            r->hdr = rsz;
            *blk_ftr(r, rsz) = rsz;
            nxt->hdr |= BLK_PREV_FREE;
            fl_insert(r);
        }
        return p;
    }

    blk_t *nxt = blk_next(b, old_sz);
    if (!(nxt->hdr & BLK_INUSE)) {
        uint32_t nsz = nxt->hdr & BLK_SIZE_MASK;
        if (old_sz + nsz >= req) {
            fl_remove(nxt);
            uint32_t comb = old_sz + nsz;
            uint32_t rem = comb - req;
            if (rem >= MIN_BLK_SIZE) {
                b->hdr = req | BLK_INUSE | prev_flag;
                blk_t *r = blk_next(b, req);
                r->hdr = rem;
                *blk_ftr(r, rem) = rem;
                blk_next(r, rem)->hdr |= BLK_PREV_FREE;
                fl_insert(r);
            } else {
                b->hdr = comb | BLK_INUSE | prev_flag;
                blk_next(b, comb)->hdr &= ~BLK_PREV_FREE;
            }
            return p;
        }
    }

    void *np = malloc(n);
    if (!np)
        return NULL;
    memcpy(np, p, old_sz - 4u);
    free(p);
    return np;
}

void abort(void) {
    __builtin_trap();
}

int clock_gettime(int clk_id, void *tp) {
    (void)clk_id;
    if (tp)
        memset(tp, 0, 8u);
    return 0;
}
