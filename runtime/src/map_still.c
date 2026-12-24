/* Scenery held still on the 3DS: the world map's bushes, mushrooms
 * and trees, its lake, and the flowers and grass tufts of the courses.
 *
 * dCsvMdl's per-frame calc (0x800EFB50) re-evaluates the joint animation of
 * the whole map model, 84 to 170 joints, and rebuilds their world matrices.
 * With the looping animations (the sway, drifting clouds) stopped these
 * matrices only change while something plays once on the model (a path or a
 * bridge opening), so the rest of the time the previous ones are kept. Worth
 * about 3 ms a frame at 268 MHz, 1 % of a map frame: drawing is the cost.
 * A file "map_anim" in sdmc:/3ds/nsmbw/ turns all of it back on. */
#include "runtime.h"

typedef void (*orig_t)(PPCContext *c);
int skip_mdl_calc(PPCContext *c, int may_wait);        /* hle_lazy.c: no picture follows this step */

int g_world_map;                         /* the world map has run: ends the intro skipper */

#ifndef RT_LAZY_RAM
void map_Calc(PPCContext *c, orig_t orig) { g_world_map = 1; orig(c); }
void map_TexSrt(PPCContext *c, orig_t orig) { orig(c); }
void map_MdlSetup(PPCContext *c, orig_t orig) { orig(c); }
void flower_Exec(PPCContext *c, orig_t orig) { orig(c); }
void map_CalcWorld(PPCContext *c, orig_t orig) { if (!skip_mdl_calc(c, 1)) orig(c); }
#else
/* file "map_anim" in sdmc:/3ds/nsmbw/: leave everything moving */
static int still(void)
{
    static int on = -1;
    if (on < 0)
        on = !rt_debug_flag("map_anim");
    return on;
}

void f_80168080(PPCContext *c);          /* m3d::banm_c::getCurrentFrame */

#define ANM 0xD8u                        /* m3d::anmChr_c[16], 72 bytes each */
#define ANM_SIZE 72u
#define N_ANM 1996u
#define SYNC_ANM 3048u                   /* index of the "...sound" animation */
#define POS 3036u
#define TEXSRT 0x9Cu                     /* its texture animation */
#define PLAY_MODE 52u                     /* in anmChr_c: 0 loops, 1 plays once */

static uint32_t s_model;                 /* the map model being calculated */
static uint32_t s_map;
static struct { uint32_t map, sig, seen, srt; } s_last[4];

static uint32_t mix(uint32_t h, uint32_t v) { return (h ^ v) * 16777619u; }

static uint32_t signature(PPCContext *c)
{
    uint32_t h = 2166136261u, n = ld32(s_map + N_ANM), sync = ld32(s_map + SYNC_ANM);
    for (uint32_t i = 0; i < 3; i++)
        h = mix(h, ld32(s_map + POS + i * 4));
    h = mix(h, n);
    for (uint32_t i = 0; i < n && i < 16; i++) {
        uint32_t a = s_map + ANM + i * ANM_SIZE;
        if (!ld32(a + 4) || i == sync || ld8(a + PLAY_MODE) == 0)
            continue;                    /* unused, swaying or looping */
        c->r[3] = a;
        f_80168080(c);
        float f = (float)c->f[1].d;
        uint32_t v;
        memcpy(&v, &f, 4);
        h = mix(mix(h, i), v);
    }
    return h;
}

void map_Calc(PPCContext *c, orig_t orig)
{
    g_world_map = 1;
    s_map = c->r[3];
    s_model = s_map + 8;
    orig(c);
    s_model = 0;
}

void map_CalcWorld(PPCContext *c, orig_t orig)
{
    int map = still() && s_model && c->r[3] == s_model;
    if (skip_mdl_calc(c, !map))
        return;
    if (!map) {
        orig(c);
        return;
    }
    uint32_t model = c->r[3], flag = c->r[4], sig = signature(c);
    uint32_t k = 0;
    while (k < 3 && s_last[k].map && s_last[k].map != s_map)
        k++;
    if (s_last[k].map != s_map || s_last[k].sig != sig) {
        s_last[k].map = s_map;
        s_last[k].sig = sig;
        s_last[k].seen = 0;
    }
    /* a few full passes after every change, so blends settle */
    if (s_last[k].seen >= 4)
        return;
    s_last[k].seen++;
    c->r[3] = model;
    c->r[4] = flag;
    orig(c);
}

