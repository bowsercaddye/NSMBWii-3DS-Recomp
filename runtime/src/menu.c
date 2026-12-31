/* The menu on the lower screen: a limit for the frame rate, a course or world
 * to go to, lives and volume. Everything here is plain logic on a screen of 40
 * by 30 characters; platform_3ds.c reads the keys and prints it.
 *
 * Input arrives on the game's thread, menu_draw() is called by the graphics
 * thread: it only reads. A scene change is asked for here and carried out in
 * menu_step(), between two steps of the game, with the functions the game's own
 * world map uses. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "runtime.h"
#include "platform.h"
#include "guest_ram.h"
#include "menu.h"
#include "hud.h"
#include "net.h"
#include "ppc_funcs.h"

volatile int g_opt_fps, g_opt_steps, g_opt_volume = 100, g_opt_stereo, g_opt_ui, g_opt_fine, g_menu_open;
volatile float g_stat_fps, g_stat_steps;

#define HOLD_US 400000u                   /* SELECT this long opens the menu */

/* ------------------------------------------------------------- the game */

#define SCENE_NEXT   0x80428730u          /* u16, 0x2EE: none asked for */
#define SCENE_NOW    0x80428732u          /* u16 */
#define SCENE_NONE   0x2EEu
#define SCENE_MAP    3u
#define SCENE_STAGE  5u
#define INFO_PTR     0x80429F7Cu          /* dInfo_c */
#define COURSE       0x80315B90u          /* the course being played, see warp() */
#define COURSE_DEMOS 0x27u           /* from here on: title screen, credits */
#define EXIT_MODE    0x8042900Cu          /* how the last course ended; 2: left */
#define P_ACTIVE     0x80354E50u          /* four words each, by order of joining */
#define P_WHO        0x80354E60u
#define P_POWER      0x80354E70u          /* by character */
#define P_LIVES      0x80354E90u

enum { GO_NOTHING, GO_COURSE, GO_WORLD, GO_CREDITS };
static volatile int s_go;
static volatile int s_go_world, s_go_level;
static volatile int s_go_boss;            /* 1 + index in k_boss, 0: the start of the course */
static volatile int s_lives;              /* asked for */

/* with a save file chosen: on the map or in a course, not in a demo */
static int in_game(void)
{
    uint32_t now = ld16(SCENE_NOW);
    return ld16(SCENE_NEXT) == SCENE_NONE &&
           (now == SCENE_MAP || (now == SCENE_STAGE && ld8(COURSE + 13) < COURSE_DEMOS && !ld8(COURSE + 7)));
}

static int in_course(void) { return in_game() && ld16(SCENE_NOW) == SCENE_STAGE; }

/* power-ups as the game numbers them */
static const char *const k_power[] = {"as you are", "small", "Super", "Fire", "Mini", "Propeller", "Penguin", "Ice"};
static volatile int s_power;              /* 0: as he is, else the game's number + 1 */
static int s_go_power;

/* Where a course's boss waits: the part of the course and the entrance in it
 * that the last door leads to, as the course files have it. (A castle's part
 * has another entrance, 3: there the boss is beaten and the airship leaves.) */
static const struct { uint8_t file, area, entrance; uint16_t worlds; const char *name; } k_boss[] = {
    {22, 1, 1, 0xFF, "Tower"},
    {24, 1, 1, 0x7F, "Castle"},
    {24, 3, 6, 1 << 7, "Bowser"},
    {38, 0, 2, 1 << 3 | 1 << 5 | 1 << 7, "Ship"},
};
#define N_BOSS (sizeof k_boss / sizeof k_boss[0])
#define CREDITS N_BOSS                    /* after them, in world 8 */

static int boss_of(int world, int level)
{
    for (unsigned i = 0; i < N_BOSS; i++)
        if (world < 9 && k_boss[i].file == level + 1 && (k_boss[i].worlds >> world & 1))
            return (int)i + 1;
    return 0;
}

