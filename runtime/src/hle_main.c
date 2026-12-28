/* The game's main loop, one iteration of it (800E4E40), in C.
 *
 * The original does one step of the game and paints one picture, and counts on
 * both fitting in a retrace. Here a level's picture costs about 30 ms and a
 * step about 10, so one of each per iteration ran the game at a quarter of its
 * speed: the picture rate and the speed of the game were the same number. They
 * are separate here. Each iteration still runs one step, but the picture is
 * left out while more steps are due, so the game keeps to real time as far as
 * the machine allows and only the picture rate drops.
 *
 * The original paints first and steps second: the step's last act is to
 * register what it wants drawn, and the next iteration paints from those lists
 * and empties them. So a step that no picture will follow must not register
 * anything, and a picture must follow every step that did. The process manager
 * has a stop bit for each of its phases; bit 4 is the drawing phase.
 *
 * The renderer has a core of its own and is often the slower side. A step runs
 * beside it, a picture must not: the game works out the matrices of every
 * object for the new one in the place the last one is still drawn from, and
 * the objects trembled whenever the camera moved. The last picture is over
 * when it has been sent to the display, at the start of the next; only then is
 * it known, too, whether the next will be left out (frame_skip.c). Not waiting
 * for that showed empty pictures: black flashes on the world map. While the
 * renderer is busy the time goes into steps instead, up to HARD_STEPS.
 *
 * Pictures come at FPS_LIMIT at most: at 60 each step has its own while the
 * machine keeps up. "fps_limit" sets a lower number for a steadier picture,
 * and what is left of the time stays unused, kept for the scenes that need it
 * and for the sound. At 25 a picture gets 2, 2, 3, 2, 3 steps, which keeps 60 a
 * second. The steps of a picture run back to back and may be early; the wait
 * for the display before the next picture makes up for it, so the game never
 * runs faster than it should.
 *
 * The menu on the lower screen (menu.c) sets both numbers while the game runs;
 * until it does, these files in the data folder count:
 *
 *   max_steps    most steps for one picture (default below)
 *   fps_limit    most pictures a second, 5 to 60 (default 60)
 *   one_step     the original pairing: one step, one picture, and the game in
 *                slow motion when late. An Old 3DS starts with it. A limit then
 *                only makes pictures wait.
 */
#include "runtime.h"
#include "platform.h"
#include "net.h"
#include "guest_ram.h"
#include "ppc_funcs.h"
#include "menu.h"

#define MAX_STEPS 5
#define FPS_LIMIT 60             /* a picture for every step, if there is time */
#define HARD_STEPS 8             /* while the renderer is busy with the last picture */
#define STEP_US 16683

/* small data, off r13 */
#define SD_DVD_ERR      (-21480)
#define SD_GRAPH        (-22312)
#define SD_GAME_KEY     (-22320)
#define SD_FRAMES       (-21272)
#define SD_GAME_FRAMES  (-21268)
#define SD_PROC_STOP    (-21200)
#define PROC_STOP_DRAW  0x10u
#define HBM_STATE       464

int g_step_pacing;            /* hle_os.c leaves the guest clock alone when set */
uint64_t g_vi_due_us;         /* hw.c: no retrace before this time, 0: as usual */
volatile int g_vi_hurry;      /* hw.c: the next retrace need not wait for its time */

extern int g_gfx_hold;        /* frame_skip.c: a scene is loading */
extern int g_step_draws;      /* hle_lazy.c */
extern uint32_t g_step_no, g_paint_no;

void gx_picture_mark(void);
int gx_busy(void);
uint32_t gx_presents(void);
int skip_picture(void);       /* frame_skip.c */
int gx_pictures_behind(void);

#define CALL(fn, ret) (c->lr = 0x##ret##u, f_##fn(c))

static uint32_t sd(PPCContext *c, int32_t off) { return ld32(c->r[13] + (uint32_t)off); }

/* Home menu open, or opening */
static int home_menu(PPCContext *c, uint32_t ret)
{
    c->lr = ret;
    f_80109340(c);                                    /* dHbm::Manage_c::GetInstance */
    return ld32(c->r[3] + HBM_STATE) == 2;
}

