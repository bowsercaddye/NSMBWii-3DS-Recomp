/* Frames whose picture is not shown: the game does not draw them either.
 *
 * The renderer steps over a picture when the game runs late (gfx_present in
 * gfx_c3d.c), but the game had still walked its scene and written all the
 * commands, two fifths of its time. Its main loop (0x800E4E40) draws with one
 * call to dGraph_c::painter and one to dFader_c::draw, apart from the logic,
 * and passes both by itself when it changes scene. What the actors handed in
 * to be drawn is cleared after them in any case. */
#include <stdlib.h>
#include "runtime.h"
#include "menu.h"
#include "net.h"
#include "hud.h"

typedef void (*orig_t)(PPCContext *c);

extern uint32_t g_paint_no;               /* hle_main.c */

/* Is the picture that comes next one of them? */
int skip_picture(void)
{
#ifdef __3DS__
    extern int g_gfx_skip_frame;
    if (net_live())                       /* both consoles draw the same ones */
        return 0;
    /* decided when the last picture was finished, and the game has waited for that */
    return g_gfx_skip_frame;
#else
    /* test: NSMBW_SKIP=n draws one picture in n */
    static int every = -1;
    if (every < 0)
        every = getenv("NSMBW_SKIP") ? atoi(getenv("NSMBW_SKIP")) : 1;
    return every > 1 && g_paint_no % (uint32_t)every;
#endif
}

static int s_skip;

void skip_Painter(PPCContext *c, orig_t orig)
{
    s_skip = skip_picture();
    if (!s_skip)
        orig(c);
}

void skip_Fader(PPCContext *c, orig_t orig)
{
    if (!s_skip)
        orig(c);
}

/* ---- a scene opens when it is ready
 *
 * Textures are converted and models put together the first time they are drawn.
 * At the start of a scene that is all of them, for seconds, and the game ran on
 * meanwhile behind a fade that was already opening. So when a scene asks for
 * the fade to open (dFader_c::startFadeIn), it stays shut and the actors stand
 * still, while they are drawn, until a picture needs nothing new. */
uint32_t g_gfx_loads;                     /* textures and models made so far */
int g_gfx_hold;                           /* waiting: draw every frame */
static uint64_t s_hold_since;
static uint32_t s_hold_loads, s_hold_frames, s_quiet, s_hold_steps;
static int s_ready;                       /* this console; with two the scene opens when both are */

int scene_ready(void) { return g_gfx_hold && s_ready; }

#define HOLD_MAX_US 8000000u              /* something in the picture may never settle */
#define STOP_PROC 0x8042A3B0u             /* fManager_c: which steps to leave out */
#define STOP_EXECUTE 4u

/* dFader_c::startFadeIn */
void load_FadeIn(PPCContext *c, orig_t orig)
{
    orig(c);
#ifdef __3DS__
    static int off = -1;
    if (off < 0)
        off = rt_debug_flag("no_preload");
    if (off && !net_live())
        return;
#else
    if (!getenv("NSMBW_HOLD") && !net_live())
        return;
#endif
    if (!g_gfx_hold)
        s_hold_since = rt_time_us();
    g_gfx_hold = 1;
    s_hold_loads = g_gfx_loads;
    s_hold_frames = s_quiet = s_hold_steps = 0;
    s_ready = 0;
}

/* dFader_c::calc: moves the fade on */
void load_FaderCalc(PPCContext *c, orig_t orig)
{
    if (!g_gfx_hold)
        orig(c);
}

/* fManager_c::mainLoop */
void load_MainLoop(PPCContext *c, orig_t orig)
{
    extern int g_step_draws;              /* hle_main.c: a picture follows this step */
    s_hold_steps += g_gfx_hold != 0;
    if (g_gfx_hold && g_step_draws) {
        uint32_t now = g_gfx_loads, made = now - s_hold_loads;
        s_hold_loads = now;
        s_hold_frames++;
        s_quiet = made <= 2 ? s_quiet + 1 : 0;
#ifdef __3DS__
        int ready = s_quiet >= 2 && s_hold_frames >= 4;
#else
        const char *hold = getenv("NSMBW_HOLD");
        int ready = s_hold_frames >= (uint32_t)(hold ? atoi(hold) : 4);
#endif
        uint32_t us = (uint32_t)(rt_time_us() - s_hold_since);
        if (!s_ready && (ready || us > HOLD_MAX_US)) {
            s_ready = 1;
            rt_log("scene ready after %lu ms and %lu frames", (unsigned long)(us / 1000), (unsigned long)s_hold_frames);
        }
    }
    /* what the other console said before this scene does not count */
    if (g_gfx_hold && (net_live() ? s_hold_steps > NET_DELAY + 1 && net_both_ready() : s_ready))
        g_gfx_hold = 0;
    int hold = g_gfx_hold || (g_menu_open && !net_live());     /* the menu: the game waits, and is still drawn */
    uint32_t stop = ld32(STOP_PROC);
    if (hold)
        st32(STOP_PROC, stop | STOP_EXECUTE);
    orig(c);
    if (hold)
        st32(STOP_PROC, stop);
}
