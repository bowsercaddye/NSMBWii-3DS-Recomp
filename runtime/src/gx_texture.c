/* GX texture decoding to linear RGBA8 with a small cache.
 * Formats: I4 I8 IA4 IA8 RGB565 RGB5A3 RGBA8 C4 C8 C14X2 CMPR (only level 0). */
#include <stdlib.h>
#include "guest_ram.h"
#ifdef __3DS__
#include <3ds.h>
#endif
#include "runtime.h"
#include "gx_state.h"

static uint32_t s_frame;

static uint32_t rgba(uint32_t r, uint32_t g, uint32_t b, uint32_t a)
{
    return r | g << 8 | b << 16 | a << 24;          /* bytes R,G,B,A in memory (little endian) */
}

static uint32_t from565(uint16_t v)
{
    uint32_t r = v >> 11, g = (v >> 5) & 63, b = v & 31;
    return rgba(r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2, 255);
}

static uint32_t from5a3(uint16_t v)
{
    if (v & 0x8000) {
        uint32_t r = (v >> 10) & 31, g = (v >> 5) & 31, b = v & 31;
        return rgba(r << 3 | r >> 2, g << 3 | g >> 2, b << 3 | b >> 2, 255);
    }
    uint32_t a = (v >> 12) & 7, r = (v >> 8) & 15, g = (v >> 4) & 15, b = v & 15;
    return rgba(r * 17, g * 17, b * 17, a << 5 | a << 2 | a >> 1);
}

static uint32_t from_ia8(uint16_t v)
{
    uint32_t i = v & 255, a = v >> 8;
    return rgba(i, i, i, a);
}

static uint32_t tlut_color(uint32_t tlut_reg, uint32_t index)
{
    uint32_t off = ((tlut_reg & 0x3FF) << 9) + index * 2;
    uint32_t fmt = (tlut_reg >> 10) & 3;
    off &= sizeof g_gx.tmem_tlut - 2;
    uint16_t v = (uint16_t)(g_gx.tmem_tlut[off] << 8 | g_gx.tmem_tlut[off + 1]);
    return fmt == 0 ? from_ia8(v) : fmt == 1 ? from565(v) : from5a3(v);
}

/* block dimensions per format */
static void block_dims(uint32_t fmt, int *bw, int *bh, int *bytes)
{
    switch (fmt) {
    case 0: case 8: case 14: *bw = 8; *bh = 8; *bytes = 32; break;   /* I4, C4, CMPR */
    case 1: case 2: case 9: *bw = 8; *bh = 4; *bytes = 32; break;    /* I8, IA4, C8 */
    case 6: *bw = 4; *bh = 4; *bytes = 64; break;                    /* RGBA8 */
    default: *bw = 4; *bh = 4; *bytes = 32; break;                   /* IA8 565 5A3 C14X2 */
    }
}

/* decoded pixels go through PUT: with a shift > 0 only every 2^shift-th
 * pixel is kept (large textures at reduced size on the 3DS) */
static int s_shift;
#define PUT(dst, w, px, py, c) do {         if (!s_shift) (dst)[(py) * (w) + (px)] = (c);         else if (!(((px) | (py)) & ((1 << s_shift) - 1)))             (dst)[((py) >> s_shift) * (((w) + (1 << s_shift) - 1) >> s_shift) + ((px) >> s_shift)] = (c);     } while (0)

static void decode_cmpr_sub(const uint8_t *s, uint32_t *dst, int stride, int x0, int y0, int w, int h)
{
    uint16_t c0 = (uint16_t)(s[0] << 8 | s[1]), c1 = (uint16_t)(s[2] << 8 | s[3]);
    uint32_t pal[4];
    pal[0] = from565(c0);
    pal[1] = from565(c1);
    uint32_t r0 = pal[0] & 255, g0 = (pal[0] >> 8) & 255, b0 = (pal[0] >> 16) & 255;
    uint32_t r1 = pal[1] & 255, g1 = (pal[1] >> 8) & 255, b1 = (pal[1] >> 16) & 255;
    if (c0 > c1) {
        pal[2] = rgba((2 * r0 + r1) / 3, (2 * g0 + g1) / 3, (2 * b0 + b1) / 3, 255);
        pal[3] = rgba((r0 + 2 * r1) / 3, (g0 + 2 * g1) / 3, (b0 + 2 * b1) / 3, 255);
    } else {
        pal[2] = rgba((r0 + r1) / 2, (g0 + g1) / 2, (b0 + b1) / 2, 255);
        pal[3] = rgba((r0 + r1) / 2, (g0 + g1) / 2, (b0 + b1) / 2, 0);
    }
    int st = s_shift > 2 ? 1 : 1 << s_shift;     /* only those PUT keeps */
    for (int y = 0; y < 4; y += st) {
        uint8_t bits = s[4 + y];
        for (int x = 0; x < 4; x += st) {
            int px = x0 + x, py = y0 + y;
            if (px < w && py < h)
                PUT(dst, stride, px, py, pal[(bits >> (6 - 2 * x)) & 3]);
        }
    }
}

