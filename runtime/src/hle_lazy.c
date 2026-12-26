/* Work the game does for every step that only a picture needs.
 *
 * The main loop (hle_main.c) runs several steps for each picture when it has
 * to. The game's actors do not know: each of them still works out the world
 * matrices of its model's whole skeleton in every step, a quarter of all the
 * time on the world map. In a step no picture follows, nobody looks at them
 * except through m3d::mdl_c::getMatrixForNode, so they are left until that is
 * called, or until the next step that is drawn.
 *
 * Only a model that was worked out in the step before as well is left: one
 * that is worked out once, when it is made, must be. The "calc_always" switch
 * turns this off.
 *
 * On an Old 3DS every step is followed by a picture, but every other one of
 * those is not drawn (frame_skip.c), and that is decided after the step. There
 * the matrices wait until the model is drawn or asked for them: "due" below.
 *
 * The light maps are pictures of the lights drawn into small textures at the
 * start of every picture, a tenth of the renderer's time. The lights hardly
 * ever change: when all they are made from is as it was the last time, they are
 * left as they are, and else every third picture does. "light_always" turns
 * this off.
 */
#include <stdlib.h>
#include "runtime.h"
#include "guest_ram.h"
#include "net.h"
#include "ppc_funcs.h"

int g_step_draws = 1;            /* hle_main.c: a picture follows this step */
uint32_t g_step_no;
uint32_t g_paint_no;

#define SLOTS 1024
static struct { uint32_t mdl, step; int pending; } s_mdl[SLOTS];
static int s_force;

static int mdl_slot(uint32_t mdl)
{
    return (int)((mdl >> 2) * 2654435761u >> 22);
}

/* ---- matrices that wait for the picture */
#define SCNMDL_PROC 0x8025DB30u           /* nw4r::g3d::ScnMdl::G3dProc */
#define SCN_CALLBACK 212u                 /* in ScnObj */
#define SCN_JOINT_CALLBACK 284u           /* in ScnMdlSimple */
#define N_DUE 256u

static uint32_t s_due[N_DUE];             /* ScnObj */

static uint32_t *due_slot(uint32_t scn) { return &s_due[(scn >> 5 ^ scn >> 13) % N_DUE]; }

static int may_be_due(void)
{
    if (net_live())                        /* the same steps on both consoles, whatever their model */
        return 0;
#ifdef __3DS__
    return g_old3ds;
#else
    static int on = -1;                    /* test on the PC, with NSMBW_SKIP */
    if (on < 0)
        on = getenv("NSMBW_SKIP") != NULL;
    return on;
#endif
}

/* A model with a callback on its joints is not left: the player's puts what it
 * finds away for the game. */
static int calc_later(PPCContext *c)
{
    uint32_t scn = ld32(c->r[3] + 4), *slot = due_slot(scn);
    if (!c->r[4] && (!*slot || *slot == scn) && ld32(ld32(scn) + 12) == SCNMDL_PROC &&
        !ld32(scn + SCN_CALLBACK) && !ld32(scn + SCN_JOINT_CALLBACK)) {
        *slot = scn;
        return 1;
    }
    if (*slot == scn)
        *slot = 0;
    return 0;
}

int skip_mdl_calc(PPCContext *c, int may_wait)
{
    static int always = -1;
    if (always < 0)
        always = rt_debug_flag("calc_always");
    if (always || s_force)
        return 0;
    if (may_be_due())
        return may_wait && calc_later(c);
    uint32_t mdl = c->r[3];
    int k = mdl_slot(mdl);
    int regular = s_mdl[k].mdl == mdl &&
                  (s_mdl[k].step == g_step_no - 1 || (s_mdl[k].step == g_step_no && s_mdl[k].pending));
    int skip = regular && !g_step_draws;
    s_mdl[k].mdl = mdl;
    s_mdl[k].step = g_step_no;
    s_mdl[k].pending = skip;
    return skip;
}

/* calcWorld(mdl) now, for a caller that knows of no call here */
static void calc_now(PPCContext *c, uint32_t mdl)
{
    static PPCContext keep;          /* one guest thread runs actors */
    keep = *c;
    c->r[3] = mdl;
    s_force = 1;
    c->r[4] = 0;
    f_8016A1A0(c);
    s_force = 0;
    *c = keep;
}

