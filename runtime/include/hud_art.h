/* The pictures of the lower screen: what the player sees there while playing. */
#pragma once
#include <stdint.h>

#define HUD_W 320
#define HUD_H 240

enum { HUD_TITLE, HUD_MAP, HUD_COURSE };
/* the powers as the game numbers them; the item that gives one has its number too */
enum { POWER_SMALL, POWER_SUPER, POWER_FIRE, POWER_MINI, POWER_PROPELLER, POWER_PENGUIN, POWER_ICE, POWERS };

typedef struct {
    int page, world, level;               /* both from 0, as in the names of the course files */
    int lives, coins, star[3];
    int score, got, best;                 /* coins: all he has, those of this visit to the course, the most of one */
    int scene, who;                       /* the scenery (hud_scene.h); the character */
    int track, mid;                       /* thousandths of the course behind the player, and its flag; -1: none */
    int light;                            /* 0: black, 32: all of it; not the picture's business */
    int item;                             /* what is in reserve: a power, 0 for nothing */
    int fps10;                            /* pictures a second, times 10 */
    const char *hint[2];                  /* two lines on the map, or NULL */
    const char *note;                     /* a warning on the title page, or NULL */
} HudView;

typedef struct { int x, y, w, h; } HudRect;

#define HUD_ITEM_X 191                    /* the box of the item in reserve */
#define HUD_ITEM_Y 94
#define HUD_ITEM_W 112
#define HUD_ITEM_H 108

/* All of this is for one thread. Reads the fonts and icons from the disc, once;
 * 0 if they cannot be had. */
int hud_art_load(void);
/* Brings the picture up to date and says which parts of it changed (at most
 * `max`, 0 when nothing did). `again` draws it all. A new place is read from
 * the disc: a fraction of a second. */
int hud_art_other(const HudView *v);        /* is that another place than the one drawn? */
int hud_art_draw(const HudView *v, int again, HudRect *r, int max);
/* The menu instead: all of the screen, when it changed. After it, `again`. */
#include "menu.h"
int hud_art_menu(const MenuScreen *m, int again);
/* RGB565, in the order of the 3DS screen: columns from the left, each from the bottom */
const uint16_t *hud_art_pixels(void);