static void decode(const uint8_t *src, uint32_t fmt, int w, int h, uint32_t tlut, uint32_t *dst)
{
    int bw, bh, bytes;
    block_dims(fmt, &bw, &bh, &bytes);
    int st = s_shift > 2 ? 1 : 1 << s_shift;     /* of a large one, only the pixels PUT keeps */
    for (int by = 0; by < h; by += bh) {
        for (int bx = 0; bx < w; bx += bw) {
            const uint8_t *b = src;
            src += bytes;
            if (fmt == 14) {                            /* CMPR: 2x2 DXT1 sub-blocks */
                for (int k = 0; k < 4; k++)
                    decode_cmpr_sub(b + k * 8, dst, w, bx + (k & 1) * 4, by + (k >> 1) * 4, w, h);
                continue;
            }
            for (int y = 0; y < bh; y += st) {
                for (int x = 0; x < bw; x += st) {
                    int px = bx + x, py = by + y, i = y * bw + x;
                    uint32_t c;
                    switch (fmt) {
                    case 0: { uint32_t v = (b[i / 2] >> ((i & 1) ? 0 : 4)) & 15; v *= 17; c = rgba(v, v, v, v); break; }
                    case 1: c = rgba(b[i], b[i], b[i], b[i]); break;
                    case 2: { uint32_t a = (b[i] >> 4) * 17, l = (b[i] & 15) * 17; c = rgba(l, l, l, a); break; }
                    case 3: c = from_ia8((uint16_t)(b[2 * i] << 8 | b[2 * i + 1])); break;
                    case 4: c = from565((uint16_t)(b[2 * i] << 8 | b[2 * i + 1])); break;
                    case 5: c = from5a3((uint16_t)(b[2 * i] << 8 | b[2 * i + 1])); break;
                    case 6: c = rgba(b[2 * i + 1], b[32 + 2 * i], b[32 + 2 * i + 1], b[2 * i]); break;
                    case 8: c = tlut_color(tlut, (b[i / 2] >> ((i & 1) ? 0 : 4)) & 15); break;
                    case 9: c = tlut_color(tlut, b[i]); break;
                    case 10: c = tlut_color(tlut, ((b[2 * i] << 8 | b[2 * i + 1]) & 0x3FFF)); break;
                    default: c = rgba(255, 0, 255, 255); break;
                    }
                    if (px < w && py < h)
                        PUT(dst, w, px, py, c);
                }
            }
        }
    }
}

static uint32_t data_size(uint32_t fmt, int w, int h)
{
    int bw, bh, bytes;
    block_dims(fmt, &bw, &bh, &bytes);
    return (uint32_t)(((w + bw - 1) / bw) * ((h + bh - 1) / bh) * bytes);
}

/* Hashes every byte: games animate tiles by rewriting a few blocks of a big
 * tileset texture (? blocks, coins), which a sampled hash misses. Four
 * independent lanes over 32-byte steps keep a full pass cheap. */