/* setup__Q23m3d5mdl_c: a map built anew at an address used before, as after a
 * course, has no matrices to keep yet. */
void map_MdlSetup(PPCContext *c, orig_t orig)
{
    for (int k = 0; k < 4; k++)
        if (s_last[k].map == c->r[3] - 8)
            memset(&s_last[k], 0, sizeof s_last[k]);
    orig(c);
}

/* process__Q23m3d11anmTexSrt_cFv: scrolling textures. The map model's own
 * (the lake) stay where a few frames left them. */
void map_TexSrt(PPCContext *c, orig_t orig)
{
    if (!still())
        { orig(c); return; }
    uint32_t map = c->r[3] - TEXSRT;
    for (int k = 0; k < 4; k++)
        if (s_last[k].map && s_last[k].map == map) {
            if (s_last[k].srt >= 4)
                return;
            s_last[k].srt++;
            break;
        }
    orig(c);
}

/* execute of the actor that owns a course's flowers and grass tufts, up to
 * 100 of them: it swings each with sines and matrices and bends them as
 * players walk by. Standing still they only need to know whether they are on
 * screen, which is what this keeps of it (same test, same flags). */
#define FLOWER_KIND 9292u                /* 7: flower and stem, 6: one model */
#define FLOWER_STATE 1296u               /* int[100]: 0 not placed yet */
#define FLOWER_POS 3296u                 /* vec3[100] */
#define FLOWER_ON 4696u                  /* u8[100] shown, stems' at +4472 */
#define COURSE_PTR 0x80429DD0u
#define CAMERA_PTR 0x80429E00u
#define FLOWER_MARGIN 0x84C08108u

static float ldflt(uint32_t a)
{
    union { uint32_t u; float f; } v = {ld32(a)};
    return v.f;
}

void flower_Exec(PPCContext *c, orig_t orig)
{
    /* a course has two of these actors, one of each kind, taking turns */
    static struct { uint32_t obj; int calls, n; uint8_t idx[100]; } s_fl[2];
    uint32_t o = c->r[3], kind = ld8(o + FLOWER_KIND), course = ld32(COURSE_PTR), cam = ld32(CAMERA_PTR);
    if (!still() || (kind != 6 && kind != 7) || !course || !cam) {
        orig(c);
        return;
    }
    uint32_t *obj = &s_fl[kind - 6].obj;
    int *calls = &s_fl[kind - 6].calls, *used = &s_fl[kind - 6].n;
    uint8_t *idx = s_fl[kind - 6].idx;   /* the entries in use */
    /* another actor, or a new one at the same address: nothing placed yet */
    if (o != *obj || (*used && !ld32(o + FLOWER_STATE + idx[0] * 4u))) {
        *obj = o;
        *calls = *used = 0;
    }
    if (*calls < 4) {                    /* placed and posed by the game */
        orig(c);
        uint32_t list = course + 0x90000u - (kind == 7 ? 1736u : 2936u);
        int n = 0;
        for (uint32_t i = 0; i < 100; i++)
            if (ld8(list + i * 12) != 0xFF)
                idx[n++] = (uint8_t)i;
        *used = n;
        /* the first calls return early while the course fades in */
        *calls = n && ld32(o + FLOWER_STATE + idx[0] * 4u) ? *calls + 1 : 0;
        return;
    }
    float m = ldflt(FLOWER_MARGIN), x = ldflt(cam + 56), y = ldflt(cam + 60);
    float x0 = x - m, x1 = x + ldflt(cam + 64) + m, y1 = y + m, y0 = y - ldflt(cam + 68) - m;
    for (int k = 0; k < *used; k++) {
        uint32_t i = idx[k];
        float px = ldflt(o + FLOWER_POS + i * 12), py = ldflt(o + FLOWER_POS + i * 12 + 4);
        uint8_t on = !(px < x0 || px > x1 || py > y1 || py < y0);
        st8(o + FLOWER_ON + i, on);
        if (kind == 7)
            st8(o + FLOWER_ON + 4472u + i, on);
    }
    c->r[3] = 1;
}
#endif
