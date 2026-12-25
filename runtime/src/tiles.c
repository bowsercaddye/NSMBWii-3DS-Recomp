/* What is at a point of the course, and the small sums around it.
 *
 * Everything that walks, falls or flies asks the course for the tile at some
 * point, up to a few hundred times in a step, and the game takes ten functions
 * for each answer: one wraps x where a course goes round, one finds the area's
 * layer, one the screen, one the tile, one looks at the switch blocks. That was
 * the most expensive thing in a step after the models. (SonWauWau's port to the
 * New 3DS has the collisions in native code; here the time was in this part.)
 *
 * The results are the game's own to the last bit: tools/compare_runs.py. */
#include "runtime.h"
#include "guest_ram.h"
#include "ppc_context.h"

/* small data */
#define R13           0x8042F680u
#define R2            0x80433080u
#define COURSE_FILE   (R13 - 21688)       /* -> +4620 world, +4621 course, +4622 area */
#define LAYERS        (R13 - 22672)       /* -> the layers of the areas */
#define ROUND         (R13 - 21624)       /* 0: x does not go round */
#define BG            (R13 - 22704)       /* the course's background: r3 of the functions here */
#define SWITCHES      (R13 - 22144)       /* -> +4 bits, one for each kind of switch that is on */

/* float fields of BG, whose second half begins here */
#define HALF          0x90000u

static float getf(uint32_t a) { return (float)ldf32(a); }

static void give(PPCContext *c, double v) { c->f[1].d = c->ps1[1] = v; }

/* ------------------------------------- how large the picture of the course is */

/* The game copies the tables to its stack first, 19 or 29 numbers for one. */
static uint32_t zoom_table(uint32_t kind, uint32_t a, uint32_t b, uint32_t other)
{
    return kind <= 1 || kind == 6 || kind == 7 ? a : kind == 2 ? b : other;
}

static float zoom_from(uint32_t bg, uint32_t a, uint32_t b)
{
    uint32_t kind = ld8(bg + HALF + 254), t = zoom_table(kind, a, b, 0);
    if (!t)
        t = zoom_table(kind, 0x802EF658u, 0x802EF6B0u, 0x802EF688u);
    return getf(t + (ld8(bg + HALF + 255) << 2));
}

static float zoom(uint32_t bg)
{
    float z = zoom_from(bg, 0x802EF720u, 0x802EF750u);
    float w = getf(R13 - 21908), most_w = getf(bg + HALF - 352);
    if (z * w > most_w)
        z = most_w / w;
    float h = getf(R13 - 21904), most_h = getf(bg + HALF - 348);
    if (z * h > most_h)
        z = most_h / h;
    return z;
}

void tile_Zoom(PPCContext *c) { give(c, zoom(c->r[3])); }
void tile_ZoomStart(PPCContext *c) { give(c, zoom_from(c->r[3], 0x802EF6D0u, 0x802EF700u)); }
void tile_ZoomBase(PPCContext *c)
{
    give(c, zoom_from(c->r[3], 0x802EF658u, 0x802EF6B0u));
}

/* --------------------------------------------------- the edges of the picture */

/* by how much the edge at `field` is further in than the camera says */
static float edge(uint32_t bg, uint32_t field, int right)
{
    float x = getf(bg + field);
    uint32_t kind = ld8(bg + HALF + 254);
    if (kind == 1 || kind == 4)
        return x;
    float now = getf(R2 - 29544) / getf(bg + HALF + 12), z = zoom(bg);
    if (now < z) {
        float w = getf(R13 - 21908), half = getf(R2 - 29476);
        float a = half * (z * w), b = half * (now * w), d = a - b;
        x = right ? x - d : x + d;
    }
    return x;
}

void tile_Left(PPCContext *c)       { give(c, edge(c->r[3], HALF - 412, 0)); }
void tile_Right(PPCContext *c)      { give(c, edge(c->r[3], HALF - 408, 1)); }
void tile_LeftLast(PPCContext *c)   { give(c, edge(c->r[3], HALF + 48, 0)); }
void tile_RightLast(PPCContext *c)  { give(c, edge(c->r[3], HALF + 52, 1)); }

