/* The lower screen while playing: what it shows, and the item in reserve.
 *
 * As in New Super Mario Bros. (DS) and 2: a power that the player has no use
 * for, or that another one takes the place of, goes in the box. A touch lets
 * it come down from the top of the screen, the way the game rewards the eight
 * red coins. hud_art.c draws it. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "runtime.h"
#include "platform.h"
#include "guest_ram.h"
#include "gx_state.h"
#include "menu.h"
#include "hud.h"
#include "net.h"
#include "hud_scene.h"
#include "hud_track.h"
#include "ppc_funcs.h"

#define SCENE_NEXT   0x80428730u          /* u16, 0x2EE: none asked for */
#define SCENE_NOW    0x80428732u
#define SCENE_NONE   0x2EEu
#define SCENE_MAP    3u
#define SCENE_STAGE  5u
#define SCENE_INTRO  7u                   /* the black page with the course's name */
#define MOVIE        0x8042A1B8u          /* dScMovie_c, while there is one: the birthday */
#define MAP_CUTS     0x8042A1ACu          /* dCsSeqMng_c: what plays on the map; */
#define M_CUT        424u                 /* which, below 0: none. Each is a list of steps: */
#define CUT_STEPS    0x8031D8B4u          /* number and argument, up to CUT_END */
#define CUT_END      5u
#define CUT_WIPE     8u                   /* the wipe into a course */
#define COURSE       0x80315B90u
#define COURSE_DEMOS 0x27u
#define MAP_WORLD    0x8042A24Du          /* the world of the map shown */
#define P_ACTIVE     0x80354E50u          /* four words each, by order of joining: plays, */
#define P_WHO        0x80354E60u          /* the character of each player, */
#define P_LIVES      0x80354E90u          /* and by character */
#define P_COINS      0x80354EA0u
#define SCORE        0x80429CC0u
#define STAR_COINS   0x803741B0u          /* three words; 4: not taken */
#define NOT_TAKEN    4u
#define P_THERE      0x80429CA8u          /* a bit for each player in the course */
#define CAMERA       0x80429E00u
#define STAGE        0x8042A1C8u          /* dScStage_c; the part of the course the player is in */
#define S_FILE       0x120Eu
#define INFO         0x80429F7Cu          /* dInfo_c; where the last checkpoint touched is: */
#define I_POINT      32u                  /* world, course, part, entrance. 0xFF: none */
#define FADER        0x8042A440u          /* what closes the picture now, */
#define COLOR_FADER  0x80429F18u          /* and the plain one; the others are the circle, .. */
#define F_STATE      4u
#define SOUNDS       0x8042A488u          /* SndAudioMgr */
#define SE_KEEP      185u                 /* SE_SYS_STOCK_ITEM: of the map's own items */
#define SE_LET_GO    186u                 /* SE_SYS_STOCK_ITEM_USE */

/* objects */
#define EN_ITEM      0x3Cu
#define X            172u
#define Y            176u
#define Z            180u
#define P_STATE      5344u                /* the player's power */
#define P_DEMO       4128u                /* flags; this one: a scene moves him, not the player */
#define P_DEMO_BIT   0x00040000u
#define I_KIND       3530u                /* the item: what it is */
#define I_TAKEN      3052u                /* and whether a player touched it, and who */
#define I_BY         3583u

static volatile int s_item, s_drop;       /* a power; asked to let it go */
static volatile int s_on = -1;            /* 1: there are pictures, 0: only text, -1: not yet known */
static HudView s_view;
static int s_saved;

uint32_t act_player(uint32_t i);          /* actors.c */

void hud_ready(int ok) { s_on = ok; }

int hud_view(HudView *v)
{
    *v = s_view;
    v->item = s_item;
    v->fps10 = (int)(g_stat_fps * 10 + 0.5f);
    return s_on;
}

void hud_touch(int x, int y)
{
    if (s_item && s_view.page == HUD_COURSE && x >= HUD_ITEM_X - 6 && x < HUD_ITEM_X + HUD_ITEM_W + 6 &&
        y >= HUD_ITEM_Y - 6 && y < HUD_ITEM_Y + HUD_ITEM_H + 6)
        s_drop = 1;
}