static void warp_course(PPCContext *c, int world, int level, int boss)
{
    uint32_t info = ld32(INFO_PTR), sp = c->r[1], at = sp - 48;
    st32(EXIT_MODE, 2);
    /* what the map does before it starts a course */
    st32(info + 80, (uint32_t)world);
    st32(info + 84, (uint32_t)level);
    st8(info + 109, 0);
    if (boss) {                           /* no checkpoint: it would win over the entrance */
        st32(info + 12, 0xFFFFFFFFu);
        st32(info + 32, 0xFFFFFFFFu);     /* world, course, part, entrance */
    }
    if (s_go_power)
        for (uint32_t i = 0; i < 4; i++)
            if (ld32(P_ACTIVE + i * 4))
                st32(P_POWER + (ld32(P_WHO + i * 4) & 3) * 4, (uint32_t)s_go_power - 1);
    for (uint32_t i = 0; i < 16; i += 4)
        st32(at + i, 0);
    st8(at + 5, boss ? k_boss[boss - 1].entrance : 0xFF);  /* 0xFF: the course's own */
    st8(at + 6, boss ? k_boss[boss - 1].area : 0);
    st8(at + 12, (uint8_t)world);
    st8(at + 13, (uint8_t)level);
    st8(at + 14, (uint8_t)world);
    st8(at + 15, (uint8_t)level);
    c->r[1] = sp - 64;
    st32(c->r[1], sp);
    c->r[3] = 0;
    f_800B0DB0(c);                        /* the kind of fade */
    c->r[3] = info;
    c->r[4] = at;
    f_800BB780(c);                        /* dInfo_c::startGame */
    c->r[1] = sp;
}

static void warp_world(PPCContext *c, int world)
{
    uint32_t sp = c->r[1];
    st32(EXIT_MODE, 2);
    c->r[1] = sp - 64;
    st32(c->r[1], sp);
    c->r[3] = 0;
    f_800B0DB0(c);
    c->r[3] = (uint32_t)world;
    c->r[4] = 0;
    f_80102690(c);                        /* dScWMap_c::setNextWorldScene(world, section) */
    c->r[1] = sp;
}

static void warp(int what, int world, int level)
{
    s_go_world = world;
    s_go_level = level;
    s_go_boss = 0;
    s_go = what;
}

static void warp_boss(int world, int i)
{
    if (i == CREDITS) {
        warp(GO_CREDITS, world, 0);
        return;
    }
    warp(GO_COURSE, world, k_boss[i].file - 1);
    s_go_boss = i + 1;
}

/* What was chosen, once, in one number: with two consoles it takes effect on
 * both at the same step (net.c). */
uint32_t menu_order(void)
{
    if ((!s_go && !s_lives) || g_menu_open)
        return 0;
    uint32_t o = (uint32_t)(s_go | s_go_world << 2 | s_go_level << 6 | s_go_boss << 12 | s_power << 16 | s_lives << 20);
    s_go = GO_NOTHING;
    s_lives = 0;
    return o;
}

/* only the first player's menu changes the game */
static int second(void) { return net_me() == 1; }

