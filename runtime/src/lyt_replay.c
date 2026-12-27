/* The flat pictures, drawn by repetition.
 *
 * The counters over a course, the score, the map's frame and the menus are
 * layouts of nw4r::lyt. For every pane the library goes through the material
 * again, colour by colour and stage by stage, and sends the graphics processor
 * the same bytes as for the picture before: 5 ms of an Old 3DS's 50 in a
 * course and 10 on the map. What it sends only depends on the panes, on their
 * materials and on what the graphics library remembers of its registers. So:
 * a sum is made over all of that, and when it is the sum of the last time, the
 * bytes of the last time are sent again and the library's registers are set to
 * what they were afterwards. Registers that something else has left otherwise
 * than before the last time, the models mostly, are first set back, on the
 * processor too. A pane that changes changes the sum, and the layout is drawn
 * the way it always was. "lyt_always" turns this off.
 *
 * Texts with commands in them go through a processor with a memory of its own,
 * which is treated the way the registers are. Panes of a kind that is not
 * known here are never repeated.
 */
#include <stdlib.h>
#include <string.h>
#include "runtime.h"
#include "guest_ram.h"
#include "ppc_funcs.h"
#include "lyt_replay.h"

#define VT_PANE     0x8034F7F0u
#define VT_PICTURE  0x8034F8B8u
#define VT_TEXTBOX  0x8034F930u
#define VT_WINDOW   0x8034F9F4u
#define VT_BOUNDING 0x8034FA80u
#define VT_MATERIAL 0x8034FB38u
#define GX_STATE    0x8042E188u           /* where the graphics library's registers are */
#define GX_WORDS    384u
#define TAG_WORDS   50u                   /* the game's TagProcessor_c */

typedef struct {
    uint32_t obj, seen;                   /* the layout; the picture it was last drawn in */
    uint32_t a, b;                        /* the sum of the last time */
    uint32_t n, room;                     /* bytes sent then, 0: not kept */
    uint8_t *sent;
    uint32_t tag_after[TAG_WORDS];
    uint32_t before[GX_WORDS], after[GX_WORDS];
} Kept;

/* ---- the sum */
typedef struct { uint32_t a, b; int ok; uint32_t tags; } Sum;

static inline void add(Sum *s, uint32_t w)
{
    s->a = (s->a ^ w) * 0x01000193u;
    s->b = (s->b << 7 | s->b >> 25) + (w ^ s->a >> 15);
}

static void words(Sum *s, uint32_t at, uint32_t n)
{
    const uint32_t *p = (const uint32_t *)(const void *)host_ptr(at);
    while (n--)
        add(s, *p++);
}

static void material(Sum *s, uint32_t m)
{
    if (!m || ld32(m) != VT_MATERIAL) {
        s->ok &= !m;
        return;
    }
    words(s, m + 16, 13);                 /* colours, how many of what, where */
    uint32_t x = ld32(m + 56), y = ld32(m + 60);
    uint32_t bytes = 28 * (x >> 28) + 20 * (x >> 24 & 15) + 4 * (x >> 20 & 15) + 20 * (x >> 18 & 3) +
                     4 * (x >> 15 & 7) + 16 * (y >> 9 & 31) +
                     4 * ((x >> 14 & 1) + (x >> 8 & 1) + (x >> 7 & 1) + (x >> 6 & 1) + (x >> 5 & 1));
    if (bytes)
        words(s, ld32(m + 64), bytes / 4);
}

