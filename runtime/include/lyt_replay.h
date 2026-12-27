#ifndef LYT_REPLAY_H
#define LYT_REPLAY_H
#include "ppc_context.h"

/* a layout's draw, repeated when nothing of it has changed (lyt_replay.c) */
void lyt_draw(PPCContext *c, void (*orig)(PPCContext *));

/* hw.c: what the game has sent the graphics processor since a mark. `since`
 * copies as much as there is room for and returns how much there is; 0 when
 * it cannot say. */
uint32_t gx_fifo_mark(void);
uint32_t gx_fifo_since(uint32_t mark, uint8_t *to, uint32_t room);
void gx_fifo_write_block(const uint8_t *b, uint32_t n);

extern uint32_t g_paint_no;               /* hle_lazy.c */
#endif
