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
#include "ppc_funcs.h"

volatile int g_opt_fps, g_opt_steps, g_opt_volume = 100, g_menu_open;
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

enum { GO_NOTHING, GO_COURSE, GO_WORLD };
static volatile int s_go;
static volatile int s_go_world, s_go_level;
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
static const char *const k_power_en[] = {"as you are", "small", "Super", "Fire", "Mini", "Propeller", "Penguin", "Ice"};
static const char *const k_power_it[] = {"come sei", "piccolo", "Super", "di fuoco", "Mini", "Elica", "Pinguino", "di ghiaccio"};
static volatile int s_power;              /* 0: as he is, else the game's number + 1 */

static void warp_course(PPCContext *c, int world, int level)
{
    uint32_t info = ld32(INFO_PTR), sp = c->r[1], at = sp - 48;
    st32(EXIT_MODE, 2);
    /* what the map does before it starts a course */
    st32(info + 80, (uint32_t)world);
    st32(info + 84, (uint32_t)level);
    st8(info + 109, 0);
    if (s_power)
        for (uint32_t i = 0; i < 4; i++)
            if (ld32(P_ACTIVE + i * 4))
                st32(P_POWER + (ld32(P_WHO + i * 4) & 3) * 4, (uint32_t)s_power - 1);
    for (uint32_t i = 0; i < 16; i += 4)
        st32(at + i, 0);
    st8(at + 5, 0xFF);                    /* entrance: the course's own */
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
    s_go = what;
}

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
    /* test: NSMBW_WARP="step:world:level ...", level 0 for the world's map */
    static uint32_t step;
    static const char *t;
    if (!step++)
        t = getenv("NSMBW_WARP");
    if (t && *t) {
        unsigned at, w, l;
        if (sscanf(t, "%u:%u:%u", &at, &w, &l) == 3 && step >= at) {
            if (in_game()) {
                warp(l ? GO_COURSE : GO_WORLD, (int)w - 1, (int)l - 1);
                t = strchr(t, ' ') ? strchr(t, ' ') + 1 : NULL;
            }
        }
    }
#else
    /* the same with a number in "warp": 401 is 4-1, 400 the map of world 4 */
    static int to = -1, wait;
    if (to < 0)
        to = rt_debug_num("warp", 0);
    if (to && in_game() && ++wait > 200) {
        warp(to % 100 ? GO_COURSE : GO_WORLD, to / 100 - 1, to % 100 - 1);
        to = 0;
    }
#endif
    if (s_lives) {
        for (uint32_t i = 0; i < 4 && in_game(); i++)
            if (ld32(P_ACTIVE + i * 4))
                st32(P_LIVES + (ld32(P_WHO + i * 4) & 3) * 4, (uint32_t)s_lives);
        s_lives = 0;
    }
    if (!s_go || g_menu_open)
        return;
    int go = s_go;
    s_go = GO_NOTHING;
    if (!in_game())
        return;
    rt_log("[menu] going to world %d, course %d", s_go_world + 1, go == GO_COURSE ? s_go_level + 1 : 0);
    if (go == GO_COURSE)
        warp_course(c, s_go_world, s_go_level);
    else
        warp_world(c, s_go_world);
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
    }
    fclose(f);
    rt_log("options: %d fps at most, %d steps for a picture, volume %d%%", g_opt_fps, g_opt_steps, g_opt_volume);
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
    fprintf(f, "fps=%d\nsteps=%d\nvolume=%d\n", g_opt_fps, g_opt_steps, g_opt_volume);
    fclose(f);
}

/* ---------------------------------------------------------------- pages */

enum { TAB_FPS, TAB_LEVELS, TAB_GAME, TAB_INFO, TABS };
static volatile int s_tab, s_world, s_changed = 1;
static volatile int s_focus = -1;         /* index of a button, for the keys */

#define T(it, en) (plat_italian() ? (it) : (en))

typedef struct { uint8_t row, col, w, h, on; int16_t id; char text[24]; } Button;
#define MAX_BUTTONS 32
typedef struct { Button b[MAX_BUTTONS]; int n; } Page;

/* what a button does: a group, and which one of it */
enum { DO_TAB = 0, DO_FPS_SET = 100, DO_FPS_ADD = 200, DO_STEPS = 300, DO_WORLD = 400, DO_COURSE = 500,
       DO_MAP = 600, DO_POWER = 700, DO_LIVES = 800, DO_VOLUME = 900, DO_RESTART = 1000, DO_CLOSE = 1100 };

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
static const struct { uint8_t file; uint16_t worlds; const char *it, *en; } k_special[] = {
    {21, 1 << 2 | 1 << 3 | 1 << 4 | 1 << 6, "Fant.", "Ghost"},
    {22, 0xFF, "Torre", "Tower"},
    {24, 0xFF, "Cast.", "Castle"},
    {38, 1 << 3 | 1 << 5 | 1 << 7, "Nave", "Ship"},
};