int hud_let_go(void)
{
    static int test = -1;                 /* "let_go": as if touched at that step */
    if (test < 0)
        test = rt_debug_num("let_go", 0);
    int d = s_drop || (test > 0 && !--test);
    s_drop = 0;
    return d;
}

/* ---------------------------------------------------- the item in reserve */

/* the second player's console has the first one's files next to the save (net_3ds.c) */
static const char *own_dir(void) { return g_net == NET_JOIN ? "sdmc:/3ds/nsmbw/net_save/" : plat_data_dir(); }

static void reserve_file(int write)
{
    char path[128];
    snprintf(path, sizeof path, "%sreserve.txt", own_dir());
    FILE *f = fopen(path, write ? "w" : "r");
    int v = 0;
    if (!f)
        return;
    if (write)
        fprintf(f, "%d\n", s_item);
    else if (fscanf(f, "%d", &v) == 1 && v > 0 && v < POWERS)
        s_item = v;
    fclose(f);
    s_saved = s_item;
}

/* The most coins of one visit to each course, as in New Super Mario Bros. 2:
 * the game itself keeps no such number. */
static uint16_t s_best[9][COURSE_DEMOS];
static int s_best_new;

static void best_file(int write)
{
    char path[128];
    snprintf(path, sizeof path, "%scoins.txt", own_dir());
    FILE *f = fopen(path, write ? "w" : "r");
    unsigned w, l, n;
    if (!f)
        return;
    if (write) {
        for (w = 0; w < 9; w++)
            for (l = 0; l < COURSE_DEMOS; l++)
                if (s_best[w][l])
                    fprintf(f, "%u %u %u\n", w + 1, l + 1, s_best[w][l]);
    } else {
        while (fscanf(f, "%u %u %u", &w, &l, &n) == 3)
            if (w - 1 < 9 && l - 1 < COURSE_DEMOS && n < 1000)
                s_best[w - 1][l - 1] = (uint16_t)n;
    }
    fclose(f);
    s_best_new = 0;
}

static void sound(PPCContext *c, uint32_t id)
{
    c->r[3] = ld32(SOUNDS);
    c->r[4] = id;
    c->r[5] = 1;
    if (c->r[3])
        f_80195380(c);                    /* startSystemSe */
}

/* The game's function for an item the player touched: 1 when it is used up. */
void hud_PickUp(PPCContext *c, void (*orig)(PPCContext *c))
{
    uint32_t item = c->r[3], kind = ld16(item + I_KIND), player = 0, had = 0;
    int first = ld32(item + I_TAKEN) && !ld8(item + I_BY);
    if (first && (player = act_player(0)))
        had = ld32(player + P_STATE);
    orig(c);
    if (!player || !c->r[3])
        return;
    int gives = kind == 0 ? POWER_SUPER : kind == 1 ? POWER_FIRE : kind == 4 ? POWER_ICE : kind == 11 ? POWER_PROPELLER
              : kind == 13 ? POWER_MINI : kind == 14 ? POWER_PENGUIN : 0;
    if (!gives || had == POWER_SMALL || had >= POWERS)
        return;
    /* no use for it: it is kept; else what he had is */
    s_item = ld32(player + P_STATE) == had ? gives : (int)had;
    rt_log("[reserve] had %lu, took %d: %d is kept", (unsigned long)had, gives, s_item);
    uint32_t used = c->r[3];
    sound(c, SE_KEEP);
    c->r[3] = used;
}

