/* The surface of a course's water, poison or lava.
 *
 * It is a row of 1100 strips, 8 wide, each with its own GXBegin: 8800 across,
 * whatever the course needs, and all of them are drawn in every picture. The
 * screen is about 500 wide. On a 3DS that was a fifth of the game's own work
 * for a picture in 4-1, and then the same vertices went through the renderer.
 *
 * The strips next to the screen are moved to the front of the row, the game's
 * code draws that many, and the front is put back. A strip's place in the
 * texture depends on its number modulo a few, so the move keeps that. */
#include <string.h>
#include <math.h>
#include "runtime.h"
#include "guest_ram.h"
#include "ppc_funcs.h"

extern int g_step_draws;                  /* hle_lazy.c: a picture follows this step */

/* the object: four rows of points {x, y, z}, then the settings */
#define ROW(o, r)  ((o) + 0x48u + 13200u * (r))
#define N_STRIPS   1100u
#define KIND       (0x10000u - 12652u)
#define COUNT      (0x10000u - 12656u)
#define BELOW      40.0f                  /* some kinds go this much lower than their last row, at most */
#define GX_DATA    0x8042E188u            /* the library's __GXData pointer */
#define GX_PROJ    1320u                  /* type (1: orthographic), then x scale, x off, y scale, y off */

/* matrix the strips will be drawn with, as the game's own code makes it */
static void to_eye(PPCContext *c, uint32_t o, float m[2][4])
{
    static PPCContext t;                   /* only the thread that draws comes here */
    t = *c;
    t.r[1] = c->r[1] - 256;
    uint32_t cam = t.r[1] + 64, wld = t.r[1] + 128, at = t.r[1] + 32;
    f_80164B30(&t);                        /* the camera */
    st32(at, t.r[3]);
    t.r[3] = at;
    t.r[4] = cam;
    f_802540B0(&t);                        /* its matrix, used without the offsets */
    t.r[3] = o;
    t.r[4] = wld;
    f_8016A190(&t);
    for (int i = 0; i < 2; i++)
        for (int j = 0; j < 4; j++) {
            m[i][j] = j == 3 ? ldf32(wld + 16 * i + 12) : 0;
            for (int k = 0; k < 3 && j < 3; k++)
                m[i][j] += ldf32(wld + 16 * i + 4 * k) * ldf32(cam + 16 * k + 4 * j);
        }
}

/* strips a (multiple of `every`) up to b are all that can be seen; 0 if that
 * cannot be told */
static int seen(PPCContext *c, uint32_t o, uint32_t n, uint32_t every, uint32_t *a, uint32_t *b)
{
    uint32_t gx = ld32(GX_DATA) + GX_PROJ, x = ROW(o, 0);
    if (ld32(gx) != 1 || n < 32 || n > N_STRIPS)
        return 0;
    float x0 = ldf32(x), wide = (ldf32(x + 12 * (n - 1)) - x0) / (float)(n - 1);
    if (!(wide > 0.5f))
        return 0;
    for (uint32_t i = 1; i < 16; i++) {
        uint32_t k = i * (n - 1) / 16;
        if (!(fabsf(ldf32(x + 12 * k) - x0 - wide * (float)k) < 0.25f))
            return 0;
    }
    float m[2][4], sx = ldf32(gx + 4), ox = ldf32(gx + 8), sy = ldf32(gx + 12), oy = ldf32(gx + 16);
    to_eye(c, o, m);
    if (!(m[0][0] * sx > 1e-6f) || fabsf(m[0][1]) + fabsf(m[0][2]) + fabsf(m[1][0]) > 1e-4f)
        return 0;
    /* -1 .. 1 is the screen */
    float l = ((-1.02f - ox) / sx - m[0][3]) / m[0][0] - x0, r = ((1.02f - ox) / sx - m[0][3]) / m[0][0] - x0;
    float first = floorf(l / wide) - 1, last = ceilf(r / wide) + 1;
    if (!(first < (float)n) || !(last > 0)) {
        *a = *b = 0;
        return 1;
    }
    *a = first > 0 ? (uint32_t)first / every * every : 0;
    *b = last < (float)n ? (uint32_t)last : n;
    float hi = -1e9f, lo = 1e9f;
    for (uint32_t q = 0; q < 4; q++)
        for (uint32_t k = *a; k < *b; k++) {
            float y = ldf32(ROW(o, q) + 12 * k + 4), z = ldf32(ROW(o, q) + 12 * k + 8);
            float e = m[1][1] * y + m[1][2] * z;
            hi = e > hi ? e : hi;
            lo = e < lo ? e : lo;
        }
    float over = BELOW * fabsf(m[1][1]);
    float y1 = (hi + over + m[1][3]) * sy + oy, y0 = (lo - over + m[1][3]) * sy + oy;
    if ((y1 < -1.02f && y0 < -1.02f) || (y1 > 1.02f && y0 > 1.02f))
        *a = *b = 0;
    return 1;
}