static uint32_t hash(const uint8_t *p, uint32_t n)
{
#ifdef __3DS__
    /* the same idea in what the ARM11 multiplies in one go */
    uint32_t a = n * 0x9E3779B1u, b = ~a, j = 0;
    for (; j + 32 <= n; j += 32) {
        uint32_t w[8];
        __builtin_prefetch(p + j + 64);
        memcpy(w, p + j, 32);
        a = (a ^ w[0]) * 0x9E3779B1u; b = (b ^ w[1]) * 0x85EBCA77u;
        a = (a ^ w[2]) * 0x9E3779B1u; b = (b ^ w[3]) * 0x85EBCA77u;
        a ^= a >> 15; b ^= b >> 15;
        a = (a ^ w[4]) * 0x9E3779B1u; b = (b ^ w[5]) * 0x85EBCA77u;
        a = (a ^ w[6]) * 0x9E3779B1u; b = (b ^ w[7]) * 0x85EBCA77u;
        a ^= a >> 15; b ^= b >> 15;
    }
    for (; j < n; j++)
        a = (a ^ p[j]) * 0x9E3779B1u;
    a ^= (b << 13 | b >> 19) * 5;
    return a ^ a >> 16;
#endif
    const uint64_t k = 0x9E3779B97F4A7C15ull;
    uint64_t h0 = n, h1 = k, h2 = ~k, h3 = n * k;
    uint32_t i = 0;
    for (; i + 32 <= n; i += 32) {
        uint64_t w[4];
        memcpy(w, p + i, 32);
        h0 = (h0 ^ w[0]) * k; h0 ^= h0 >> 31;
        h1 = (h1 ^ w[1]) * k; h1 ^= h1 >> 31;
        h2 = (h2 ^ w[2]) * k; h2 ^= h2 >> 31;
        h3 = (h3 ^ w[3]) * k; h3 ^= h3 >> 31;
    }
    for (; i < n; i++)
        h0 = (h0 ^ p[i]) * k;
    uint64_t h = h0 ^ (h1 * 3) ^ (h2 * 5) ^ (h3 * 7);
    h ^= h >> 33;
    return (uint32_t)(h ^ (h >> 32));
}

/* Set-associative cache (SETS x WAYS) keyed by identity (address, format,
 * size, palette); the content hash is re-checked at most once per generation.
 * The generation advances every frame and whenever an EFB copy or TLUT load
 * may have changed texture memory.
 *
 * Backends may still read a replaced texture's pixels from draws queued in
 * the previous frame, so old buffers are freed two frames later. */
#define SETS 1024
#define WAYS 8
#ifdef __3DS__
#define BUDGET (1u << 20)       /* see gx_texture_drop */
#else
#define BUDGET (512u << 20)
#endif

static uint32_t s_generation = 1;

typedef struct {
    GXTexture tex;
    uint32_t ident, content, verified_gen, bytes;
    uint32_t data;           /* hash of the texels alone, content adds the palette */
    uint32_t seen;           /* s_wr_gen when it was taken */
    uint32_t *part, nparts;  /* of a large one: the hash of each page of it */
} Entry;
static Entry s_entries[SETS][WAYS];
static size_t s_bytes;

/* Which guest memory has been written since a texture was last read? Hashing
 * every texture of every frame to find out was the dearest single thing the
 * graphics thread did (49 ms of a 170 ms frame at 268 MHz, and worse on a
 * console, where all of it comes from uncached memory). Hardware only sees a
 * CPU write once its cache line is flushed, so the game says so: DCStoreRange
 * and friends, the locked cache's DMA and disc reads all end up here. Written
 * by the guest thread, read by the graphics thread. */
#define WR_SHIFT 13
static uint32_t s_wr[GUEST_RAM >> WR_SHIFT];
static volatile uint32_t s_wr_gen = 1;

static int wr_range(uint32_t addr, uint32_t len, uint32_t *a, uint32_t *b)
{
    uint32_t p = addr & 0x3FFFFFFFu, end = GUEST_RAM;
    if (p >= end || !len)
        return 0;
    if (len > end - p)
        len = end - p;
    *a = p >> WR_SHIFT;
    *b = (p + len - 1) >> WR_SHIFT;
    return 1;
}

void gx_mem_written(uint32_t addr, uint32_t len)
{
#ifdef RT_GXCAP
    void gxcap_written(uint32_t addr, uint32_t len);
    gxcap_written(addr, len);
#endif
    uint32_t a, b, g = s_wr_gen + 1;
    if (!wr_range(addr, len, &a, &b))
        return;
    for (; a <= b; a++)
        s_wr[a] = g;
#ifdef __3DS__
    __sync_synchronize();
#endif
    s_wr_gen = g;
}

static int wr_since(uint32_t addr, uint32_t len, uint32_t seen)
{
    uint32_t a, b;
    if (!wr_range(addr, len, &a, &b))
        return 1;
    for (; a <= b; a++)
        if ((int32_t)(s_wr[a] - seen) > 0)
            return 1;
    return 0;
}

