/* The menu on the lower screen of the 3DS: held SELECT opens it. */
#pragma once
#include <stdint.h>
#include "ppc_context.h"

/* what the player chose; kept in "options.txt" in the data folder */
extern volatile int g_opt_fps;            /* most pictures a second, 0: no limit */
extern volatile int g_opt_steps;          /* most steps for one picture, 0: the console's own */
extern volatile int g_opt_volume;         /* percent */
extern volatile int g_opt_stereo;         /* 0: both sides the same, mixed by the sound chip */
extern volatile int g_opt_ui;             /* counters on the upper screen, 0: as on the Wii, 1: as in NSMB 2 */
extern volatile int g_opt_fine;           /* the upper screen's picture drawn finer than the screen is */
extern volatile int g_menu_open;          /* the game stands still meanwhile */

/* once a second, from hle_main.c */
extern volatile float g_stat_fps, g_stat_steps;

enum {
    MENU_UP = 1 << 0, MENU_DOWN = 1 << 1, MENU_LEFT = 1 << 2, MENU_RIGHT = 1 << 3,
    MENU_OK = 1 << 4, MENU_BACK = 1 << 5, MENU_PREV = 1 << 6, MENU_NEXT = 1 << 7,
    MENU_SELECT = 1 << 8,
};

void menu_load(void);
/* once per retrace: keys pressed since the last call and held, and where the
 * screen was touched (pixels, or -1). Returns 1 for a short press of SELECT,
 * the Wii remote's minus. */
int menu_input(uint32_t down, uint32_t held, int touch_x, int touch_y);
/* once per step of the game, where it may be told to change scene */
void menu_step(PPCContext *c);
uint32_t menu_order(void);                /* what was chosen there since the last call, 0: nothing */
/* the screen as text, 30 rows of 40, with a colour for each cell; 0: nothing
 * changed since the last call */
enum { MC_TEXT, MC_TITLE, MC_BUTTON, MC_ON, MC_FOCUS, MC_NOTE };
typedef struct { char ch[30][40]; uint8_t color[30][40]; } MenuScreen;
int menu_draw(MenuScreen *m);

void pick_share(void);                    /* pick.c: for one player, one set of lives, coins and power-up */
