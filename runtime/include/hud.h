/* The lower screen while playing: course, lives, coins, and an item in reserve. */
#pragma once
#include "ppc_context.h"
#include "hud_art.h"

/* once per step of the game, on its thread */
void hud_step(PPCContext *c);
/* the screen was touched there */
void hud_touch(int x, int y);
int hud_let_go(void);                     /* 1: it was, since the last call */
/* what to draw now; 1 with pictures, 0 without (not this version's disc, no
 * memory), -1 while that is not known */
int hud_view(HudView *v);
void hud_ready(int ok);
/* is the player on a world's map? */
int hud_on_map(void);
/* frame_skip.c: this console has drawn all of the scene that is to open */
int scene_ready(void);
/* the thread that draws it: platform_3ds.c */
void plat_hud_start(void);