void water_Draw(PPCContext *c, void (*orig)(PPCContext *c))
{
    static const uint8_t EVERY[5] = {11, 48, 6, 0, 4};     /* strips to one texture, by kind */
    static uint8_t keep[4][13200];
    static int all = -1;
    uint32_t o = c->r[3], kind = ld32(o + KIND), n = ld32(o + COUNT), a, b;
    if (all < 0)
        all = rt_debug_flag("water_all");
    if (all || kind > 4 || !EVERY[kind] || !seen(c, o, n, EVERY[kind], &a, &b)) {
        orig(c);
        return;
    }
    uint32_t left = b - a, move = a ? 12 * left : 0;
    for (uint32_t q = 0; q < 4 && move; q++) {
        uint8_t *row = host_ptr(ROW(o, q));
        memcpy(keep[q], row, move);
        memmove(row, row + 12 * a, move);
    }
    st32(o + COUNT, left);
    orig(c);
    st32(o + COUNT, n);
    for (uint32_t q = 0; q < 4 && move; q++)
        memcpy(host_ptr(ROW(o, q)), keep[q], move);
}

/* The waves, worked out in every step: the height of each strip's corner from
 * two sines, and from what up to 20 splashes add near them. A third of a step
 * in 4-1. The numbers are the original's, bit by bit; its code still does the
 * rest of the function (the splashes themselves, the scrolling), with its
 * loop over the strips cut short. */
#define TOC       0x80433080u
#define SDA       0x8042F680u
#define NUMBERS   0x802F3058u              /* the waves' sizes */
#define N_SPLASH  20u
#define SPLASH    0xA38u
#define SINCOS    0x802F74A0u              /* see hle_math.c */

static float quick_sin(float v)
{
    float x = fabsf(v);
    while (x > 256.0f)
        x -= 256.0f;
    uint32_t i = (uint32_t)x;
    uint32_t t = SINCOS + ((i & 0xFF) << 4);
    float f = ldf32(t) + (x - (float)i) * ldf32(t + 8);
    return v < 0 ? -f : f;
}

