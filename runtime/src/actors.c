/* Looking a player or an object up by its number. The game does it all the
 * time: every spark of 8-1's volcano, 500 of them, asks for a player in every
 * step, and three functions of its own took the way through a list for each. */
#include "runtime.h"
#include "guest_ram.h"
#include "ppc_context.h"

#define PLAYER_IDS   0x80354E10u          /* daPyMng_c: the number of each player's object */
#define BY_ID        0x80377A70u          /* eight lists of {.., next, object}, by the number's low bits */

static uint32_t find(uint32_t id)
{
    for (uint32_t n = ld32(BY_ID + ((id & 7) << 3)); n; n = ld32(n + 4)) {
        uint32_t o = ld32(n + 8);
        if (ld32(o) == id)
            return o;
    }
    return 0;
}

void act_ById(PPCContext *c)
{
    c->r[3] = find(c->r[3]);
}

void act_Player(PPCContext *c)
{
    c->r[3] = find(ld32(PLAYER_IDS + (c->r[3] << 2)));
}

uint32_t act_player(uint32_t i)
{
    return find(ld32(PLAYER_IDS + (i << 2)));
}
