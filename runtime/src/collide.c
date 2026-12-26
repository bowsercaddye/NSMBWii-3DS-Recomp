/* Who touches whom.
 *
 * Every step the game holds each thing that can be touched against each other
 * one: with 40 of them in a course that is 780 pairs, and each goes through a
 * function of 150 instructions to find that the two are nowhere near. Here a
 * pair is looked at in a few instructions, and only one that may touch goes
 * through the game's own function, in the game's own order: what happens is
 * the same to the last bit (tools/compare_runs.py). (SonWauWau's port to the
 * New 3DS has the collisions in native code, which is where the idea is from.)
 *
 * A thing (dCc_c): +4 its actor, +8 a friend it never touches, +16 the next in
 * the list, +28 +32 the centre from the actor's, +36 +40 half its width and
 * height, +44 what it is (a number), +48 what it can touch (bits), +158 its
 * shape, +159 (bits, one has to be the same) and +160 where it is, +161 bit 1
 * not now. */
#include <math.h>
#include "runtime.h"
#include "guest_ram.h"
#include "ppc_context.h"

#define FIRST_THING   (0x8042F680u - 22560)
#define NEXT          16
#define MOST          192
#define SQUARES       0x80310DB0u          /* the function for two boxes: */
#define PLAIN         0x8008CBA0u          /* this, or another in a course that goes round */

void f_8008C6E0(PPCContext *c);           /* one pair: r3 r4, r5 1 */

typedef struct {
    uint32_t at, actor, other, is, touches;
    float x, y, w, h;
    uint8_t shape, where, layer, off;
} Thing;

static float getf(uint32_t a) { return (float)ldf32(a); }

static int s_round;                       /* x means little: ask the game */

static void look(Thing *t, uint32_t a)
{
    uint32_t type = ld8(a + 44);
    t->at = a;
    t->actor = ld32(a + 4);
    t->other = ld32(a + 8);
    t->is = type & 0x20 ? 0 : 1u << (type & 31);
    t->touches = ld32(a + 48);
    t->shape = ld8(a + 158);
    t->where = ld8(a + 159);
    t->layer = ld8(a + 160);
    t->off = ld8(a + 161) & 2;
    t->x = getf(a + 28) + getf(t->actor + 172);
    t->y = getf(a + 32) + getf(t->actor + 176);
    t->w = getf(a + 36);
    t->h = getf(a + 40);
    if (t->shape) {                       /* a circle is as high as it is wide; the rest: ask the game */
        t->w = t->shape == 1 ? fmaxf(t->w, t->h) + 1.0f : INFINITY;
        t->h = t->w;
    }
    if (s_round)
        t->w = INFINITY;
}

/* 0: the game's function would do nothing with these two */
static inline int may_touch(const Thing *a, const Thing *b)
{
    return (a->touches & b->is) && (b->touches & a->is) && a->layer == b->layer && (a->where & b->where) &&
           fabsf(a->x - b->x) < a->w + b->w && fabsf(a->y - b->y) < a->h + b->h &&
           !(a->off | b->off) && a->actor != b->actor && b->actor != a->other && a->actor != b->other;
}

static void touch(PPCContext *c, uint32_t a, uint32_t b)
{
    c->r[3] = a;
    c->r[4] = b;
    c->r[5] = 1;
    f_8008C6E0(c);
}

/* 8008C9E0: all of them */
void hle_Collisions(PPCContext *c)
{
    static Thing t[MOST];
    uint32_t a = ld32(FIRST_THING);
    s_round = ld32(SQUARES) != PLAIN;
    while (a) {
        int n = 0;
        uint32_t p = a;
        for (; p && n < MOST; p = ld32(p + NEXT))
            look(&t[n++], p);
        if (p) {                          /* more than there is room for: one by one */
            for (; a; a = ld32(a + NEXT))
                for (p = ld32(a + NEXT); p; p = ld32(p + NEXT))
                    touch(c, a, p);
            return;
        }
        a = 0;
        for (int i = 0; i < n && !a; i++)
            for (int k = i + 1; k < n; k++)
                if (may_touch(&t[i], &t[k])) {
                    /* what the two do about it may change anything: the rest of
                     * this one's pairs as they are now, then a new look */
                    a = t[i].at;
                    for (p = t[k].at; p; p = ld32(p + NEXT)) {
                        Thing x, y;
                        look(&x, a);
                        look(&y, p);
                        if (may_touch(&x, &y))
                            touch(c, a, p);
                    }
                    a = ld32(a + NEXT);
                    if (!a)
                        return;
                    break;
                }
    }
}