/* x in a course that goes round: as near to the picture as its turns allow */
static double wrap_x(double x)
{
    uint32_t round = ld32(ROUND);
    if (!round)
        return x;
    uint32_t bg = ld32(BG), file = ld32(COURSE_FILE);
    float margin = getf(R2 - 24400), turn = getf(bg + HALF - 352);
    float left = edge(bg, HALF - 412, 0), right = edge(bg, HALF - 408, 1);
    for (int n = 1; x < left - margin || x > margin + right; n++) {
        if (x < left)
            x = (float)(x + turn);
        else if (x > right)
            x = (float)(x - turn);
        if (n > 1 && (round == 1 || (ld8(file + 4620) == 1 && ld8(file + 4621) == 23 && ld8(file + 4622) == 0)))
            break;
    }
    return x;
}

void tile_WrapX(PPCContext *c) { give(c, wrap_x(c->f[1].d)); }

/* --------------------------------------------------------------- the tile */

typedef struct { uint32_t type, kind; } Tile;

/* what the switches make of it: outlines become blocks, blocks go away */
static Tile switched(Tile t, uint32_t tile)
{
    uint32_t on = ld32(ld32(SWITCHES) + 4), k = t.kind & 0xFF;
    if (on & 1) {
        if ((t.type & 2) && !k)
            return (Tile){0x10, 0};
        if ((t.type & 0x10) && !k && tile == 0x30)
            return (Tile){2, 0};
        if (!t.type && k == 0x35)
            return (Tile){2, 4};
    }
    if ((on & 2) && !t.type && (k == 0x36 || k == 0x37))
        return (Tile){8, 3};
    if (ld8(ld32(BG) + HALF + 2728) && !t.type && (tile == 0x3B || tile == 0x3C))
        return (Tile){8, 3};
    return t;
}

static Tile tile_at(uint32_t bg, uint32_t x, uint32_t y, uint32_t layer)
{
    if (ld32(ROUND) || x >> 24)
        x = (uint32_t)(int32_t)wrap_x((float)x);
    x &= 0xFFFF;
    uint32_t area = ld8(ld32(COURSE_FILE) + 4622);
    uint32_t map = ld32(ld32(LAYERS) + area * 12 + (layer << 2) + 52);
    uint32_t screen = (y >> 2 & 0x3FC0) + (x >> 8);
    uint32_t tiles = ld32(map + (ld8(map + (screen > 2047 ? 0 : screen) + 1032) << 2) + 4);
    uint32_t tile = tiles ? ld16(tiles + (x >> 3 & 0x1E) + (y << 1 & 0x1E0)) : 0;
    uint32_t n = tile & 0x3FF, about = ld32(bg + 112) + (n << 3);
    Tile t = switched((Tile){ld32(about), ld32(about + 4)}, tile);
    if (n > 256 && (t.type & 0x400) && tile >> 10)
        t.type &= ~0x400u;
    return t;
}

void tile_Type(PPCContext *c) { c->r[3] = tile_at(c->r[3], c->r[4], c->r[5], c->r[6]).type; }
void tile_Kind(PPCContext *c) { c->r[3] = tile_at(c->r[3], c->r[4], c->r[5], c->r[6]).kind; }

/* ----------------------------------------------------------------- strcmp */

/* Parts of models and effects are found by name, over and over. */
void hle_strcmp(PPCContext *c)
{
    const uint8_t *a = host_ptr(c->r[3]), *b = host_ptr(c->r[4]);
    if (!(((uintptr_t)a ^ (uintptr_t)b) & 3)) {
        for (; (uintptr_t)a & 3; a++, b++)
            if (*a != *b || !*a)
                goto end;
        for (;; a += 4, b += 4) {
            uint32_t v = RD(uint32_t, a);
            if (v != RD(uint32_t, b) || ((v - 0x01010101u) & ~v & 0x80808080u))
                break;
        }
    }
    while (*a == *b && *a)
        a++, b++;
end:
    c->r[3] = (uint32_t)*a - *b;
}
