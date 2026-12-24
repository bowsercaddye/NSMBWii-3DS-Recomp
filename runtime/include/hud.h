/* The lower screen while playing: course, lives, coins, and an item in reserve. */
#pragma once
#include "ppc_context.h"
#include "hud_art.h"

/* once per step of the game, on its thread */
void hud_step(PPCContext *c);
/* the screen was touched there */
void hud_touch(int x, int y);
/* what to draw now; 1 with pictures, 0 without (not this version's disc, no
 * memory), -1 while that is not known */
int hud_view(HudView *v);
void hud_ready(int ok);
/* is the player on a world's map? */
int hud_on_map(void);
/* the thread that draws it: platform_3ds.c */
void plat_hud_start(void);
