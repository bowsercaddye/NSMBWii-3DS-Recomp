/* Pictures the game draws for its textures, kept instead of drawn anew.
 *
 * For every picture of a course the game draws two coins, a yellow and a blue
 * one, as models into 32x32 textures, for all the coins that stand still. Then
 * it draws those and the other animated blocks into the tileset, one by one:
 * eight copies out of the screen buffer, and a hundred strips of coin. But a
 * coin turns once in 64 steps and looks the same the next time round, and the
 * other blocks change every few steps.
 *
 * Here the renderer keeps a texture for each of 32 angles of a coin
 * (gfx_c3d.c), and a coin at an angle seen before is a matter of saying which
 * one it is; a block is drawn when it changes. The switch "coins_always" turns
 * this off. (SonWauWau's port to the New 3DS reuses its coins: the idea is
 * from there.)
 *
 * What the renderer is to do goes with the rest of the graphics commands, in a
 * register of the Wii's GPU that does nothing there (BP_COIN). */
#include "runtime.h"
#include "guest_ram.h"
#include "ppc_funcs.h"
#include "gx_state.h"

typedef void (*orig_t)(PPCContext *c);
void gx_fifo_write_block(const uint8_t *b, uint32_t n);
extern uint32_t g_paint_no;               /* hle_main.c */
void f_802D2F80(PPCContext *c);           /* GXSetAlphaUpdate, more or less */
void f_80087A40(PPCContext *c);           /* one block: node, tileset */
void f_8010AAA0(PPCContext *c);           /* before and after all of them */
void f_8010ACC0(PPCContext *c);

#define ANGLE   (0x8042F680u - 22526u)    /* of all coins, 64 of them in a turn */
#define ANGLES  32

static struct { uint32_t obj, dest, last, drawn, tag; } s_coin[2];

static int off(void)
{
#ifdef __3DS__
    static int v = -1;
    if (v < 0)
        v = rt_debug_flag("coins_always");
    return v;
#else
    return 1;                             /* only gfx_c3d.c knows the register */
#endif
}

static void bp(uint32_t reg, uint32_t v)
{
    uint8_t b[5] = {0x61, (uint8_t)reg, (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
    gx_fifo_write_block(b, sizeof b);
}

/* have the kept picture of a coin at dest: its own place, or a tileset 1024 wide */
static void put_coin(uint32_t dest, int coin, uint32_t tag, uint32_t stride)
{
    bp(BP_COIN, COIN_USE | (uint32_t)coin << 8 | tag);
    bp(BP_EFB_SIZE, 31 << 10 | 31);
    bp(BP_COPY_STRIDE, stride);
    bp(BP_COPY_DEST, dest >> 5);
    bp(BP_COPY_TRIGGER, 5 << 4);          /* RGB5A3, no clearing */
    bp(BP_COIN, 0);
}

/* 8008AC60(obj): draws the coin obj has (+36: 0 or 1) into its texture (+20) */
void lazy_CoinImage(PPCContext *c, orig_t orig)
{
    uint32_t obj = c->r[3], k = ld32(obj + 36);
    if (off() || k > 1) {
        orig(c);
        return;
    }
    uint32_t dest = (ld32(obj + 20) + 32) & 0x1FFFFFFFu, angle = ld16(ANGLE), tag = angle >> 11;
    if (s_coin[k].obj != obj || s_coin[k].dest != dest || g_paint_no - s_coin[k].last > 4)
        s_coin[k].drawn = 0;              /* another course: all of them anew */
    s_coin[k].obj = obj;
    s_coin[k].dest = dest;
    s_coin[k].last = g_paint_no;
    if (s_coin[k].drawn & g_coin_have[k] & 1u << tag) {
        if (tag != s_coin[k].tag)
            put_coin(dest, (int)k, tag, 8);
        c->r[3] = 0;
        f_802D2F80(c);
    } else {
        bp(BP_COIN, COIN_NEW | k << 8 | tag);
        st16(ANGLE, (uint16_t)(tag << 11));
        orig(c);
        st16(ANGLE, (uint16_t)angle);
        bp(BP_COIN, 0);
        s_coin[k].drawn |= 1u << tag;
    }
    s_coin[k].tag = tag;
}

/* 800878E0(obj): the animated blocks of the tileset at +36, a list at +52. A
 * node: +4 which block, +6 its picture. Blocks 30 and 62 are the yellow coin,
 * 47 the blue one. */
#define MOST 64
static struct { uint32_t node, shows; } s_block[MOST];

static int coin_of(uint32_t block)
{
    return block == 30 || block == 62 ? 0 : block == 47 ? 1 : -1;
}

void lazy_Blocks(PPCContext *c, orig_t orig)
{
    static uint32_t self, last, age, all, sets;
    uint32_t obj = c->r[3], set = ld32(obj + 36), n = 0, todo = 0;
    if (off()) {
        orig(c);
        return;
    }
    if (obj != self || g_paint_no - last > 4)
        age = 0;
    self = obj;
    last = g_paint_no;
    if (sets != g_tilesets) {             /* one came fresh from the game's memory */
        sets = g_tilesets;
        all = 4;
    }
    if (age++ < 8 || age % 32 == 0)
        all = all ? all : 1;
    for (uint32_t a = ld32(obj + 52); a; a = ld32(a), n++) {
        if (n == MOST) {
            orig(c);
            return;
        }
        int k = coin_of(ld16(a + 4));
        uint32_t shows = k < 0 ? ld8(a + 6) : s_coin[k].tag;
        if (k >= 0 && (!s_coin[k].drawn || g_paint_no - s_coin[k].last > 4))
            all = all ? all : 1;          /* no coin yet: as the game does */
        if (s_block[n].node != a || s_block[n].shows != shows)
            todo |= k < 0;
        else if (!all)
            continue;
        s_block[n].node = a | 1;          /* to do */
        s_block[n].shows = shows;
    }
    if (all) {
        orig(c);
    } else {
        if (todo)
            f_8010AAA0(c);
        n = 0;
        for (uint32_t a = ld32(obj + 52); a; a = ld32(a), n++) {
            uint32_t block = ld16(a + 4);
            int k = coin_of(block);
            if (!(s_block[n].node & 1))
                continue;
            if (k < 0) {
                c->r[3] = a;
                c->r[4] = set;
                f_80087A40(c);
            } else {
                put_coin((set & 0x1FFFFFFFu) + (((block & 31) + (block << 3 & 0x1F00)) << 8), k, s_coin[k].tag, 256);
            }
        }
        if (todo)
            f_8010ACC0(c);
    }
    if (all)
        all--;
    n = 0;
    for (uint32_t a = ld32(obj + 52); a; a = ld32(a), n++)
        s_block[n].node = a;
}