static void pane(Sum *s, uint32_t p)
{
    uint32_t vt = ld32(p), flags = ld32(p + 184);
    if (!(flags & 1))                     /* +187: not drawn, nor what hangs on it */
        return;
    add(s, p);
    if (vt == VT_PICTURE || vt == VT_TEXTBOX || vt == VT_WINDOW) {
        add(s, flags);                    /* transparency, origin */
        words(s, p + 76, 2);              /* size */
        words(s, p + 132, 12);            /* place */
        material(s, ld32(p + 40));
        if (vt == VT_PICTURE) {
            words(s, p + 216, 6);
            uint32_t n = ld8(p + 233);
            if (n)
                words(s, ld32(p + 236), n * 8);
        } else if (vt == VT_WINDOW) {     /* its middle, then a frame of 1, 4 or 8 pieces */
            words(s, p + 216, 12);
            uint32_t n = ld8(p + 249), pieces = ld8(p + 260), f = ld32(p + 256);
            if (n)
                words(s, ld32(p + 252), n * 8);
            for (uint32_t i = 0; i < pieces; i++) {
                add(s, ld8(f + 8 * i));
                material(s, ld32(f + 8 * i + 4));
            }
        } else {
            uint32_t text = ld32(p + 216), n = ld16(p + 254);
            words(s, p + 216, 12);
            for (uint32_t i = 0; text && i < n; i++) {
                uint32_t ch = ld16(text + 2 * i);
                if (ch == 11) {
                    uint32_t t = ld32(p + 248);
                    if (!t || (s->tags && s->tags != t))
                        s->ok = 0;
                    s->tags = t;
                }
                add(s, ch);
            }
        }
    } else if (vt != VT_PANE && vt != VT_BOUNDING) {
        s->ok = 0;
    }
    uint32_t head = p + 20;
    for (uint32_t l = ld32(head); l != head && s->ok; l = ld32(l))
        pane(s, l - 4);
}

/* ---- */
#define KEPT 40
#define ROOM_ALL (192u << 10)             /* a course takes 30 KB */
static Kept *s_kept[KEPT];
static uint32_t s_room;

static void let_go(Kept *k)
{
    s_room -= k->room;
    free(k->sent);
    k->sent = NULL;
    k->room = k->n = 0;
}

/* room for n bytes, if need be that of what has not been seen for longest */
static int make_room(Kept *k, uint32_t n)
{
    if (n <= k->room)
        return 1;
    let_go(k);
    while (s_room + n > ROOM_ALL) {
        Kept *old = NULL;
        for (int i = 0; i < KEPT; i++)
            if (s_kept[i] && s_kept[i]->room &&
                (!old || g_paint_no - s_kept[i]->seen > g_paint_no - old->seen))
                old = s_kept[i];
        if (!old)
            return 0;
        let_go(old);
    }
    k->sent = malloc(n);
    if (!k->sent)
        return 0;
    k->room = n;
    s_room += n;
    return 1;
}

static Kept *kept_of(uint32_t obj)
{
    int free_one = -1, oldest = 0;
    for (int i = 0; i < KEPT; i++) {
        if (!s_kept[i]) {
            if (free_one < 0)
                free_one = i;
            continue;
        }
        if (s_kept[i]->obj == obj)
            return s_kept[i];
        if (!s_kept[oldest] || g_paint_no - s_kept[i]->seen > g_paint_no - s_kept[oldest]->seen)
            oldest = i;
    }
    if (free_one >= 0) {
        s_kept[free_one] = calloc(1, sizeof(Kept));
        if (s_kept[free_one])
            s_kept[free_one]->obj = obj;
        return s_kept[free_one];
    }
    s_kept[oldest]->obj = obj;
    s_kept[oldest]->n = 0;
    s_kept[oldest]->a = s_kept[oldest]->b = 0;
    return s_kept[oldest];
}

/* ---- the graphics library's registers
 *
 * Its words by their place: a register of the blending half as it was sent, or
 * one that is only sent before the next draw, by a function of the library
 * that looks at the bits of word 1532. */
#define DIRTY   383u
#define VATS    382u
#define SKIP_A  140u                      /* 560..: where pictures are copied to, */
#define SKIP_B  149u                      /* ..592: no layout reads or writes these */

/* what to do for a word that differs: the bits to set, 1 to send it as it is,
 * 2 for nothing, 0 when it is not known */