/* pixels already uploaded and freed: the entry still answers "same texture?" */
static uint32_t s_dropped_px;
#define DROPPED (&s_dropped_px)

static struct { void *p; uint32_t frame; } *s_retired;
static uint32_t s_nretired, s_retired_cap;

#ifdef RT_LAZY_RAM
/* Old 3DS: a course load leaves no 256 KiB in one piece on the heap for a few
 * seconds, and its blocks and ground stayed white. The pixels only live until
 * the backend has its copy, so one buffer kept aside decodes all of them. */
#ifdef _MSC_VER
__declspec(align(16))
#endif
static uint8_t s_reserve[256 * 256 * 4]
#ifndef _MSC_VER
    __attribute__((aligned(16)))
#endif
    ;
static int s_reserve_used;

static void *pix_alloc(uint32_t n)
{
    void *p = malloc(n);
    if (!p && !s_reserve_used && n <= sizeof s_reserve) {
        s_reserve_used = 1;
        p = s_reserve;
    }
#ifdef __3DS__
    if (!p && !g_old3ds)
        p = linearAlloc(n);              /* the heap is small, a New 3DS has room there */
#endif
    return p;
}

static void pix_free(void *p)
{
    if (p == s_reserve)
        s_reserve_used = 0;
#ifdef __3DS__
    else if ((uintptr_t)p >= OS_FCRAM_VADDR || ((uintptr_t)p >= OS_OLD_FCRAM_VADDR && (uintptr_t)p < OS_OLD_FCRAM_VADDR + OS_OLD_FCRAM_SIZE))
        linearFree(p);
#endif
    else
        free(p);
}
#else
#define pix_alloc malloc
#define pix_free free
#endif

static void retire(Entry *e)
{
    if (!e->tex.rgba)
        return;
    if (e->tex.rgba == DROPPED) {
        e->tex.rgba = NULL;
        e->ident = 0;
        return;
    }
    if (s_nretired == s_retired_cap) {
        s_retired_cap = s_retired_cap ? s_retired_cap * 2 : 256;
        s_retired = realloc(s_retired, s_retired_cap * sizeof *s_retired);
    }
    s_retired[s_nretired].p = e->tex.rgba;
    s_retired[s_nretired].frame = s_frame;
    s_nretired++;
    s_bytes -= e->bytes;
    e->tex.rgba = NULL;
    e->ident = 0;
    e->bytes = 0;
}

static void evict_to_budget(void)
{
    /* oldest first: textures unused for a while, then anything not used this frame */
    static const uint32_t ages[] = {600, 120, 10, 1};
    for (int k = 0; k < 4 && s_bytes > BUDGET; k++)
        for (int s = 0; s < SETS && s_bytes > BUDGET; s++)
            for (int w = 0; w < WAYS; w++) {
                Entry *e = &s_entries[s][w];
                if (e->tex.rgba && e->tex.rgba != DROPPED && e->tex.last_use + ages[k] <= s_frame)
                    retire(e);
            }
}

/* The backend has its own copy of this texture: free the pixels, keep the key. */
void gx_texture_drop(const GXTexture *t)
{
    Entry *e = (Entry *)t;             /* tex is the first member */
    if (!e->tex.rgba || e->tex.rgba == DROPPED)
        return;
    uint32_t ident = e->ident;
#ifdef RT_LAZY_RAM
    if ((void *)e->tex.rgba == s_reserve) {    /* wanted again by the next texture */
        s_bytes -= e->bytes;
        e->bytes = 0;
        s_reserve_used = 0;
    } else
#endif
    retire(e);
    e->ident = ident;
    e->tex.rgba = DROPPED;
    /* a scene load uploads megabytes in one frame: do not wait for the frame
     * to end, only keep what the draw being set up may still read (8 units) */
    while (s_nretired > 8) {
        pix_free(s_retired[0].p);
        memmove(s_retired, s_retired + 1, --s_nretired * sizeof *s_retired);
    }
}

uint32_t gx_wr_gen(void) { return s_wr_gen; }
int gx_written_since(uint32_t addr, uint32_t len, uint32_t seen) { return wr_since(addr, len, seen); }
uint32_t gx_hash(const uint8_t *p, uint32_t n) { return hash(p, n); }

