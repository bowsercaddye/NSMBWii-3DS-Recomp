/* Between net.c (the game in step) and net_3ds.c (the wireless) */
#pragma once
#include <stdint.h>

#define NET_VERSION 5                /* change it with anything that changes a step */

#define NET_PACKET 256               /* bytes of a step packet at most */

int net_link_send(const void *p, uint32_t n);   /* negative: not sent. Only the last one counts */
int net_link_recv(void *p, uint32_t n);         /* bytes of the next step packet; 0: none */
int net_link_alive(void);
void net_link_lost(void);
void net_link_stats(char *out, uint32_t n);     /* since the last time, for the log */
void net_set_seed(uint32_t seed);