void menu_step(PPCContext *c)
{
    static uint32_t was = SCENE_NONE;
    uint32_t now = ld16(SCENE_NOW);
    if (now != was) {
        rt_log("[scene] %lu, course %lu-%lu", (unsigned long)now, (unsigned long)ld8(COURSE + 12) + 1,
               (unsigned long)ld8(COURSE + 13) + 1);
        was = now;
    }
#ifndef __3DS__
    /* test: NSMBW_WARP="step:world:level ...", level 0 for the world's map, 51 - 54 for its bosses, 55 the credits */
    static uint32_t step;
    static const char *t;
    if (!step++) {
        t = getenv("NSMBW_WARP");
        s_power = getenv("NSMBW_POWER") ? atoi(getenv("NSMBW_POWER")) & 7 : 0;      /* k_power */
    }
    if (t && *t) {
        unsigned at, w, l;
        if (sscanf(t, "%u:%u:%u", &at, &w, &l) == 3 && step >= at) {
            if (in_game()) {
                if (l > 50 && l <= 51 + N_BOSS)
                    warp_boss((int)w - 1, (int)l - 51);
                else
                    warp(l ? GO_COURSE : GO_WORLD, (int)w - 1, l ? (int)l - 1 : 0);
                t = strchr(t, ' ') ? strchr(t, ' ') + 1 : NULL;
            }
        }
    }
#else
    /* the same with a number in "warp": 401 is 4-1, 400 the map of world 4, 451 its tower's boss, 855 the credits */
    static int to = -1, wait, after;
    if (to < 0)
        to = rt_debug_num("warp", 0), after = rt_debug_num("warp_after", 200), s_power = rt_debug_num("power", 0) & 7;
    if (to && in_game() && ++wait > after) {
        if (to % 100 > 50 && to % 100 <= 51 + (int)N_BOSS)
            warp_boss(to / 100 - 1, to % 100 - 51);
        else
            warp(to % 100 ? GO_COURSE : GO_WORLD, to / 100 - 1, to % 100 ? to % 100 - 1 : 0);
        to = 0;
    }
#endif
    if (in_game())
        pick_share();
    hud_step(c);
    uint32_t o = net_live() ? net_order() : menu_order();
    int go = o & 3, world = o >> 2 & 15, level = o >> 6 & 63, boss = o >> 12 & 15, lives = o >> 20 & 127;
    s_go_power = o >> 16 & 15;
    if (lives)
        for (uint32_t i = 0; i < 4 && in_game(); i++)
            if (ld32(P_ACTIVE + i * 4))
                st32(P_LIVES + (ld32(P_WHO + i * 4) & 3) * 4, (uint32_t)lives);
    if (!go || !in_game())
        return;
    rt_log("[menu] going to world %d, course %d%s", world + 1, go == GO_COURSE ? level + 1 : 0, boss ? ", boss" : "");
    if (go == GO_CREDITS) {
        c->r[3] = ld32(INFO_PTR);
        f_800BB880(c);                    /* what the end of the last castle calls */
    } else if (go == GO_COURSE)
        warp_course(c, world, level, boss);
    else
        warp_world(c, world);
}

/* -------------------------------------------------------------- options */

static int s_unsaved;

void menu_load(void)
{
    char path[128], line[64];
    snprintf(path, sizeof path, "%soptions.txt", plat_data_dir());
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    while (fgets(line, sizeof line, f)) {
        int v;
        if (sscanf(line, "fps=%d", &v) == 1 && (v == 0 || (v >= 5 && v <= 60))) g_opt_fps = v;
        if (sscanf(line, "steps=%d", &v) == 1 && v >= 0 && v <= 5) g_opt_steps = v;
        if (sscanf(line, "volume=%d", &v) == 1 && v >= 0 && v <= 100) g_opt_volume = v;
        if (sscanf(line, "stereo=%d", &v) == 1) g_opt_stereo = v == 1;
        if (sscanf(line, "ui=%d", &v) == 1) g_opt_ui = v == 1;
        if (sscanf(line, "fine=%d", &v) == 1) g_opt_fine = v == 1;
    }
    fclose(f);
    rt_log("options: %d fps at most, %d steps for a picture, volume %d%%, %s, counters as in %s, %s picture", g_opt_fps, g_opt_steps,
           g_opt_volume, g_opt_stereo ? "stereo" : "mono", g_opt_ui ? "NSMB2" : "NSMBWii", g_opt_fine ? "smoother" : "fast");
}

static void save(void)
{
    char path[128];
    if (!s_unsaved)
        return;
    s_unsaved = 0;
    snprintf(path, sizeof path, "%soptions.txt", plat_data_dir());
    FILE *f = fopen(path, "w");
    if (!f)
        return;
    fprintf(f, "fps=%d\nsteps=%d\nvolume=%d\nstereo=%d\nui=%d\nfine=%d\n", g_opt_fps, g_opt_steps, g_opt_volume, g_opt_stereo,
            g_opt_ui, g_opt_fine);
    fclose(f);
}

/* ---------------------------------------------------------------- pages */

enum { TAB_FPS, TAB_LEVELS, TAB_GAME, TAB_UI, TAB_INFO, TABS };
static volatile int s_tab, s_world, s_changed = 1;
static volatile int s_focus = -1;         /* index of a button, for the keys */