static int s_max_steps, s_limit;     /* s_limit: pictures a second, 0: none */

/* what the menu says, or the files; again whenever the menu changes it */
static void pacing(void)
{
    static int own_steps, own_limit, opt_steps, opt_fps, two;
    if (!own_steps) {
        own_steps = g_old3ds || rt_debug_flag("one_step") ? 1 : rt_debug_num("max_steps", MAX_STEPS);
        own_limit = rt_debug_num("fps_limit", FPS_LIMIT);
    } else if (opt_steps == g_opt_steps && opt_fps == g_opt_fps && two == net_live()) {
        return;
    }
    two = net_live();
    opt_steps = g_opt_steps;
    opt_fps = g_opt_fps;
    s_max_steps = opt_steps ? opt_steps : own_steps;
    s_limit = opt_fps ? opt_fps : own_limit;
    s_limit = s_limit < 5 ? 5 : s_limit > 60 ? 60 : s_limit;
    if (two)                         /* net_rate() says how many */
        s_max_steps = MAX_STEPS;
    g_step_pacing = s_max_steps > 1;
    if (!g_step_pacing && s_limit == 60)
        s_limit = 0;
    rt_log("main loop: up to %d steps for one picture, %d pictures a second", s_max_steps, s_limit ? s_limit : 60);
}

/* Two consoles draw after the same steps (net.c). Each says how many pictures a
 * second it can do: fewer when the steps come late, more when there is time
 * left over. The lower number counts for both. It does not go below one picture
 * in three steps, or in as many as the menu says: a slow course is slower then,
 * as it is for one player, and does not jump. */
static int s_wish;

int pace_wish(void) { return s_wish; }

static void pace_note(int late, uint32_t spare_us)
{
    enum { WINDOW = 40 };
    int least = 60 / (g_opt_steps > 3 ? g_opt_steps : 3);
    static int n, lates, rest;
    static uint32_t spare;
    if (!s_wish)
        s_wish = g_old3ds && s_limit > 20 ? 20 : s_limit;
    if (g_gfx_hold)                  /* loading: says nothing */
        return;
    lates += late;
    spare += spare_us;
    if (++n < WINDOW)
        return;
    if (lates > WINDOW / 4) {
        s_wish -= s_wish / 8 + 1;
        rest = 6;
    } else if (rest) {
        rest--;
    } else if (!lates && spare > WINDOW * STEP_US / 9) {
        s_wish += s_wish < 30 ? 2 : 4;
    }
    s_wish = s_wish < least ? least : s_wish;
    s_wish = s_wish > s_limit ? s_limit : s_wish;
    s_wish = s_wish < 10 ? 10 : s_wish;          /* net_rate() has no less */
    n = lates = 0;
    spare = 0;
}

