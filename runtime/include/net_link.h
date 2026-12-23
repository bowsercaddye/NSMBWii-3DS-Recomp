/* Between net.c (the game in step) and net_3ds.c (the wireless) */
#pragma once
#include <stdint.h>

#define NET_VERSION 1                /* change it with anything that changes a step */

int net_link_send(const void *p, uint32_t n);   /* negative: not sent */
int net_link_recv(void *p, uint32_t n);         /* bytes of the next step packet; 0: none */
int net_link_alive(void);
void net_link_lost(void);
void net_set_seed(uint32_t seed);