static uint32_t late(unsigned i)
{
    if (i == 0 || (i >= 345 && i < 382))
        return 2;
    if (i == 5 || i == 6 || i == 328 || i == 329)
        return 1u << 3;
    if (i >= 7 && i < 31)
        return 1u << 4;
    if (i == 31 || (i >= 66 && i < 93) || (i >= 94 && i < SKIP_A))
        return 1;
    if (i == 32 || i == 33)
        return 1u << 26;
    if (i >= 42 && i < 50)
        return 0x100u << (i - 42);
    if (i >= 50 && i < 66)
        return 0x10000u << ((i - 50) & 7);
    if (i == 149)
        return 1u << 2 | 1u << 24 | 1u << 25;
    if (i >= 330 && i < 337)
        return 1u << 27;
    if (i >= 337 && i < 345)
        return 1u << 28;
    return 0;
}

static void flush(PPCContext *c)
{
    static PPCContext keep;
    keep = *c;
    f_801C52F0(c);                        /* __GXSetDirtyState */
    *c = keep;
}

/* 0: they cannot be brought there */
static int bring_to(PPCContext *c, uint32_t *gx, const uint32_t *to)
{
    if (gx[DIRTY])
        flush(c);
    if (!memcmp(gx, to, GX_WORDS * 4))
        return 1;
    for (unsigned i = 0; i < GX_WORDS; i++)
        if (gx[i] != to[i] && !(i >= SKIP_A && i < SKIP_B) && !late(i))
            return 0;
    uint32_t bits = 0, formats = 0;
    for (unsigned i = 0; i < GX_WORDS; i++) {
        if (gx[i] == to[i] || (i >= SKIP_A && i < SKIP_B))
            continue;
        uint32_t what = late(i);
        gx[i] = to[i];
        if (what == 1) {
            gx_fifo_write8(0x61);
            gx_fifo_write32(bswap32(to[i]));
        } else if (what != 2) {
            bits |= what;
            if (what == 1u << 4)
                formats |= 1u << ((i - 7) & 7);
        }
    }
    if (bits) {
        gx[VATS] |= bswap32(formats);
        gx[DIRTY] = bswap32(bits);
        flush(c);
    }
    gx[0] = to[0];
    return 1;
}

static void registers_after(uint32_t *gx, const uint32_t *after)
{
    memcpy(gx, after, SKIP_A * 4);
    memcpy(gx + SKIP_B, after + SKIP_B, (GX_WORDS - SKIP_B) * 4);
}

/* EGG/m2d's layout object: +16 the library's layout (+32 its first pane), +48
 * how to draw it, to +160 */
void lyt_draw(PPCContext *c, void (*orig)(PPCContext *))
{
    static int off = -1;
    if (off < 0)
        off = rt_debug_flag("lyt_always");
    uint32_t o = c->r[3], root = ld32(o + 32);
    Kept *k;
    if (off || !root || !(k = kept_of(o))) {
        orig(c);
        return;
    }
    k->seen = g_paint_no;
    Sum s = {0x811C9DC5u, root, 1, 0};
    words(&s, o + 16, 36);
    add(&s, ld8(o + 160));
    pane(&s, root);
    if (s.tags)
        words(&s, s.tags, TAG_WORDS);
    if (!s.ok) {
        k->a = k->b = 0;
        k->n = 0;
        orig(c);
        return;
    }
    uint32_t *gx = (uint32_t *)(void *)host_ptr(ld32(GX_STATE));
    int same = k->a == s.a && k->b == s.b;
    if (same && k->n && bring_to(c, gx, k->before)) {
        gx_fifo_write_block(k->sent, k->n);
        registers_after(gx, k->after);
        if (s.tags)
            memcpy(host_ptr(s.tags), k->tag_after, sizeof k->tag_after);
        return;
    }
    k->a = s.a;
    k->b = s.b;
    k->n = 0;
    if (!same) {                          /* the first time with these panes: they may be moving */
        orig(c);
        return;
    }
    if (gx[DIRTY])
        flush(c);
    memcpy(k->before, gx, sizeof k->before);
    uint32_t from = gx_fifo_mark();
    orig(c);
    uint32_t n = gx_fifo_since(from, NULL, 0);
    if (!n || n > 65536 || !make_room(k, n))
        return;
    gx_fifo_since(from, k->sent, n);
    memcpy(k->after, gx, sizeof k->after);
    if (s.tags)
        memcpy(k->tag_after, host_ptr(s.tags), sizeof k->tag_after);
    k->n = n;
}