static const GXTexture *get_texture(int unit, int pixels);
const GXTexture *gx_get_texture(int unit) { return get_texture(unit, 1); }
/* same, but the pixels may be gone: only key and size are valid */
const GXTexture *gx_get_texture_key(int unit) { return get_texture(unit, 0); }

#ifdef __3DS__
/* The sheet a course's blocks are on is 2 MiB, and a corner of it is rewritten
 * every frame for the coins and question blocks. So large textures are hashed
 * by the page: only those written to are read again, and each every 128th
 * frame, should a write ever go unannounced. */
#define PART (1u << WR_SHIFT)
#define PARTS_MAX 520
static uint32_t s_parts[PARTS_MAX], s_nparts;    /* of the texture just hashed */

static uint32_t hash_parts(const Entry *e, uint32_t addr, const uint8_t *src, uint32_t size)
{
    uint32_t end = addr + size, p = addr, h = size, turn = s_frame + (e ? (uint32_t)(e - s_entries[0]) : 0);
    s_nparts = ((end - 1) >> WR_SHIFT) - (addr >> WR_SHIFT) + 1;
    int have = e && e->part && e->nparts == s_nparts;
    for (uint32_t i = 0; i < s_nparts; i++) {
        uint32_t next = (p & ~(PART - 1)) + PART, n = (next < end ? next : end) - p;
        if (have && ((turn + i) & 127) && !wr_since(p, n, e->seen))
            s_parts[i] = e->part[i];
        else
            s_parts[i] = hash(src + (p - addr), n);
        h = ((h << 7 | h >> 25) ^ s_parts[i]) * 0x9E3779B1u;
        p = next;
    }
    return h ^ h >> 16;
}

static void keep_parts(Entry *e)
{
    if (e->nparts != s_nparts) {
        free(e->part);
        e->part = s_nparts ? malloc(s_nparts * 4) : NULL;
        e->nparts = e->part ? s_nparts : 0;
    }
    if (e->nparts)
        memcpy(e->part, s_parts, s_nparts * 4);
}
#endif

