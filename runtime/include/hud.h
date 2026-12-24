/* The lower screen while playing: course, lives, coins, and an item in reserve. */
#pragma once
#include "ppc_context.h"
#include "hud_art.h"

/* once per step of the game, on its thread */
void hud_step(PPCContext *c);
/* the screen was touched there */
void hud_touch(int x, int y);
/* what to draw now; 0 without pictures (not this version's disc, no memory) */
int hud_view(HudView *v);