/* from the top of the screen, over the player: as the red ring does it */
static void drop(PPCContext *c, uint32_t who)
{
    /* 0 would be a mushroom only for who is small, else a fire flower */
    static const uint8_t KIND[POWERS] = {0, 0x03, 0x09, 0x19, 0x15, 0x11, 0x0E};
    uint32_t player = act_player(who), sp = c->r[1], at = sp - 32;
    if (!player || !(ld8(P_THERE) >> who & 1))
        return;
    c->r[1] = sp - 64;
    st32(c->r[1], sp);
    c->r[3] = player;
    c->r[4] = 0x53;
    f_80056CF0(c);                        /* in a scene of its own: the flag pole, .. */
    uint32_t busy = c->r[3];
    c->r[3] = player;
    ppc_call_indirect(c, ld32(ld32(player + 96) + 224));   /* or dying */
    if (!busy && !c->r[3]) {
        stf32(at, ldf32(player + X));
        stf32(at + 4, ldf32(ld32(CAMERA) + 60) + 24.0f);
        stf32(at + 8, 5500.0f);
        c->r[3] = EN_ITEM;
        c->r[4] = KIND[s_item] | 0x2080u;
        c->r[5] = at;
        c->r[6] = 0;
        c->r[7] = 0;
        f_80064610(c);                    /* dStageActor_c::create */
        rt_log("[reserve] %d let go: %08lX", s_item, (unsigned long)c->r[3]);
        if (c->r[3]) {
            s_item = 0;
            sound(c, SE_LET_GO);
        }
    }
    c->r[1] = sp;
}

/* ---------------------------------------- the counters on the upper screen */

/* dGameDisplay_c and its layout, gameScene_37.brlyt. As in New Super Mario
 * Bros. 2, if the player wants it so: the lower screen has the lives, the star
 * coins and the score, the upper one only the time, and the coins in the place
 * of the lives. */
#define G_LAYOUT  0x70u                   /* m2d::EmbedLayout_c */
#define G_READY   1099u
#define G_PANES   1256u                   /* in the order of the names at 0x80327498 */
enum { PANE_LIVES = 2, PANE_COINS = 3, AREA_LIVES = 6, AREA_COINS = 7, AREA_SCORE = 8, STAR_1 = 17, STAR_3 = 19 };
#define DISPLAY   0x8042A328u             /* dGameDisplay_c, while there is one */
#define G_STARS   1172u                   /* for each star coin the picture of an empty place, and of the coin */
#define PANE_Y    48u
#define PANE_FLAG 187u                    /* bit 0: visible */
#define MOVED     0x40u                   /* a bit the game has no use for: this layout is changed */

void hud_Counters(PPCContext *c, void (*orig)(PPCContext *c))
{
    static float up;
    uint32_t g = c->r[3], sp = c->r[1], area = ld8(g + G_READY) ? ld32(g + G_PANES + 4 * AREA_COINS) : 0;
    int want = net_live() ? net_ui() : g_opt_ui;
    if (area && !(ld8(area + PANE_FLAG) & MOVED) == want) {
        #define PANE(i) ld32(g + G_PANES + 4 * (i))
        float y = ldf32(area + PANE_Y);
        if (want)
            up = ldf32(PANE(AREA_LIVES) + PANE_Y) + ldf32(PANE(PANE_LIVES) + PANE_Y) - y - ldf32(PANE(PANE_COINS) + PANE_Y);
        stf32(area + PANE_Y, want ? y + up : y - up);
        st8(area + PANE_FLAG, ld8(area + PANE_FLAG) ^ MOVED);
        for (uint32_t i = AREA_LIVES; i <= STAR_3; i++)
            if (i == AREA_LIVES || i == AREA_SCORE || i >= STAR_1)
                st8(PANE(i) + PANE_FLAG, (ld8(PANE(i) + PANE_FLAG) & ~1u) | !want);
        #undef PANE
        c->r[1] = sp - 64;
        st32(c->r[1], sp);
        c->r[3] = g + G_LAYOUT;
        ppc_call_indirect(c, ld32(ld32(g + G_LAYOUT + 8) + 16));     /* where the panes are now, */
        c->r[3] = g;
        c->r[4] = 1;
        c->r[5] = AREA_COINS;
        f_801582B0(c);                    /* and where the player makes the coins fade */
        c->r[1] = sp;
        c->r[3] = g;
    }
    orig(c);
}

/* As the game shows it: a coin of this visit, or one the save file has. */
static int star_coin(uint32_t i)
{
    uint32_t g = ld32(DISPLAY);
    if (g && ld8(g + G_READY))
        return ld8(ld32(g + G_STARS + 8 * i + 4) + PANE_FLAG) & 1;
    return ld32(STAR_COINS + 4 * i) != NOT_TAKEN;
}