static const GXTexture *get_texture(int unit, int pixels)
{
    uint32_t img0 = g_gx.bp[BP_TX_IMAGE0(unit)];
    uint32_t addr = (g_gx.bp[BP_TX_IMAGE3(unit)] & 0xFFFFFF) << 5;
    uint32_t tlut = g_gx.bp[BP_TX_TLUT(unit)];
    int w = (int)BITS(img0, 0, 10) + 1, h = (int)BITS(img0, 10, 10) + 1;
    uint32_t fmt = BITS(img0, 20, 4);
    if (!addr)
        return NULL;
    int paletted = fmt >= 8 && fmt <= 10;
    uint32_t ident = addr ^ (fmt << 28) ^ ((uint32_t)w << 16) ^ (uint32_t)h ^ (paletted ? tlut * 2654435761u : 0);
    if (!ident)
        ident = 1;
    Entry *set = s_entries[(ident * 2654435761u) >> 22];   /* 1024 sets */
    Entry *e = NULL;
    for (int i = 0; i < WAYS; i++)
        if (set[i].ident == ident && set[i].tex.rgba) {
            e = &set[i];
            break;
        }
    int usable = e && (!pixels || e->tex.rgba != DROPPED);
    if (usable && e->verified_gen == s_generation) {
        e->tex.last_use = s_frame;
        return &e->tex;
    }
    uint32_t size = data_size(fmt, w, h);
#ifdef RT_LAZY_RAM
    /* an EFB copy buffer whose copy is gone, or a stale pointer */
    static const uint8_t zeros[256];
    int blank = !gram_backed(addr | 0x80000000u) || !gram_backed((addr + size - 1) | 0x80000000u);
    if (blank) {                       /* it would read as zeros: 8x8 of them do */
        w = h = 8;
        size = data_size(fmt, w, h);
    }
    const uint8_t *src = blank ? zeros : guest_ptr(addr | 0x80000000u);
#else
    const uint8_t *src = guest_ptr(addr | 0x80000000u);
#endif
    uint32_t seen = s_wr_gen, data;
#ifdef __3DS__
    /* not written since: the same texels. Each texture is still read again
     * every 128th frame, should a write ever go unannounced. */
    static int track = -1;
    if (track < 0)
        track = !rt_debug_flag("hash_textures");
    s_nparts = 0;
    if (track && !blank && size >= 4 * PART && size <= (PARTS_MAX - 2) * PART)
        data = hash_parts(e, addr, src, size);
    else if (track && usable && !blank && ((s_frame + (uint32_t)(e - s_entries[0])) & 127) &&
        !wr_since(addr, size, e->seen))
        data = e->data;
    else
#endif
    data = hash(src, size);
    uint32_t content = data;
    if (paletted)
        content ^= hash(g_gx.tmem_tlut + ((tlut & 0x3FF) << 9), fmt == 8 ? 32 : 512) * 31;
    if (usable && e->content == content) {
#ifdef __3DS__
        keep_parts(e);
#endif
        e->seen = seen;
        e->data = data;
        e->verified_gen = s_generation;
        e->tex.last_use = s_frame;
        return &e->tex;
    }
    if (!e) {
        /* empty way, else the least recently used one */
        e = &set[0];
        for (int i = 0; i < WAYS; i++) {
            if (!set[i].tex.rgba) {
                e = &set[i];
                break;
            }
            if (set[i].tex.last_use < e->tex.last_use)
                e = &set[i];
        }
    }
    /* soft renderer: queued draws reference the slot itself */
    if (e->tex.rgba)
        gfx_texture_will_change();
    retire(e);
    /* the 3DS shows 400x240: textures of more texels than 512x512 are kept at
     * half size (memory, decode and upload time); GX coordinates are normalized,
     * so this is free. The texels count, not the sides: the letters of the game
     * are a sheet of 64x1024, and a quarter of each side of it cannot be read. */
    int shift = 0;
#ifdef __3DS__
    const int limit = g_old3ds ? 256 : 512;    /* a quarter of the memory */
    while ((w >> shift) * (h >> shift) > limit * limit || (w >> shift) > 1024 || (h >> shift) > 1024)
        shift++;
#endif
    int dw = (w + (1 << shift) - 1) >> shift, dh = (h + (1 << shift) - 1) >> shift;
    e->bytes = (uint32_t)dw * dh * 4;
    e->tex.rgba = pix_alloc(e->bytes);
    if (!e->tex.rgba) {
        /* out of host memory: drop everything not drawn this frame and retry */
        static int warned;
        if (!warned++)
            rt_log("gx: out of memory for a %dx%d texture (cache %lu KiB)", w, h, (unsigned long)(s_bytes >> 10));
        for (int s = 0; s < SETS; s++)
            for (int k = 0; k < WAYS; k++)
                if (s_entries[s][k].tex.rgba && s_entries[s][k].tex.rgba != DROPPED && s_entries[s][k].tex.last_use != s_frame)
                    retire(&s_entries[s][k]);
        for (uint32_t i = 0; i < s_nretired; i++)
            pix_free(s_retired[i].p);
        s_nretired = 0;
        e->tex.rgba = pix_alloc(e->bytes);
        if (!e->tex.rgba) {
            e->bytes = 0;
            e->ident = 0;
            return NULL;
        }
    }
    e->tex.key = ident ^ content;
    e->tex.width = (uint16_t)dw;
    e->tex.height = (uint16_t)dh;
    e->tex.last_use = s_frame;
    e->ident = ident;
#ifdef __3DS__
    keep_parts(e);
#endif
    e->content = content;
    e->data = data;
    e->seen = seen;
    e->verified_gen = s_generation;
    s_bytes += e->bytes;
    s_shift = shift;
    PROF_BEGIN(dec);
    decode(src, fmt, w, h, tlut, e->tex.rgba);
    PROF_END(dec, PROF_TEX);
    s_shift = 0;
    return &e->tex;
}

void gx_texture_invalidate(void) { s_generation++; }
uint32_t gx_texture_gen(void) { return (uint32_t)s_generation; }

void gx_texture_frame(void)
{
    s_frame++;
    s_generation++;
    uint32_t keep = 0;
    for (uint32_t i = 0; i < s_nretired; i++) {
        if (s_retired[i].frame + 2 <= s_frame)
            pix_free(s_retired[i].p);
        else
            s_retired[keep++] = s_retired[i];
    }
    s_nretired = keep;
    if (s_bytes > BUDGET)
        evict_to_budget();
}