void hle_main_step(PPCContext *c)
{
    static int registered = 1, run;
    static int need = 1, owed;       /* steps of this picture; sixtieths carried over */
    static uint64_t last;
    static int64_t bank;             /* time to be stepped through; negative: early */
    static uint64_t t_paint, t_step, t_wait, t_gx, t_win;
    static uint32_t n_step, n_paint;
    static uint64_t next_picture;    /* one step a picture, with a limit */
    pacing();
    int max_steps = s_max_steps, limit = g_step_pacing ? s_limit : 0;
    if (!limit)
        need = 1;
    uint32_t spare = 0;

    uint64_t t0 = plat_time_us(), t1;
    if (last)
        bank += t0 - last;
    last = t0;
    if (bank > (int64_t)(max_steps + 2) * STEP_US)    /* time lost is lost: no racing to catch up */
        bank = (int64_t)(max_steps + 2) * STEP_US;

    uint32_t sp = c->r[1];
    c->r[1] = sp - 16;
    st32(c->r[1], sp);
    st32(sp + 4, c->lr);

    last += net_step_begin(c);       /* waiting for the other console is not being late */
    if (net_live()) {
        limit = net_rate();
        need = 60 / limit + 1;
    }
    c->r[3] = sd(c, SD_DVD_ERR);
    CALL(80107850, 800E4E5C);                         /* dDvdErr_c::isErrorOccured */
    uint32_t dvd_err = c->r[3];
    int menu = home_menu(c, 0x800E4E64u);

    int paint = registered;
    if (paint) {
        g_vi_hurry = g_step_pacing && bank >= STEP_US;
        if (limit && bank < STEP_US)
            g_vi_due_us = t0 + (uint64_t)(STEP_US - bank);
        if (!g_step_pacing && s_limit) {
            while (plat_time_us() < next_picture) {
                rt_poll(c);
                plat_sleep_us(200);
            }
            uint64_t now = plat_time_us(), every = 1000000u / (uint32_t)s_limit;
            next_picture = now - next_picture > every ? now + every : next_picture + every;
        }
        uint32_t presents = gx_presents();
        CALL(800E46E0, 800E4E78);                     /* wait for the display, begin the picture */
        g_vi_hurry = 0;
        g_vi_due_us = 0;
        t1 = plat_time_us();
        t_wait += t1 - t0;
        spare = (uint32_t)(t1 - t0);
        t0 = t1;
        while (gx_busy() && gx_presents() == presents) {   /* until the last picture is over: see above */
            rt_poll(c);                               /* time for the sound and the rest */
            plat_sleep_us(50);
        }
        t1 = plat_time_us();
        t_gx += t1 - t0;
        t0 = t1;
        n_paint += !skip_picture();
        CALL(80164D50, 800E4E7C);                     /* CalcMaterial */
    }
    CALL(800D0610, 800E4E80);                         /* dPad::beginPad_BR */
    if (paint) {
        CALL(80164EC0, 800E4E84);                     /* Reset3DState */
        CALL(800E4660, 800E4E88);
        if (!menu && !dvd_err) {
            c->r[3] = sd(c, SD_GRAPH);
            CALL(800B64E0, 800E4EA0);                 /* dGraph_c::painter */
            CALL(800B0B20, 800E4EA4);                 /* dFader_c::draw */
        }
        CALL(80109340, 800E4EA8);
        CALL(80109730, 800E4EAC);                     /* Home menu */
        CALL(80107F10, 800E4EB0);
        CALL(80108130, 800E4EB4);                     /* reset fade */
        c->r[3] = sd(c, SD_DVD_ERR);
        CALL(80107460, 800E4EBC);                     /* disc error text */
        CALL(80109340, 800E4EC0);
        CALL(801097F0, 800E4EC4);                     /* "no Home menu" icon */
        CALL(800E4680, 800E4EC8);
        if (!menu) {
            CALL(80163170, 800E4ED4);                 /* ClearLayoutDrawList */
            CALL(80164E70, 800E4ED8);                 /* RemoveAllFromScnRoot */
            registered = 0;
        }
        g_paint_no++;
        t1 = plat_time_us();
        t_paint += t1 - t0;
        t0 = t1;
    }
    c->r[3] = sd(c, SD_DVD_ERR);
    CALL(801076B0, 800E4EE0);                         /* dDvdErr_c::execute */
    c->r[3] = sd(c, SD_DVD_ERR);
    CALL(80107850, 800E4EE8);
    uint32_t dvd_now = c->r[3];
    if (dvd_now && !dvd_err) {
        c->r[3] = 1;
        CALL(801BE2F0, 800E4F04);                     /* VIEnableDimming */
    }
    CALL(80109340, 800E4F08);
    CALL(80109660, 800E4F0C);                         /* dHbm::Manage_c::Calculate */
    CALL(80107F10, 800E4F10);
    CALL(801080F0, 800E4F14);
    menu = home_menu(c, 0x800E4F18u);
    CALL(800DC480, 800E4F2C);                         /* dRemoconMng_c::execute */
    CALL(80102140, 800E4F30);                         /* dScStage_c::play */
    c->r[3] = sd(c, SD_GAME_KEY);
    CALL(800B5AB0, 800E4F38);                         /* dGameKey_c::read */
    CALL(8006A130, 800E4F3C);                         /* dAudio::updateBgmInfo */

    /* Will a picture follow this step? Not while another step is already due,
     * short of the limit. Anything out of the ordinary -- the Home menu, a disc
     * error -- keeps the original pairing. */
    menu_step(c);
    int64_t early = limit ? -(int64_t)(need > 4 ? need : 4) * STEP_US : 0;
    bank -= STEP_US;
    if (bank < early)
        bank = early;
    run++;
    int busy = max_steps > 1 && gx_pictures_behind() > 0 && run < HARD_STEPS && bank >= STEP_US;
    int draw = (!busy && run >= need && (bank < STEP_US || run >= max_steps)) || menu || dvd_now || registered;
    if (net_live()) {
        static int sixtieths;
        pace_note(bank >= 2 * STEP_US, spare);
        sixtieths += net_rate();
        draw = sixtieths >= 60 || menu || dvd_now || registered;
        if (sixtieths >= 60)
            sixtieths -= 60;
    }
    if (!menu && !dvd_now) {
        c->r[3] = c->r[13] + 0xFFFFAA20u;
        c->r[4] = 0;
        CALL(8015F620, 800E4F58);
        if (c->r[3] == 2) {
            CALL(800E1DE0, 800E4F64);
            uint32_t stop = c->r[13] + (uint32_t)SD_PROC_STOP, was = ld32(stop);
            if (!draw)
                st32(stop, was | PROC_STOP_DRAW);
            g_step_no++;
            g_step_draws = draw;
            CALL(80162E10, 800E4F68);                 /* fManager_c::mainLoop */
            g_step_draws = 1;
            if (!draw && !(was & PROC_STOP_DRAW))
                st32(stop, ld32(stop) & ~PROC_STOP_DRAW);
            st32(c->r[13] + (uint32_t)SD_GAME_FRAMES, sd(c, SD_GAME_FRAMES) + 1);
        }
        CALL(800B0B00, 800E4F78);                     /* fader calc */
    }
    net_step_end(c);
    CALL(800E4820, 800E4F7C);                         /* dAudio::execute */
    CALL(800D08A0, 800E4F80);                         /* dPad::endPad_BR */
    if (paint) {
        CALL(800E4740, 800E4F84);                     /* end the picture, hand it over */
        gx_picture_mark();
    }
    if (draw) {
        registered = 1;
        run = 0;
        if (limit) {
            owed += 60;
            need = owed / limit;
            owed -= need * limit;
        }
    }
    st32(c->r[13] + (uint32_t)SD_FRAMES, sd(c, SD_FRAMES) + 1);
    c->lr = ld32(sp + 4);
    c->r[1] = sp;

    n_step++;
    {
        static uint64_t since;
        static uint32_t steps, pictures;
        steps++;
        pictures += (uint32_t)(paint && !skip_picture());
        uint64_t now = plat_time_us(), span = now - since;
        if (span >= 1000000 || g_menu_open) {
            if (!g_menu_open && since) {
                g_stat_steps = (float)steps * 1e6f / (float)span;
                g_stat_fps = (float)pictures * 1e6f / (float)span;
            }
            since = g_menu_open ? 0 : now;
            steps = pictures = 0;
        }
    }
    t1 = plat_time_us();
    t_step += t1 - t0;
    if (!t_win)
        t_win = t1;
    if (t1 - t_win >= 5000000) {
        double w = (double)(t1 - t_win);
        rt_log("[step] game at %.0f%% speed: %.1f steps/s, %.1f pictures/s; "
               "step %.1f ms, picture %.1f ms + %.1f ms waiting for the display, %.1f ms for the renderer",
               n_step * (double)STEP_US * 100 / w, n_step * 1e6 / w, n_paint * 1e6 / w,
               t_step / 1000.0 / n_step, n_paint ? t_paint / 1000.0 / n_paint : 0,
               n_paint ? t_wait / 1000.0 / n_paint : 0, n_paint ? t_gx / 1000.0 / n_paint : 0);
        t_gx = t_step = t_paint = t_wait = 0;
        n_step = n_paint = 0;
        t_win = t1;
    }
}