typedef struct { uint8_t row, col, w, h, on; int16_t id; char text[24]; } Button;
#define MAX_BUTTONS 32
typedef struct { Button b[MAX_BUTTONS]; int n; } Page;

/* what a button does: a group, and which one of it */
enum { DO_TAB = 0, DO_FPS_SET = 100, DO_FPS_ADD = 200, DO_STEPS = 300, DO_WORLD = 400, DO_COURSE = 500,
       DO_MAP = 600, DO_POWER = 700, DO_LIVES = 800, DO_VOLUME = 900, DO_RESTART = 1000, DO_CLOSE = 1100, DO_BOSS = 1200, DO_BOSS_HERE = 1300, DO_STEREO = 1400, DO_UI = 1500,
       DO_FINE = 1600 };

static void button(Page *p, int row, int col, int w, int id, int on, const char *text)
{
    if (p->n == MAX_BUTTONS)
        return;
    Button *b = &p->b[p->n++];
    b->row = (uint8_t)row;
    b->col = (uint8_t)col;
    b->w = (uint8_t)w;
    b->h = 3;
    b->id = (int16_t)id;
    b->on = (uint8_t)on;
    snprintf(b->text, sizeof b->text, "%s", text);
}

/* courses of each world by the number of their file, as on the disc */
static const uint8_t k_numbered[9] = {6, 6, 5, 5, 5, 6, 6, 7, 8};
static const struct { uint8_t file; uint16_t worlds; const char *name; } k_special[] = {
    {21, 1 << 2 | 1 << 3 | 1 << 4 | 1 << 6, "Ghost"},
    {22, 0xFF, "Tower"},
    {24, 0xFF, "Castle"},
    {38, 1 << 3 | 1 << 5 | 1 << 7, "Ship"},
};

static void build(Page *p)
{
    char t[24];
    p->n = 0;
    static const char *const tab[TABS] = {"FPS", "LEVELS", "GAME", "UI", "INFO"};
    static const uint8_t wide[TABS] = {6, 9, 8, 6, 7};
    for (int i = 0, at = 0; i < TABS; at += wide[i++] + 1)
        button(p, 2, at, wide[i], DO_TAB + i, s_tab == i, tab[i]);
    button(p, 27, 26, 13, DO_CLOSE, 0, "Close");
    switch (s_tab) {
    case TAB_FPS: {
        static const int add[4] = {-5, -1, 1, 5}, set[6] = {10, 15, 20, 25, 30, 0};
        for (int i = 0; i < 4; i++) {
            snprintf(t, sizeof t, "%+d", add[i]);
            button(p, 8, 1 + i * 10, 8, DO_FPS_ADD + 50 + add[i], 0, t);
        }
        for (int i = 0; i < 6; i++) {
            snprintf(t, sizeof t, "%d", set[i]);
            button(p, 12, 1 + i * 6 + (i == 5), i == 5 ? 7 : 5, DO_FPS_SET + set[i], g_opt_fps == set[i], set[i] ? t : "MAX");
        }
        int own = g_old3ds ? 1 : 5;
        for (int i = 1; i <= 5; i++) {
            snprintf(t, sizeof t, "%d", i);
            button(p, 18, 1 + (i - 1) * 8, 6, DO_STEPS + i, (g_opt_steps ? g_opt_steps : own) == i, t);
        }
        break;
    }
    case TAB_LEVELS:
        if (second())
            break;
        button(p, 6, 1, 6, DO_WORLD + 0, 0, "<");
        button(p, 6, 33, 6, DO_WORLD + 1, 0, ">");
        if (in_game()) {
            int n = 0;
            for (int i = 0; i < k_numbered[s_world]; i++, n++) {
                snprintf(t, sizeof t, "%d-%d", s_world + 1, i + 1);
                button(p, 10 + n / 5 * 4, 1 + n % 5 * 8, 6, DO_COURSE + i + 1, 0, t);
            }
            for (unsigned i = 0; i < sizeof k_special / sizeof k_special[0]; i++)
                if (k_special[i].worlds >> s_world & 1) {
                    button(p, 10 + n / 5 * 4, 1 + n % 5 * 8, 6, DO_COURSE + k_special[i].file, 0,
                           k_special[i].name);
                    n++;
                }
            for (unsigned i = n = 0; i < N_BOSS; i++)
                if (k_boss[i].worlds >> s_world & 1)
                    button(p, 19, 1 + n++ * 10, 8, DO_BOSS + (int)i, 0, k_boss[i].name);
            if (s_world == 7)
                button(p, 19, 1 + n * 10, 8, DO_BOSS + (int)CREDITS, 0, "Credits");
            button(p, 23, 1, 6, DO_POWER + 0, 0, "<");
            button(p, 23, 33, 6, DO_POWER + 1, 0, ">");
            button(p, 27, 1, 23, DO_MAP + 0, 0, "This world's map");
        }
        break;
    case TAB_GAME:
        button(p, 6, 1, 8, DO_VOLUME + 0, 0, "-");
        button(p, 6, 31, 8, DO_VOLUME + 1, 0, "+");
        button(p, 10, 1, 18, DO_STEREO + 0, !g_opt_stereo, "Mono");
        button(p, 10, 21, 18, DO_STEREO + 1, g_opt_stereo, "Stereo");
        if (in_game() && !second()) {
            button(p, 14, 1, 18, DO_LIVES + 5, 0, "5 lives");
            button(p, 14, 21, 18, DO_LIVES + 99, 0, "99 lives");
            if (in_course()) {
                button(p, 18, 1, 38, DO_RESTART, 0, "Start the course again");
                button(p, 21, 1, 38, DO_MAP + 1, 0, "Back to the map");
                if (boss_of(ld8(COURSE + 12), ld8(COURSE + 13)))
                    button(p, 24, 1, 23, DO_BOSS_HERE, 0, "Go to the boss");
            }
        }
        break;
    case TAB_UI:
        button(p, 24, 1, 18, DO_FINE + 0, !g_opt_fine, "Fast");
        button(p, 24, 21, 18, DO_FINE + 1, g_opt_fine, "Smoother, slower");
        if (second())
            break;
        button(p, 9, 1, 18, DO_UI + 0, !g_opt_ui, "NSMBWii");
        button(p, 9, 21, 18, DO_UI + 1, g_opt_ui, "NSMB2");
        break;
    }
}