/* sparks at the lives and the star coins */
void hud_Spark(PPCContext *c, void (*orig)(PPCContext *c))
{
    if (!(net_live() ? net_ui() : g_opt_ui))
        orig(c);
}

/* --------------------------------------------------------------- the page */

/* Is it a scene to watch? The movies, the bosses' entrances and ends, the
 * airship over the map. Then this screen is dark. */
static int cutscene(uint32_t scene, int level)
{
    static int steps;
    if (ld32(MOVIE))
        return 1;
    if (scene == SCENE_STAGE) {
        uint32_t player = act_player(0);
        return level > (int)COURSE_DEMOS || (level < (int)COURSE_DEMOS && player && ld32(player + P_DEMO) & P_DEMO_BIT);
    }
    uint32_t q = scene == SCENE_MAP ? ld32(MAP_CUTS) : 0, cut = q ? ld32(q + M_CUT) : ~0u;
    int watch = cut < 0x35;
    if (watch && cut >= 1 && cut <= 3)    /* only the player back from a course, and the path opening */
        watch = 0;
    for (uint32_t at = watch ? ld32(CUT_STEPS + 4 * cut) : 0, i = 0; at && i < 40 && ld32(at) != CUT_END; i++, at += 8)
        if (ld32(at) == CUT_WIPE && ld32(at + 4))
            watch = 0;                    /* only the way into a course */
    steps = watch ? steps + 1 : 0;
    /* some are over in a moment: no need to go dark for those */
    return watch && (steps > 60 || !s_view.light);
}

/* How much of the game's picture is to be seen, 0 - 32: as its own fader opens
 * and closes, this screen follows. */
static int light(uint32_t scene, int level)
{
    enum { SHUT, OPEN, OPENING, CLOSING };
    static uint32_t was;
    static int step, begun;
    uint32_t f = ld32(FADER), state = f ? ld32(f + F_STATE) : OPEN;
    int len = f == ld32(COLOR_FADER) ? 31 : 61;
    if (state != was) {
        was = state;
        step = 0;
    } else if (step < len && !g_gfx_hold) {
        step++;
    }
    begun |= state == CLOSING;            /* until then the title page is there, while the game starts */
    if (!begun)
        return 32;
    if (scene == SCENE_INTRO || cutscene(scene, level))
        return 0;
    return state == OPEN ? 32 : state == OPENING ? 32 * step / len : state == CLOSING ? 32 - 32 * step / len : 0;
}

int hud_on_map(void)
{
    return s_view.page == HUD_MAP;
}