/* those from `from` up to `to` */
static void heights(uint32_t w, uint32_t kind, uint32_t from, uint32_t to, float *h)
{
    uint32_t mode = ld8(w - 11512);
    float a = ldf32(NUMBERS + 96), b = ldf32(NUMBERS + 104);
    uint32_t da = 0x36B0, db = 0x2328;
    if (mode == 1) {
        a = ldf32(NUMBERS + 112), b = ldf32(NUMBERS + 120), da = 0x4650, db = 0x2710;
        if (kind == 2)
            a = b = ldf32(TOC - 25128), da = 0x2710, db = 0x1388;
    } else if (mode == 2) {
        a = ldf32(NUMBERS + 128), b = ldf32(NUMBERS + 136), da = 0x32C8;
    } else if (mode == 4) {
        b = ldf32(TOC - 25108), da = 0x4A38, db = 0x1194;
    } else {
        uint32_t g = ld32(SDA - 21688) + 4620, w0 = ld8(g), l0 = ld8(g + 1), z0 = ld8(g + 2);
        if (w0 == 3 && (l0 == 0x15 || l0 == 0x17) && z0 != 1)
            a = b = ldf32(TOC - 25116);
        if (w0 == 4 && l0 == 0)
            a = b = ldf32(TOC - 25116), da = 0x4E20, db = 0x3A98;
        if (w0 == 5 && l0 == 2)
            a = b = ldf32(TOC - 25104), da = 0x36B0, db = 0x2328;
    }
    if (kind == 1)
        a = ldf32(TOC - 25100), b = ldf32(TOC - 25096), da = 0x076C, db = 0x1B58;
    float step = ldf32(TOC - 25068), one = ldf32(TOC - 25176);
    uint32_t pa = ld32(w - 11520) + from * da, pb = ld32(w - 11516) + from * db;
    for (uint32_t i = from; i < to; i++, pa += da, pb += db) {
        float y = (one + quick_sin(step * ((float)(uint16_t)pa))) * a;
        h[i] = y + (one + quick_sin(step * ((float)(uint16_t)pb))) * b;
    }

    /* the case labels at 0x8031B928: 144, 144, .. is what each kind's length and size are at */
    static const uint16_t AT[28][2] = {
        {148, 144}, {160, 144}, {172, 144}, {184, 144}, {200, 196}, {216, 212}, {232, 228}, {248, 244}, {264, 260}, {280, 276},
        {296, 292}, {312, 308}, {328, 324}, {356, 352}, {372, 368}, {400, 396}, {416, 412}, {444, 440}, {460, 456}, {488, 484},
        {516, 512}, {532, 528}, {560, 556}, {576, 572}, {604, 600}, {620, 616}, {648, 644}, {676, 672}};
    static const uint32_t LABEL[28] = {
        0x800ED9F8, 0x800EDA00, 0x800EDA08, 0x800EDA10, 0x800EDA18, 0x800EDA24, 0x800EDA30, 0x800EDA3C, 0x800EDA48, 0x800EDA54,
        0x800EDA60, 0x800EDA6C, 0x800EDA78, 0x800EDA84, 0x800EDA90, 0x800EDA9C, 0x800EDAA8, 0x800EDAB4, 0x800EDAC0, 0x800EDACC,
        0x800EDAD8, 0x800EDAE4, 0x800EDAF0, 0x800EDAFC, 0x800EDB08, 0x800EDB14, 0x800EDB20, 0x800EDB2C};
    uint32_t on = ld32(SDA - 22704) + 0x90000u + 484;
    for (uint32_t s = 0; s < N_SPLASH; s++) {
        uint32_t r = w + s * SPLASH;
        if (!ld8(on + s) || !ld32(r - 9100))
            continue;
        float size = ldf32(TOC - 25152), len = ldf32(NUMBERS + 144);
        uint32_t t = ld8(r - 8896), l = t <= 0x1C ? ld32(0x8031B928u + 4 * t) : 0;
        for (int k = 0; k < 28; k++)
            if (LABEL[k] == l)
                size = ldf32(NUMBERS + AT[k][0]), len = ldf32(NUMBERS + AT[k][1]);
        int32_t at = (int32_t)ld32(r - 9104), a0 = (int32_t)from, b0 = (int32_t)to;
        for (int32_t i = at < a0 ? a0 : at; i < b0 && (float)i < len + (float)at; i++)
            h[i] += size * ldf32(r - 11508 + 4 * (uint32_t)(i - at));
        for (int32_t i = at < b0 ? at - 1 : b0 - 1; i >= a0 && (float)i > (float)at - len; i--)
            h[i] += size * ldf32(r - 11508 + 4 * (uint32_t)(at - i));
    }
}

/* the strips from *a to *b are the ones between two places, and one or two more */
static void strips_in(float from, float to, float wide, uint32_t n, uint32_t *a, uint32_t *b)
{
    float lo = floorf(from / wide) - 1, hi = ceilf(to / wide) + 1;
    *a = !(lo > 0) ? 0 : lo > (float)n ? n + 1 : (uint32_t)lo;
    *b = !(hi > 0) ? 0 : hi > (float)n ? n + 1 : (uint32_t)hi + 1;
    if (*b > n + 1)
        *b = n + 1;
}

/* Lava (kinds 1 and 2) burns a player who is under it, and leaves its heights
 * on the screen for others. The original looks the four players up at every
 * strip: 4400 times in every step, and that was most of a step. Here only the
 * strips a player is at are looked at. */