static void close_menu(void)
{
    save();
    g_menu_open = 0;
    s_changed = 1;
}

static void press(int id)
{
    int arg = id % 100;
    s_changed = 1;
    switch (id - arg) {
    case DO_TAB: s_tab = arg; s_focus = arg; return;
    case DO_FPS_SET: g_opt_fps = arg; s_unsaved = 1; return;
    case DO_FPS_ADD: {
        int v = (g_opt_fps ? g_opt_fps : 60) + arg - 50;
        g_opt_fps = v < 5 ? 5 : v >= 60 ? 0 : v;
        s_unsaved = 1;
        return;
    }
    case DO_STEPS: g_opt_steps = arg; s_unsaved = 1; return;
    case DO_WORLD: s_world = (s_world + (arg ? 1 : 8)) % 9; return;
    case DO_COURSE: warp(GO_COURSE, s_world, arg - 1); close_menu(); return;
    case DO_MAP: warp(GO_WORLD, arg ? (int)ld8(COURSE + 12) : s_world, 0); close_menu(); return;
    case DO_POWER: s_power = (s_power + (arg ? 1 : 7)) % 8; return;
    case DO_LIVES: s_lives = arg; close_menu(); return;
    case DO_VOLUME: {
        int v = g_opt_volume + (arg ? 10 : -10);
        g_opt_volume = v < 0 ? 0 : v > 100 ? 100 : v;
        s_unsaved = 1;
        return;
    }
    case DO_STEREO: g_opt_stereo = arg; s_unsaved = 1; return;
    case DO_UI: g_opt_ui = arg; s_unsaved = 1; return;
    case DO_FINE: g_opt_fine = arg; s_unsaved = 1; return;
    case DO_RESTART: warp(GO_COURSE, (int)ld8(COURSE + 12), (int)ld8(COURSE + 13)); close_menu(); return;
    case DO_BOSS: warp_boss(s_world, arg); close_menu(); return;
    case DO_BOSS_HERE: {
        int b = boss_of(ld8(COURSE + 12), ld8(COURSE + 13));
        if (b)
            warp_boss((int)ld8(COURSE + 12), b - 1);
        close_menu();
        return;
    }
    case DO_CLOSE: close_menu(); return;
    }
}

