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
#include "menu.h"
#include "hud.h"
#include "ppc_funcs.h"

#define SCENE_NEXT   0x80428730u          /* u16, 0x2EE: none asked for */
#define SCENE_NOW    0x80428732u
#define SCENE_NONE   0x2EEu
#define SCENE_MAP    3u
#define SCENE_STAGE  5u
#define SCENE_INTRO  7u                   /* the black page with the course's name */
#define COURSE       0x80315B90u
#define COURSE_DEMOS 0x27u
#define MAP_WORLD    0x8042A24Du          /* the world of the map shown */
#define P_WHO        0x80354E60u          /* four words each: the character of each player, */
#define P_LIVES      0x80354E90u          /* and by character */
#define P_COINS      0x80354EA0u
#define STAR_COINS   0x803741B0u          /* three words; 4: not taken */
#define NOT_TAKEN    4u
#define P_THERE      0x80429CA8u          /* a bit for each player in the course */
#define CAMERA       0x80429E00u

/* objects */
#define EN_ITEM      0x3Cu
#define X            172u
#define Y            176u
#define Z            180u
#define P_STATE      5344u                /* the player's power */
#define I_KIND       3530u                /* the item: what it is */
#define I_TAKEN      3052u                /* and whether a player touched it, and who */
#define I_BY         3583u

static volatile int s_item, s_drop;       /* a power; asked to let it go */
static volatile int s_on;                 /* 1: there are pictures */
static HudView s_view;
static int s_saved;

uint32_t act_player(uint32_t i);          /* actors.c */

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
        y >= HUD_ITEM_Y - 6 && y < HUD_ITEM_Y + HUD_ITEM_W + 6)
        s_drop = 1;
}

/* ---------------------------------------------------- the item in reserve */

static void reserve_file(int write)
{
    char path[128];
    snprintf(path, sizeof path, "%sreserve.txt", plat_data_dir());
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
}

/* from the top of the screen, over the player: as the red ring does it */
static void drop(PPCContext *c)
{
    /* 0 would be a mushroom only for who is small, else a fire flower */
    static const uint8_t KIND[POWERS] = {0, 0x03, 0x09, 0x19, 0x15, 0x11, 0x0E};
    uint32_t player = act_player(0), sp = c->r[1], at = sp - 32;
    if (!player || !(ld8(P_THERE) & 1))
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
        if (c->r[3])
            s_item = 0;
    }
    c->r[1] = sp;
}

/* --------------------------------------------------------------- the page */

void hud_step(PPCContext *c)
{
    static int started;
    if (!started) {
        started = 1;
#ifdef __3DS__
        uint64_t t0 = plat_time_us();
        s_on = !rt_debug_flag("debug_panel") && hud_art_load();
        rt_log("lower screen: %s, ready in %lu ms", s_on ? "pictures" : "text", (unsigned long)(plat_time_us() - t0) / 1000);
#endif
        reserve_file(0);
    }
    uint32_t now = ld16(SCENE_NOW), next = ld16(SCENE_NEXT);
    int world = ld8(COURSE + 12), level = ld8(COURSE + 13), page = HUD_TITLE;
    int course = world < 9 && level < (int)COURSE_DEMOS && !ld8(COURSE + 7);
    if (now == SCENE_MAP)
        page = course && (next == SCENE_INTRO || next == SCENE_STAGE) ? HUD_LOADING : HUD_MAP;
    else if (course)
        page = now == SCENE_STAGE ? HUD_COURSE : now == SCENE_INTRO ? HUD_LOADING : HUD_TITLE;
    if (page == HUD_MAP) {
        level = 0;
        world = ld8(MAP_WORLD) < 9 ? ld8(MAP_WORLD) : 0;
    }
    if (page == HUD_TITLE)
        world = level = 0;
    if (s_on)
        hud_art_course(world, level);
    HudView v = s_view;
    v.page = page;
    v.world = world;
    v.level = level;
    uint32_t who = ld32(P_WHO) & 3;
    v.lives = (int)ld32(P_LIVES + 4 * who);
    v.coins = (int)ld32(P_COINS + 4 * who);
    for (uint32_t i = 0; i < 3; i++)
        v.star[i] = page == HUD_COURSE && ld32(STAR_COINS + 4 * i) != NOT_TAKEN;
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
        rt_log("[hud] page %d, %d-%d, %d lives, %d coins, stars %lu %lu %lu", v.page, v.world + 1, v.level + 1, v.lives, v.coins,
               (unsigned long)ld32(STAR_COINS), (unsigned long)ld32(STAR_COINS + 4), (unsigned long)ld32(STAR_COINS + 8));
    }
#endif
    if (s_drop) {
        s_drop = 0;
        if (s_item && page == HUD_COURSE && next == SCENE_NONE && !g_menu_open)
            drop(c);
    }
    static int was;
    if (page != was && page != HUD_COURSE && s_item != s_saved)
        reserve_file(1);
    was = page;
}
