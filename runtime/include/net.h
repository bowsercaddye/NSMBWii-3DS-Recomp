/* Two consoles play one game over local wireless: see net.c */
#pragma once
#include "runtime.h"

enum { NET_OFF, NET_HOST, NET_JOIN, NET_TEST };
extern int g_net;                    /* one of these; fixed before the game starts */

void net_menu(void);                 /* before the game starts: alone, host or join */
uint32_t net_step_begin(PPCContext *c); /* both consoles' buttons for this step; us waited */
void net_step_end(PPCContext *c);    /* everything loaded; the step's fingerprint */
uint32_t net_pad(int chan);          /* PAD_ bits of a player in this step */
void net_shutdown(void);

/* What a console decides by itself -- the menu, a touch, how far its renderer
 * is -- reaches the game on both at the same step, or not at all. */
#define NET_DELAY 5                  /* steps until a button counts, 83 ms */
int net_live(void);                  /* two consoles in step: 0 alone, also after a lost connection */
int net_me(void);                    /* which player this console is: 0 or 1 */
int net_both_ready(void);            /* both have drawn all of the new scene */
uint32_t net_order(void);            /* menu.c: what the first player chose there, 0: nothing */
int net_drops(void);                 /* hud.c: a bit for each player who lets the item in reserve go */
int net_rate(void);                  /* pictures a second for both, 10 to 60 */
int net_ui(void);                    /* the first player's g_opt_ui */