/* the nearest button that way */
static void move(const Page *p, int dx, int dy)
{
    if (s_focus < 0 || s_focus >= p->n) {
        s_focus = p->n > TABS + 1 ? TABS + 1 : 0;
        return;
    }
    const Button *f = &p->b[s_focus];
    int fx = f->col * 2 + f->w, fy = f->row * 2 + f->h, best = -1, far = 1 << 30;
    for (int i = 0; i < p->n; i++) {
        int x = p->b[i].col * 2 + p->b[i].w - fx, y = p->b[i].row * 2 + p->b[i].h - fy;
        int along = dx ? x * dx : y * dy, aside = abs(dx ? y : x);
        if (along <= 0 || (dx && aside > 2))
            continue;
        int d = along * 4 + aside;
        if (d < far)
            far = d, best = i;
    }
    if (best >= 0)
        s_focus = best;
}

int menu_input(uint32_t down, uint32_t held, int tx, int ty)
{
    static uint64_t since;
    static int used, touching;
    int minus = 0;
    if (held & MENU_SELECT) {
        if (!since) {
            since = plat_time_us();
            used = 0;
        }
        if (!used && plat_time_us() - since >= HOLD_US) {
            used = 1;
            if (g_menu_open) {
                close_menu();
            } else {
                s_focus = -1;
                if (in_game())
                    s_world = ld8(COURSE + 12) < 9 ? (int)ld8(COURSE + 12) : 0;
                s_changed = 1;
                g_menu_open = 1;
            }
        }
    } else if (since) {
        since = 0;
        if (!used && g_menu_open)
            close_menu();
        else
            minus = !used;
    }
    int touch = tx >= 0 && !touching;
    touching = tx >= 0;
    if (!g_menu_open) {
        if (touch)
            hud_touch(tx, ty);
        return minus;
    }

    Page p;
    build(&p);
    if (touch)
        for (int i = 0; i < p.n; i++) {
            const Button *b = &p.b[i];
            if (tx / 8 >= b->col && tx / 8 < b->col + b->w && ty / 8 >= b->row && ty / 8 < b->row + b->h) {
                press(b->id);
                s_focus = -1;
                return 0;
            }
        }
    if (down & (MENU_PREV | MENU_NEXT))
        press(DO_TAB + (s_tab + (down & MENU_NEXT ? 1 : TABS - 1)) % TABS);
    else if (down & MENU_BACK)
        close_menu();
    else if ((down & MENU_OK) && s_focus >= 0 && s_focus < p.n)
        press(p.b[s_focus].id);
    else if (down & (MENU_LEFT | MENU_RIGHT | MENU_UP | MENU_DOWN)) {
        move(&p, down & MENU_LEFT ? -1 : down & MENU_RIGHT ? 1 : 0,
             down & (MENU_LEFT | MENU_RIGHT) ? 0 : down & MENU_UP ? -1 : 1);
        s_changed = 1;
    }
    return 0;
}

/* -------------------------------------------------------------- drawing */

static void text(MenuScreen *m, int row, int col, int color, const char *s)
{
    for (; *s && col < 40; s++, col++) {
        m->ch[row][col] = *s;
        m->color[row][col] = (uint8_t)color;
    }
}

static void centered(MenuScreen *m, int row, int color, const char *s)
{
    int n = (int)strlen(s);
    text(m, row, n < 40 ? (40 - n) / 2 : 0, color, s);
}

