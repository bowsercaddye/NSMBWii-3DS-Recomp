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
 * The light maps are pictures of the lights drawn into small textures at the
 * start of every picture, a tenth of the renderer's time. The lights hardly
 * ever move: every third picture does. "light_always" turns this off.
 *
*/
#include "runtime.h"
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

int skip_mdl_calc(PPCContext *c)
{
    static int always = -1;
    if (always < 0)
        always = rt_debug_flag("calc_always");
    if (always || s_force)
        return 0;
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

/* m3d::mdl_c::getMatrixForNode: do now what was left */
static void mdl_catch_up(PPCContext *c)
{
    uint32_t mdl = c->r[3];
    int k = mdl_slot(mdl);
    if (s_mdl[k].mdl != mdl || !s_mdl[k].pending)
        return;
    static PPCContext keep;          /* one guest thread runs actors */
    keep = *c;
    s_mdl[k].pending = 0;
    s_force = 1;
    c->r[4] = 0;
    f_8016A1A0(c);
    s_force = 0;
    *c = keep;
}

/* EGG::LightTextureManager::drawAndCaptureTexture */
static int skip_light_maps(PPCContext *c)
{
    static int always = -1;
    static uint32_t self, last, since;
    if (always < 0)
        always = rt_debug_flag("light_always");
    if (always)
        return 0;
    if (c->r[3] != self || (g_paint_no != last && g_paint_no != last + 1)) {
        self = c->r[3];
        since = g_paint_no;          /* another scene: the first ones all count */
    }
    last = g_paint_no;
    uint32_t age = g_paint_no - since;
    return age > 8 && age % 3;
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
