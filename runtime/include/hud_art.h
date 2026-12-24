/* The pictures of the lower screen: what the player sees there while playing. */
#pragma once
#include <stdint.h>

#define HUD_W 320
#define HUD_H 240

enum { HUD_TITLE, HUD_MAP, HUD_COURSE, HUD_LOADING };
/* the powers as the game numbers them; the item that gives one has its number too */
enum { POWER_SMALL, POWER_SUPER, POWER_FIRE, POWER_MINI, POWER_PROPELLER, POWER_PENGUIN, POWER_ICE, POWERS };

typedef struct {
    int page, world, level;               /* both from 0, as in the names of the course files */
    int lives, coins, star[3];
    int item;                             /* what is in reserve: a power, 0 for nothing */
    int fps10;                            /* pictures a second, times 10 */
    const char *note;                     /* a warning on the title page, or NULL */
} HudView;

typedef struct { int x, y, w, h; } HudRect;

#define HUD_ITEM_X 174                    /* the box of the item in reserve */
#define HUD_ITEM_Y 50
#define HUD_ITEM_W 96

/* The game's thread: reads the fonts and icons from the disc once, and the
 * pictures of a course when it changes. 0 if they cannot be had. */
int hud_art_load(void);
void hud_art_course(int world, int level);
/* The thread that draws: brings the picture up to date and says which parts of
 * it changed (at most `max`, 0 when nothing did). `again` draws it all. */
int hud_art_draw(const HudView *v, int again, HudRect *r, int max);
/* The menu instead: all of the screen, when it changed. After it, `again`. */
#include "menu.h"
int hud_art_menu(const MenuScreen *m, int again);
/* RGB565, in the order of the 3DS screen: columns from the left, each from the bottom */
const uint16_t *hud_art_pixels(void);