int menu_draw(MenuScreen *m)
{
    static uint64_t last;
    uint64_t now = plat_time_us();
    if (!s_changed && now - last < 1000000)
        return 0;
    s_changed = 0;
    last = now;
    memset(m->ch, ' ', sizeof m->ch);
    memset(m->color, MC_TEXT, sizeof m->color);
    char t[64];
    centered(m, 1, MC_TITLE, net_live() ? "MENU  (the game goes on)" : "MENU  (the game is paused)");

    switch (s_tab) {
    case TAB_FPS:
        if (g_opt_fps)
            snprintf(t, sizeof t, "Limit: %d fps", g_opt_fps);
        else
            snprintf(t, sizeof t, "%s", "No limit");
        centered(m, 6, MC_TITLE, t);
        centered(m, 16, MC_TITLE, "Steps of the game per picture (most)");
        text(m, 22, 1, MC_NOTE, "1: slow motion when the 3DS is late");
        text(m, 24, 1, MC_NOTE, "2-5: faster, but less smooth");
        break;
    case TAB_LEVELS:
        if (second()) {
            centered(m, 14, MC_TITLE, "Player 1 chooses the course.");
            break;
        }
        snprintf(t, sizeof t, "World %d", s_world + 1);
        centered(m, 7, MC_TITLE, t);
        if (in_game()) {
            snprintf(t, sizeof t, "Mario: %s", k_power[s_power]);
            centered(m, 24, MC_TITLE, t);
            if (s_world < 8)
                centered(m, 17, MC_TITLE, "Straight to the boss:");
        } else {
            centered(m, 14, MC_TITLE, "First choose a save file");
            centered(m, 16, MC_TITLE, "and enter the map.");
        }
        break;
    case TAB_GAME:
        snprintf(t, sizeof t, "Volume: %d%%", g_opt_volume);
        centered(m, 7, MC_TITLE, t);
        if (second())
            centered(m, 15, MC_NOTE, "Player 1 has the rest.");
        else if (!in_game())
            centered(m, 15, MC_NOTE, "The rest appears while you play.");
        break;
    case TAB_UI:
        centered(m, 23, MC_TITLE, "Edges in the upper screen's picture");
        if (second()) {
            centered(m, 14, MC_TITLE, "Player 1 chooses the counters.");
            break;
        }
        centered(m, 6, MC_TITLE, "Counters on the upper screen");
        text(m, 14, 1, MC_NOTE, "NSMBWii: all of them, as on the Wii.");
        text(m, 17, 1, MC_NOTE, "NSMB2: only the coins and the time.");
        text(m, 19, 1, MC_NOTE, "Lives, star coins and score are on");
        text(m, 21, 1, MC_NOTE, "the lower screen.");
        break;
    case TAB_INFO: {
        snprintf(t, sizeof t, "Pictures a second     %5.1f", (double)g_stat_fps);
        text(m, 7, 3, MC_TEXT, t);
        snprintf(t, sizeof t, "Speed of the game     %4.0f %%",
                 (double)g_stat_steps * 100 / 59.94);
        text(m, 9, 3, MC_TEXT, t);
        uint32_t heap, linear, title;
        plat_memory(&heap, &linear, &title);
        snprintf(t, sizeof t, "Free memory           %4lu KB", (unsigned long)title >> 10);
        text(m, 11, 3, MC_TEXT, t);
        snprintf(t, sizeof t, "Free graphics memory  %4lu KB", (unsigned long)linear >> 10);
        text(m, 13, 3, MC_TEXT, t);
        snprintf(t, sizeof t, "Model                 %s 3DS", g_old3ds ? "Old" : "New");
        text(m, 15, 3, MC_TEXT, t);
        text(m, 17, 3, MC_NOTE, "Built " __DATE__);
        text(m, 20, 3, MC_NOTE, "Numbers from before the pause.");
        break;
    }
    }
    if (s_tab != TAB_LEVELS || !in_game())
        text(m, 28, 1, MC_NOTE, "L/R: page  A: ok");

    Page p;
    build(&p);
    for (int i = 0; i < p.n; i++) {
        const Button *b = &p.b[i];
        int color = i == s_focus ? MC_FOCUS : b->on ? MC_ON : MC_BUTTON, n = (int)strlen(b->text);
        for (int y = 0; y < b->h; y++)
            memset(&m->color[b->row + y][b->col], color, b->w);
        if (n > b->w)
            n = b->w;
        memcpy(&m->ch[b->row + 1][b->col + (b->w - n) / 2], b->text, (size_t)n);
    }
    return 1;
}
