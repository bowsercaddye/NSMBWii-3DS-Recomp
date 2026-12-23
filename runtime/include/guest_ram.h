/* Guest RAM backed on demand (-DRT_LAZY_RAM: the 3DS builds).
 *
 * The game wants 88 MiB of guest RAM but holds about half of it at a time: its
 * heaps have fixed, generous sizes. Here both banks are only address space,
 * and host memory is committed page by page as the game's own allocator hands
 * blocks out. Pages of freed blocks stay committed but idle, and are given
 * back only when a commit fails, so a busy heap costs no system calls.
 *
 * With the memory of a New 3DS all of it is committed at start instead. */
#pragma once
#include <stdint.h>

/* Set before main from the memory the system gave the title (platform_3ds.c):
 * one program for both consoles, and this picks the sizes. */
#ifdef __3DS__
extern int g_old3ds;
#else
#define g_old3ds 0
#endif

#ifdef RT_LAZY_RAM
int  gram_init(uint8_t **mem1, uint8_t **mem2);
int  gram_commit(uint32_t guest, uint32_t len);   /* 0 = ok */
void gram_idle(uint32_t guest, uint32_t len);     /* whole pages inside the range */
void gram_drop(uint32_t guest, uint32_t len);     /* idle pages inside the range: free them now */
void gram_zero(uint32_t guest, uint32_t len);     /* memset 0; skips pages with no memory */
int  gram_backed(uint32_t guest);
void gram_log(void);
#endif
