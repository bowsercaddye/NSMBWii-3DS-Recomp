/* The scenery behind a course.
 *
 * It is a wall of 34 rows of 66 cells, most of them empty, and one actor for
 * the near and one for the far half. In every step each of them went through
 * all 2244 cells twice: once for the first one in the column the screen is at,
 * once for those on the screen, to place a model at each. The cells are 36 KB,
 * more than the 3DS's cache holds, and that was an eighth of its time in 1-1.
 *
 * The cells are written once, when the actor is made: from then on a list of
 * those in use serves for both. And both only place models, so they are left
 * out of the steps no picture follows. */
#include <math.h>
#include "runtime.h"
#include "guest_ram.h"
#include "ppc_funcs.h"

typedef void (*orig_t)(PPCContext *c);
extern int g_step_draws;                  /* hle_lazy.c */

#define TOC     0x80433080u
#define SDA     0x8042F680u
#define CAMERA  (SDA - 22656u)            /* +56 left, +60 top, +64 width, +68 height */
#define COLS    66u
#define ROWS    34u
#define EMPTY   9u

/* the actor */
#define CELLS   952u                      /* {x, y, z, kind} */
#define MODELS  964u                      /* [kind][9] */
#define EXTRA   1072u                     /* the model for one kind's cell in column 1.. */
#define EXTRA_KIND 1076u                  /* ..and which */
#define OFFSET  1152u
#define PARTS   1176u                     /* vec3[6], the first is where they are counted from */
#define SCALE   220u
#define HAS     1512u                     /* bits by kind: which parts */
#define SHIFT   1516u
#define FOLLOWS 1520u
#define COL     1528u
#define ROW     1530u
#define MTX     1532u

static struct { uint32_t obj, cells, n; uint16_t cell[COLS * ROWS]; } s_bg[2];

static void list_cells(uint32_t obj)
{
    static int next;
    int k = s_bg[0].obj == obj ? 0 : s_bg[1].obj == obj ? 1 : (next ^= 1);
    uint32_t p = ld32(obj + CELLS), n = 0;
    s_bg[k].obj = 0;
    for (uint32_t i = 0; i < COLS * ROWS; i++) {
        uint32_t kind = ld32(p + 16 * i + 12);
        if (kind == EMPTY)
            continue;
        if (kind > 8)
            return;
        s_bg[k].cell[n++] = (uint16_t)(i | kind << 12);
    }
    s_bg[k].obj = obj;
    s_bg[k].cells = p;
    s_bg[k].n = n;
}

static int find(uint32_t obj)
{
    for (int k = 0; k < 2; k++)
        if (s_bg[k].obj == obj && s_bg[k].cells == ld32(obj + CELLS))
            return k;
    return -1;
}

/* 0x80117AC0: makes the cells */
void bg_Make(PPCContext *c, orig_t orig)
{
    uint32_t obj = c->r[3];
    orig(c);
    list_cells(obj);
}

/* A matrix that only scales and moves, taken on by one that moves or scales. */
typedef struct { float sx, sy, sz, x, y, z; } Place;

static void move(Place *m, float x, float y, float z)
{
    m->x = m->sx * x + m->x;
    m->y = m->sy * y + m->y;
    m->z = m->sz * z + m->z;
}

static float call_f(PPCContext *c, void (*fn)(PPCContext *), uint32_t obj)
{
    c->r[3] = obj;
    fn(c);
    return (float)c->f[1].d;
}

/* 0x801194A0: where the wall is, from the first cell in the screen's column */
void bg_Place(PPCContext *c, orig_t orig)
{
    uint32_t obj = c->r[3], cam = ld32(CAMERA), at = 0, i = 0;
    int k = find(obj);
    if (!g_step_draws && k >= 0)
        return;
    if (k >= 0) {
        uint32_t col = ld16(obj + COL);
        while (i < s_bg[k].n && (s_bg[k].cell[i] & 0xFFFu) % COLS != col)
            i++;
    }
    if (k < 0 || i == s_bg[k].n) {         /* no such cell: the original takes what lies behind the wall */
        orig(c);
        return;
    }
    i = s_bg[k].cell[i] & 0xFFFu;
    st16(obj + ROW, (uint16_t)(i / COLS));
    at = ld32(obj + CELLS) + 16 * i;
    float cx = (float)ldf32(at) + (float)ldf32(obj + OFFSET), cy = (float)ldf32(at + 4) + (float)ldf32(obj + OFFSET + 4);
    int still = fabsf(call_f(c, f_8011A1A0, obj)) <= (float)ldf32(TOC - 23528u);
    float none = (float)ldf32(TOC - 23580u), high = (float)ldf32(cam + 68), v[3];
    c->r[1] -= 32;
    c->r[3] = c->r[1] + 8;
    c->r[4] = obj;
    f_8011A100(c);
    for (int j = 0; j < 3; j++)
        v[j] = (float)ldf32(c->r[1] + 8 + 4 * (uint32_t)j);
    c->r[1] += 32;
    float up = call_f(c, f_80116B10, obj);
    c->r[3] = obj;
    f_80116BB0(c);
    int bottom = c->r[3] == 1;
    float px = -(float)ldf32(obj + PARTS), py = -(float)ldf32(obj + PARTS + 4);
    float sx = (float)ldf32(obj + SCALE), sy = (float)ldf32(obj + SCALE + 4), sz = (float)ldf32(TOC - 23584u);
#define GROW (m.sx *= sx, m.sy *= sy, m.sz *= sz)
    if (!still) {
        v[0] -= (float)ldf32(obj + SHIFT);
        v[1] -= (float)ldf32(TOC - 23568u) * high;
        v[2] = none;
    }
    Place m = {1, 1, 1, v[0], v[1], v[2]};
    if (still) {
        move(&m, px, py, none);
        GROW;
        move(&m, none, -up, none);
        if (bottom)
            move(&m, none, high, none);
        move(&m, -v[0], -v[1], -v[2]);
        move(&m, none, v[1], v[2]);
        move(&m, cx, cy, none);
    } else {
        int follows = ld32(obj + FOLLOWS) != 0;
        move(&m, none, -up, none);
        if (bottom)
            move(&m, none, high, none);
        move(&m, px, py, none);
        if (!follows)
            move(&m, cx, none, none);
        move(&m, none, up, none);
        GROW;
        move(&m, none, -up, none);
        move(&m, -v[0], -v[1], -v[2]);
        move(&m, v[0], v[1], v[2]);
        move(&m, follows ? cx : none, cy, none);
    }
#undef GROW
    const float out[12] = {m.sx, 0, 0, m.x, 0, m.sy, 0, m.y, 0, 0, m.sz, m.z};
    for (uint32_t j = 0; j < 12; j++)
        stf32(obj + MTX + 4 * j, out[j]);
}