void hud_step(PPCContext *c)
{
    static int started;
    if (!started) {
        started = 1;
#ifdef __3DS__
        plat_hud_start();
#endif
        reserve_file(0);
        best_file(0);
    }
    uint32_t now = ld16(SCENE_NOW), next = ld16(SCENE_NEXT);
    int world = ld8(COURSE + 12), level = ld8(COURSE + 13), page = HUD_TITLE;
    int course = world < 9 && level < (int)COURSE_DEMOS && !ld8(COURSE + 7);
    if (now == SCENE_MAP)
        page = HUD_MAP;
    else if (course && (now == SCENE_STAGE || now == SCENE_INTRO))
        page = HUD_COURSE;
    if (page == HUD_MAP) {
        level = 0;
        world = ld8(MAP_WORLD) < 9 ? ld8(MAP_WORLD) : 0;
    }
    if (page == HUD_TITLE)
        world = level = 0;
    HudView v = s_view;
    v.light = light(now, ld8(COURSE + 13));
    if (page == HUD_COURSE && v.page == page && v.light)      /* the next one's names are not for this one's end */
        world = v.world, level = v.level;
    int same = page == HUD_COURSE && v.page == page && v.world == world && v.level == level;
    v.page = page;
    v.world = world;
    v.level = level;
    uint32_t me = net_me() && ld32(P_ACTIVE + 4) ? 1 : 0, who = ld32(P_WHO + 4 * me) & 3;
    v.lives = (int)ld32(P_LIVES + 4 * who);
    v.coins = (int)ld32(P_COINS + 4 * who);
    v.score = (int)ld32(SCORE);
    if (!same)
        v.got = 0;
    else if (v.coins != s_view.coins && v.got < 999)       /* after 99 comes 0, and a life */
        v.got += (v.coins - s_view.coins + 100) % 100;
    v.best = 0;
    if (page == HUD_COURSE && world < 9 && level < (int)COURSE_DEMOS) {
        if (v.got > s_best[world][level]) {
            s_best[world][level] = (uint16_t)v.got;
            s_best_new = 1;
        }
        v.best = s_best[world][level];
    }
    for (uint32_t i = 0; i < 3; i++)
        v.star[i] = page == HUD_COURSE && star_coin(i);
    v.who = (int)who;
    static int made;                      /* 1: this course's track is known, 2: and the player is in it */
    int boss = level == LEVEL_TOWER || level == LEVEL_CASTLE || level == LEVEL_SHIP;
    uint32_t stage = now == SCENE_STAGE && page == HUD_COURSE ? ld32(STAGE) : 0, player = stage ? act_player(me) : 0;
    if (page != HUD_COURSE) {
        made = 0;
        v.scene = scene_of_world(world, 0);
        v.track = v.mid = -1;
    } else if (!player) {
        if (made == 2 || (made && !track_ready()))
            made = 0;
        if (!made && track_ready()) {     /* its scenery can be read while the course is made */
            made = 1;
            track_make(boss);
            v.scene = track_start_scene();
            if (v.scene < 0)
                v.scene = scene_of_world(world, level);
        }
    } else {
        if (made != 2) {
            made = 2;
            track_make(boss);
        }
        v.track = track_at(ld8(stage + S_FILE), ldf32(player + X), ldf32(player + Y), &v.scene);
        uint32_t info = ld32(INFO);       /* its flag is there once it is the player's */
        v.mid = info && ld8(info + I_POINT) == world && ld8(info + I_POINT + 1) == level ? track_mid() : -1;
        if (level == LEVEL_GHOST)         /* it is for the player to find out */
            v.track = v.mid = -1;
    }
    v.hint[0] = v.hint[1] = NULL;
    if (g_net == NET_HOST || g_net == NET_JOIN) {
        if (!net_live()) {
            v.hint[0] = "Connection lost:";
            v.hint[1] = "playing on alone";
        } else if (!ld32(P_ACTIVE + 4)) {
            v.hint[0] = net_me() ? "Player 1: START," : "START, then";
            v.hint[1] = net_me() ? "then you: A, A" : "Add/Drop Players";
        }
    }
    s_view = v;
#ifndef __3DS__
    /* test: NSMBW_RESERVE="step:item ...", that item is let go then */
    static uint32_t step;
    static const char *t;
    if (!step++)
        t = getenv("NSMBW_RESERVE");
    unsigned at, k;
    if (t && *t && sscanf(t, "%u:%u", &at, &k) == 2 && step >= at && k < POWERS && page == HUD_COURSE) {
        s_item = (int)k;
        s_drop = 1;
        t = strchr(t, ' ') ? strchr(t, ' ') + 1 : NULL;
    }
    static HudView p;
    if (memcmp(&p, &v, sizeof v)) {
        p = v;
        rt_log("[hud] %lu: page %d, %d-%d, %d lives, %d coins, stars %lu %lu %lu, light %d, scenery %d, track %d (%d)", (unsigned long)step,
               v.page, v.world + 1, v.level + 1, v.lives, v.coins, (unsigned long)ld32(STAR_COINS), (unsigned long)ld32(STAR_COINS + 4),
               (unsigned long)ld32(STAR_COINS + 8), v.light, v.scene, v.track, v.mid);
    }
#endif
    int drops = net_live() ? net_drops() : hud_let_go() && !g_menu_open;
    for (uint32_t i = 0; i < 2; i++)
        if (drops >> i & 1 && s_item && page == HUD_COURSE && next == SCENE_NONE)
            drop(c, i);
    static int was;
    if (page != was && page != HUD_COURSE && s_item != s_saved)
        reserve_file(1);
    if (page != was && page != HUD_COURSE && s_best_new)
        best_file(1);
    was = page;
}
