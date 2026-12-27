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
 * Alone on a 3DS it goes further: there the matrices wait until the model is
 * drawn or asked for them, whether a picture follows or not. That it owes them
 * is noted in the model itself, in a byte the library clears when it makes one
 * and never looks at. (A table beside it filled up with models that were never
 * drawn before they were gone, and those that found no place in it were worked
 * out in every step again: two fifths of a step on the world map.) With two
 * consoles both leave out the same, the way above.
 *
 * The same goes for the layouts, the flat pictures of the counters, the score
 * and the menus: "lazy_LytCalc".
 *
 * The light maps are pictures of the lights drawn into small textures at the
 * start of every picture, a tenth of the renderer's time. The lights hardly
 * ever change: when all they are made from is as it was the last time, they are
 * left as they are, and else every third picture does. "light_always" turns
 * this off.
 */
#include <stdlib.h>
#include <string.h>
#include "runtime.h"
#include "guest_ram.h"
#include "lyt_replay.h"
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
#define SCN_OWES 211u                     /* ours: 0 from ScnObj's constructor (0x80257100) */

static int may_be_due(void)
{
    if (net_live())                        /* the same steps on both consoles, whatever their model */
        return 0;
#ifdef __3DS__
    return 1;
#else
    static int on = -1;                    /* test on the PC, with NSMBW_SKIP */
    if (on < 0)
        on = getenv("NSMBW_SKIP") != NULL;
    return on;
#endif
}

/* The library's own callback on a model's joints, which nearly every model
 * has, moves it from one animation to the next over a few steps: +8 what is
 * left of that. With that done it only keeps each joint's pose for the next
 * time, and an older one will do. +44: a callback of the game's. */
#define BLEND_CALLBACK 0x80329658u

static int only_blends(uint32_t scn)
{
    uint32_t cb = ld32(scn + SCN_JOINT_CALLBACK);
    return !cb || (ld32(cb) == BLEND_CALLBACK && !ld32(cb + 44) && !(ld32(cb + 8) << 1));
}

/* A model with another callback is not left: the player's puts what it finds
 * away for the game. */
static int calc_later(PPCContext *c)
{
    uint32_t scn = ld32(c->r[3] + 4);
    if (ld32(ld32(scn) + 12) != SCNMDL_PROC)
        return 0;
    int later = !c->r[4] && !ld32(scn + SCN_CALLBACK) && only_blends(scn);
    if (ld8(scn + SCN_OWES) != (uint32_t)later)
        st8(scn + SCN_OWES, (uint8_t)later);
    return later;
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

static int owes(uint32_t scn)
{
    return ld8(scn + SCN_OWES) == 1 && ld32(ld32(scn) + 12) == SCNMDL_PROC;
}

/* m3d::mdl_c::getMatrixForNode: do now what was left */
static void mdl_catch_up(PPCContext *c)
{
    uint32_t mdl = c->r[3], scn = ld32(mdl + 4);
    int k = mdl_slot(mdl);
    if (scn && owes(scn)) {
        st8(scn + SCN_OWES, 0);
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
    if (ld8(scn + SCN_OWES) == 1 && task != 1 && task < 0x10000u) {
        st8(scn + SCN_OWES, 0);
        c->r[1] -= 32;
        uint32_t mdl = c->r[1] + 8;       /* of an mdl_c, calcWorld reads only this */
        st32(mdl + 4, scn);
        c->r[1] -= 32;
        calc_now(c, mdl);
        c->r[1] += 64;
    }
    orig(c);
}

/* ---- layouts
 *
 * m2d::Base_c::calc (0x80006EB0) sets every pane from its animation and makes
 * the panes' matrices. Two bytes of the object that nobody uses say when it
 * was last asked for that, and that it still has to be done. One that is asked
 * for the first time in a while is done at once: the game may look at where
 * its panes are. */
#define LYT_STEP 161u
#define LYT_OWES 162u
#define OWES     0xA7u                    /* these are not cleared: not a likely value */

void lazy_LytCalc(PPCContext *c, void (*orig)(PPCContext *))
{
    uint32_t o = c->r[3], step = g_step_no & 0xFF, last = ld8(o + LYT_STEP);
    st8(o + LYT_STEP, (uint8_t)step);
    if (!g_step_draws && !s_force && ((step - last) & 0xFF) == 1) {
        st8(o + LYT_OWES, OWES);
        return;
    }
    if (ld8(o + LYT_OWES) == OWES)
        st8(o + LYT_OWES, 0);
    orig(c);
}

/* its draw */
void lazy_LytDraw(PPCContext *c, void (*orig)(PPCContext *))
{
    uint32_t o = c->r[3];
    if (ld8(o + LYT_OWES) == OWES) {
        static PPCContext keep;
        keep = *c;
        s_force = 1;
        f_80006EB0(c);
        s_force = 0;
        *c = keep;
    }
    lyt_draw(c, orig);
}

/* ---- files looked up by name
 *
 * Some actors ask for a model's or an animation's file in every step: a list
 * of loaded archives is gone through by name, then the archive's directory. */

/* 0x800DF570: the archive of a name in a list {entries of 64 bytes, u16 how
 * many}; an entry has its name first, then a u16 of how many use it */
void lazy_ArcByName(PPCContext *c, void (*orig)(PPCContext *))
{
    static struct { uint32_t list, name, entry; } s_last[8];
    uint32_t list = c->r[3], name = c->r[4], first = ld32(list);
    unsigned k = (list >> 2 ^ name >> 2 ^ name >> 5) & 7;
    if (s_last[k].list == list && s_last[k].name == name) {
        uint32_t e = s_last[k].entry;
        if (e >= first && e < first + 64 * ld16(list + 4) && (int16_t)ld16(e + 32) > 0 &&
            !strcmp((const char *)host_ptr(name), (const char *)host_ptr(e))) {
            c->r[3] = e;
            return;
        }
    }
    orig(c);
    if (c->r[3]) {
        s_last[k].list = list;
        s_last[k].name = name;
        s_last[k].entry = c->r[3];
    }
}

/* EGG::Archive::getFile(path, info): +16 what kind, +24 the library's handle,
 * its first word where the archive is. Remembered from one step to the next
 * only: another archive may come to the same place, but not that fast. */
void lazy_ArcFile(PPCContext *c, void (*orig)(PPCContext *))
{
    static struct { uint32_t arc, path, hash, file, step; } s_last[32];
    uint32_t arc = c->r[3], path = c->r[4], h = ld32(arc + 24);
    if (c->r[5] || ld32(arc + 16) != 1) {
        orig(c);
        return;
    }
    const uint8_t *p = host_ptr(path);
    for (int i = 0; i < 128 && p[i]; i++)
        h = h * 33 + p[i];
    unsigned k = (h ^ h >> 7 ^ h >> 14) & 31;
    if (s_last[k].arc == arc && s_last[k].path == path && s_last[k].hash == h && g_step_no - s_last[k].step <= 1) {
        s_last[k].step = g_step_no;
        c->r[3] = s_last[k].file;
        return;
    }
    orig(c);
    s_last[k].arc = c->r[3] ? arc : 0;
    s_last[k].path = path;
    s_last[k].hash = h;
    s_last[k].file = c->r[3];
    s_last[k].step = g_step_no;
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