static void build(Page *p)
{
    char t[24];
    p->n = 0;
    static const char *const tab_it[TABS] = {"FPS", "LIVELLI", "GIOCO", "INFO"};
    static const char *const tab_en[TABS] = {"FPS", "LEVELS", "GAME", "INFO"};
    for (int i = 0; i < TABS; i++)
        button(p, 2, i * 10, i == TABS - 1 ? 10 : 9, DO_TAB + i, s_tab == i, T(tab_it, tab_en)[i]);
    button(p, 27, 26, 13, DO_CLOSE, 0, T("Chiudi", "Close"));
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
                           T(k_special[i].it, k_special[i].en));
                    n++;
                }
            button(p, 23, 1, 6, DO_POWER + 0, 0, "<");
            button(p, 23, 33, 6, DO_POWER + 1, 0, ">");
            button(p, 27, 1, 23, DO_MAP + 0, 0, T("Mappa del mondo", "This world's map"));
        }
        break;
    case TAB_GAME:
        button(p, 8, 1, 8, DO_VOLUME + 0, 0, "-");
        button(p, 8, 31, 8, DO_VOLUME + 1, 0, "+");
        if (in_game()) {
            button(p, 13, 1, 18, DO_LIVES + 5, 0, T("5 vite", "5 lives"));
            button(p, 13, 21, 18, DO_LIVES + 99, 0, T("99 vite", "99 lives"));
            if (in_course()) {
                button(p, 17, 1, 38, DO_RESTART, 0, T("Ricomincia il livello", "Start the course again"));
                button(p, 21, 1, 38, DO_MAP + 1, 0, T("Torna alla mappa", "Back to the map"));
            }
        }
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
    case DO_RESTART: warp(GO_COURSE, (int)ld8(COURSE + 12), (int)ld8(COURSE + 13)); close_menu(); return;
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
    if (!g_menu_open)
        return minus;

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
    centered(m, 1, MC_TITLE, T("MENU  (il gioco e' in pausa)", "MENU  (the game is paused)"));

    switch (s_tab) {
    case TAB_FPS:
        if (g_opt_fps)
            snprintf(t, sizeof t, T("Limite: %d fps", "Limit: %d fps"), g_opt_fps);
        else
            snprintf(t, sizeof t, "%s", T("Nessun limite", "No limit"));
        centered(m, 6, MC_TITLE, t);
        centered(m, 16, MC_TITLE, T("Passi di gioco per immagine (massimo)", "Steps of the game per picture (most)"));
        text(m, 22, 1, MC_NOTE, T("1: se il 3DS non ce la fa rallenta", "1: slow motion when the 3DS is late"));
        text(m, 23, 1, MC_NOTE, T("2-5: va piu' veloce, ma a scatti", "2-5: faster, but less smooth"));
        break;
    case TAB_LEVELS:
        snprintf(t, sizeof t, T("Mondo %d", "World %d"), s_world + 1);
        centered(m, 7, MC_TITLE, t);
        if (in_game()) {
            snprintf(t, sizeof t, "Mario: %s", T(k_power_it, k_power_en)[s_power]);
            centered(m, 24, MC_TITLE, t);
        } else {
            centered(m, 14, MC_TITLE, T("Prima scegli un file di salvataggio", "First choose a save file"));
            centered(m, 15, MC_TEXT, T("ed entra nella mappa.", "and enter the map."));
        }
        break;
    case TAB_GAME:
        snprintf(t, sizeof t, "Volume: %d%%", g_opt_volume);
        centered(m, 9, MC_TITLE, t);
        if (!in_game())
            centered(m, 15, MC_NOTE, T("Il resto appare durante la partita.", "The rest appears while you play."));
        break;
    case TAB_INFO: {
        snprintf(t, sizeof t, T("Immagini al secondo   %5.1f", "Pictures a second     %5.1f"), (double)g_stat_fps);
        text(m, 7, 3, MC_TEXT, t);
        snprintf(t, sizeof t, T("Velocita' del gioco   %4.0f %%", "Speed of the game     %4.0f %%"),
                 (double)g_stat_steps * 100 / 59.94);
        text(m, 9, 3, MC_TEXT, t);
        uint32_t heap, linear, title;
        plat_memory(&heap, &linear, &title);
        snprintf(t, sizeof t, T("Memoria libera        %4lu KB", "Free memory           %4lu KB"), (unsigned long)title >> 10);
        text(m, 11, 3, MC_TEXT, t);
        snprintf(t, sizeof t, T("Memoria grafica       %4lu KB", "Free graphics memory  %4lu KB"), (unsigned long)linear >> 10);
        text(m, 13, 3, MC_TEXT, t);
        snprintf(t, sizeof t, T("Modello               %s 3DS", "Model                 %s 3DS"), g_old3ds ? "Old" : "New");
        text(m, 15, 3, MC_TEXT, t);
        text(m, 17, 3, MC_NOTE, T("Versione del " __DATE__, "Built " __DATE__));
        text(m, 20, 3, MC_NOTE, T("Numeri di prima della pausa.", "Numbers from before the pause."));
        break;
    }
    }
    if (s_tab != TAB_LEVELS || !in_game())
        text(m, 28, 1, MC_NOTE, T("L/R: scheda  A: ok", "L/R: page  A: ok"));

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