/* 0x80119C50: a model at each cell on the screen */
void bg_Show(PPCContext *c, orig_t orig)
{
    uint32_t obj = c->r[3], cam = ld32(CAMERA), used[9] = {0};
    int k = find(obj);
    if (k < 0) {
        orig(c);
        return;
    }
    if (!g_step_draws)
        return;
    for (uint32_t i = 0; i < 28; i++) {
        uint32_t model = ld32(obj + MODELS + 4 * i);
        if (i < 27 || model)
            st8(model + 20, 0);
    }
    float m[12], part[6][2];
    for (uint32_t i = 0; i < 12; i++)
        m[i] = (float)ldf32(obj + MTX + 4 * i);
    for (uint32_t i = 0; i < 6; i++)
        for (uint32_t j = 0; j < 2; j++)
            part[i][j] = (float)ldf32(obj + PARTS + 4 * j) - (float)ldf32(obj + PARTS + 12 * i + 4 * j);
    float left = (float)ldf32(cam + 56), top = (float)ldf32(cam + 60);
    float right = left + (float)ldf32(cam + 64), bottom = top - (float)ldf32(cam + 68);
    float wide = (float)ldf32(SDA - 21384u), high = (float)ldf32(SDA - 21376u);
    float sx = (float)ldf32(obj + SCALE), sy = (float)ldf32(obj + SCALE + 4);
    float hw = sx * (float)ldf32(SDA - 21380u), hh = sx * (float)ldf32(SDA - 21372u);
    float more = sx * wide, half = (float)ldf32(TOC - 23568u) * more;
    float big = (float)ldf32(TOC - 23468u), one = (float)ldf32(TOC - 23584u);
    int32_t col0 = ld16(obj + COL), row0 = ld16(obj + ROW);
    uint32_t extra = ld32(obj + EXTRA), extra_kind = ld32(obj + EXTRA_KIND);
    float size = (float)ldf32(SDA - 25472u) * (float)ldf32(SDA - 25464u);
    for (uint32_t i = 0; i < s_bg[k].n; i++) {
        uint32_t at = s_bg[k].cell[i] & 0xFFFu, kind = s_bg[k].cell[i] >> 12, has = ld8(obj + HAS + kind);
        int32_t col = (int32_t)(at % COLS), row = (int32_t)(at / COLS);
        uint32_t slot = obj + MODELS + 36 * kind;
        uint32_t model = kind == extra_kind && col == 1 ? extra : ld32(slot);
        float x = m[3] + sx * (wide * (float)(col - col0)), y = m[7] - sy * (high * (float)(row - row0));
        int on = 0;
        float before = 0;
        if (ld32(model + 4))
            before = more;
        int8_t second = ld8(model + 16) != 0;
        for (int j = 0; j < 6 && !on; j++) {
            if (!(has >> j & 1))
                continue;
            float px = x + part[j][0], py = y + part[j][1], x0 = px - hw, x1 = px + hw, y0 = py - hh, y1 = py + hh;
            if (before != 0)
                x0 = x0 - more;
            if (second)
                x0 = x0 - half;
            on = fminf(x0, x1) <= right && left <= fmaxf(x0, x1) && fminf(y0, y1) <= top && bottom <= fmaxf(y0, y1);
        }
        if (!on)
            continue;
        if (model == extra) {
            st8(model + 20, 1);
        } else {
            if (used[kind] >= 9)
                continue;
            model = ld32(slot + 4 * used[kind]++);
            st8(model + 20, 1);
        }
        const float s[3] = {big, big, one};
        float o[12];
        for (int j = 0; j < 12; j++)
            o[j] = (j & 3) == 3 ? m[j] : m[j] * s[j & 3];
        o[3] = x;
        o[7] = y;
        o[11] = (float)ldf32(ld32(obj + CELLS) + 16 * at + 8);
        c->r[1] -= 64;
        for (uint32_t j = 0; j < 12; j++)
            stf32(c->r[1] + 8 + 4 * j, o[j]);
        uint32_t mdl = ld32(model);
        c->r[3] = mdl;
        c->r[4] = c->r[1] + 8;
        f_8016A170(c);                     /* its place */
        c->r[3] = mdl;
        c->f[1].d = c->f[2].d = c->f[3].d = size;
        f_8016A130(c);                     /* its size */
        c->r[3] = mdl;
        c->r[4] = 0;
        f_8016A1A0(c);                     /* its matrices */
        c->r[1] += 64;
    }
}