/* m3d::mdl_c::getMatrixForNode: do now what was left */
static void mdl_catch_up(PPCContext *c)
{
    uint32_t mdl = c->r[3], scn = ld32(mdl + 4), *slot = due_slot(scn);
    int k = mdl_slot(mdl);
    if (scn && *slot == scn) {
        *slot = 0;
        calc_now(c, mdl);
    } else if (s_mdl[k].mdl == mdl && s_mdl[k].pending) {
        s_mdl[k].pending = 0;
        calc_now(c, mdl);
    }
}

/* nw4r::g3d::ScnMdl::G3dProc(task, param, info), the way to all that uses the
 * matrices: 1 is the task that makes them, those from 0x10000 on tie objects
 * together */
void lazy_MdlProc(PPCContext *c, void (*orig)(PPCContext *))
{
    uint32_t scn = c->r[3], task = c->r[4];
    if (*due_slot(scn) == scn && task != 1 && task < 0x10000u) {
        *due_slot(scn) = 0;
        c->r[1] -= 32;
        uint32_t mdl = c->r[1] + 8;       /* of an mdl_c, calcWorld reads only this */
        st32(mdl + 4, scn);
        c->r[1] -= 32;
        calc_now(c, mdl);
        c->r[1] += 64;
    }
    orig(c);
}

/* nw4r::g3d::ScnRoot's material pass, before a picture */
int skip_picture(void);
void lazy_CalcMaterial(PPCContext *c, void (*orig)(PPCContext *))
{
    if (!skip_picture())
        orig(c);
}

/* What the light maps are made from, in one number. The manager: +6 how many,
 * +8 the maps; a map: +48 its lights (+20 how many, +24 the lights, +12 +12
 * colours), +53 which colour, +68 +72 +76 a strength, a switch and a shape for
 * each light; a light: +48 brightness, +56 colour, +104 switches, +120 colour
 * in the scene, +148 direction. */
static uint32_t mix(uint32_t h, uint32_t v)
{
    h = (h ^ v) * 2654435761u;
    return h ^ h >> 15;
}

static uint32_t light_state(uint32_t mgr)
{
    uint32_t h = mix(ld8(mgr + 4), ld16(mgr + 6)), set = 0, n = 0;
    for (uint32_t i = 0, count = ld16(mgr + 6); i < count; i++) {
        uint32_t map = ld32(ld32(mgr + 8) + i * 4), s = ld32(map + 48);
        if (s != set) {
            set = s;
            n = ld16(s + 20);
            for (uint32_t k = 0; k < n; k++) {
                uint32_t li = ld32(ld32(s + 24) + k * 4);
                if (!li)
                    break;
                static const uint8_t at[] = {48, 56, 104, 120, 148, 152, 156};
                h = mix(h, ld16(li + 4));
                for (uint32_t j = 0; j < sizeof at; j++)
                    h = mix(h, ld32(li + at[j]));
            }
        }
        for (uint32_t k = 32; k < 116; k += 4)
            h = mix(h, ld32(map + k));
        h = mix(h, ld32(ld32(ld32(s + 12) + 12) + ld8(map + 53) * 12));
        for (uint32_t k = 0; k < n; k++)
            h = mix(mix(h, ld32(ld32(map + 68) + k * 4)), ld8(ld32(map + 72) + k) << 8 | ld8(ld32(map + 76) + k));
    }
    return h;
}

/* EGG::LightTextureManager::drawAndCaptureTexture */
static int skip_light_maps(PPCContext *c)
{
    static int always = -1;
    static uint32_t self, last, age, made, made_at;
    if (always < 0)
        always = rt_debug_flag("light_always");
    if (always)
        return 0;
    if (c->r[3] != self || g_paint_no - last > 4) {
        self = c->r[3];
        age = 0;                     /* another scene: the first ones all count */
    } else if (g_paint_no != last) {
        age++;                       /* pictures drawn: some are left out on an Old 3DS */
    }
    last = g_paint_no;
    if (age > 8 && age % 3)
        return 1;
    uint32_t now = light_state(self);
    if (age > 8 && now == made && g_paint_no - made_at < 128)
        return 1;
    made = now;
    made_at = g_paint_no;
    return 0;
}

void lazy_LightMaps(PPCContext *c, void (*orig)(PPCContext *))
{
    if (!skip_light_maps(c))
        orig(c);
}

void lazy_MdlNode(PPCContext *c, void (*orig)(PPCContext *))
{
    mdl_catch_up(c);
    orig(c);
}
