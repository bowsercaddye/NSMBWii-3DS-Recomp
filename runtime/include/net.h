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