static void burn(PPCContext *c, uint32_t w, uint32_t n, uint32_t kind, float *h)
{
    uint32_t things = ld32(SDA - 22704) + 0x90000u, sp = c->r[1], who[4], a[4], b[4], first = n + 1, end = 0;
    float left = ld32(w - 11544) ? ldf32(w - 11668) : ldf32(things - 412), top = ldf32(w - 11664);
    float wide = ldf32(TOC - 25184), near = ldf32(TOC - 25092), under = ldf32(TOC - 25056);
    c->r[1] = sp - 64;
    st32(c->r[1], sp);
    for (uint32_t p = 0; p < 4; p++) {
        c->r[3] = p;
        f_8005F900(c);
        who[p] = c->r[3];
        a[p] = b[p] = 0;
        if (!who[p])
            continue;
        float x = ldf32(who[p] + 172) - left;
        strips_in(x - near, x + near, wide, n, &a[p], &b[p]);
        if (a[p] < b[p]) {
            first = a[p] < first ? a[p] : first;
            end = b[p] > end ? b[p] : end;
        }
    }
    if (first < end)
        heights(w, kind, first, end, h);
    for (uint32_t i = first; i < end; i++) {
        float x = left + wide * (float)i, y = top + h[i];
        for (uint32_t p = 0; p < 4; p++) {
            if (i < a[p] || i >= b[p])
                continue;
            float at = ldf32(who[p] + 172);
            if (!(x > at - near && x < near + at && ldf32(who[p] + 176) < y - under))
                continue;
            c->r[3] = who[p];
            c->r[4] = 4;
            f_8004DB40(c);
            if (c->r[3])
                continue;
            static PPCContext kept;            /* it leaves another f29 */
            kept = *c;
            c->r[3] = who[p];
            c->r[4] = 0;
            c->r[5] = 7;
            ppc_call_indirect(c, ld32(ld32(who[p] + 96) + 1012));
            memcpy(&c->r[13], &kept.r[13], 19 * sizeof c->r[0]);
            memcpy(&c->f[14], &kept.f[14], 18 * sizeof c->f[0]);
            memcpy(&c->ps1[14], &kept.ps1[14], 18 * sizeof c->ps1[0]);
        }
    }
    c->r[1] = sp;

    uint32_t cam = ld32(SDA - 22656), j = 0;
    float from = ldf32(cam + 56), to = from + ldf32(cam + 64);
    strips_in(from - left, to - left, wide, n, &first, &end);
    if (first < end)
        heights(w, kind, first, end, h);
    for (uint32_t i = first; i < end && j < 80; i++) {
        float x = left + wide * (float)i;
        if (x > from && x < to)
            stf32(things + 4 * j++ - 308, top + h[i] - under);
    }
}

/* everything but the heights is the same in every step: looked at in nine
 * places, one of them each time once it has been so */
static int as_before(uint32_t o, uint32_t n)
{
    static uint32_t last, last_n, turn;
    float bottom = ldf32(TOC - 25180), wide = ldf32(TOC - 25184);
    int known = o == last && n == last_n;
    last = 0;
    turn = known && turn < 8 ? turn + 1 : 0;
    for (uint32_t k = known ? turn : 0; k < (known ? turn + 1 : 9); k++) {
        uint32_t i = k * (n - 1) / 8;
        for (uint32_t q = 0; q < 4; q++) {
            uint32_t p = ROW(o + 0x40u, q) + 12 * i;
            if (ldf32(p) != wide * (float)(i + (q == 1 || q == 2)) || (q > 1 && ldf32(p + 4) != bottom) || ldf32(p + 8) != 0)
                return 0;
        }
    }
    last = o;
    last_n = n;
    return 1;
}

/* Only the strips the screen may show are worth it, and only when a picture
 * follows; the rest of the row stays as it was. What burns is looked at in
 * every step. */
#define BESIDE 128.0f

void water_Waves(PPCContext *c, void (*orig)(PPCContext *c))
{
    uint32_t w = c->r[3] + 0x10000u, n = ld32(w - 11524), kind = ld8(w - 11510), turn = ld32(w - 11540);
    static float h[N_STRIPS + 1];
    /* the phases are read as plain 16-bit numbers (GQR 3) */
    if (n < 32 || n > N_STRIPS || (c->gqr[3] & 0x3F070000u) != 0x50000u || !as_before(w - 0x10000u, n)) {
        orig(c);
        return;
    }
    st32(w - 11524, 0xFFFFFFFFu);
    orig(c);
    st32(w - 11524, n);
    if (ld32(w - 11540) == turn)               /* it did not look at the water at all */
        return;
    if (kind == 1 || kind == 2)
        burn(c, w, n, kind, h);
    if (!g_step_draws)
        return;
    uint32_t cam = ld32(SDA - 22656), a, b;
    float left = ld32(w - 11544) ? ldf32(w - 11668) : ldf32(ld32(SDA - 22704) + 0x90000u - 412);
    float from = ldf32(cam + 56) - left - BESIDE, to = from + ldf32(cam + 64) + 2 * BESIDE;
    strips_in(from, to, ldf32(TOC - 25184), n, &a, &b);
    b = b > n ? n : b;
    if (a >= b)
        return;
    heights(w, kind, a, b + 1, h);
    uint32_t r0 = ROW(w - 0x10000u + 0x40u, 0) + 4, r1 = ROW(w - 0x10000u + 0x40u, 1) + 4;
    for (uint32_t i = a; i < b; i++) {
        stf32(r0 + 12 * i, h[i]);
        stf32(r1 + 12 * i, h[i + 1]);
    }
}
