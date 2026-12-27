/* Who plays, with one player.
 *
 * The game asks everybody but the first player who they want to be, in the
 * window that comes after "2", "3" or "4" players. With "1" it goes straight
 * on, and that one is Mario. Here "1" leads to the same window: one character
 * in the middle, the arrows of the other players' boxes at the sides, and the
 * four take turns with left and right.
 *
 * The window (dNumberOfPeopleChange_c) does all of it itself for one player
 * but the choice: it never waits for the first one. So only its state
 * "NowEntrantRecruit" is ours, and the "Start Game" button that comes after it
 * for several players is left out.
 *
 * Two consoles that play together keep the game's own rule, where the first
 * player is Mario: the second may join on the map as one of the others. */
#include "runtime.h"
#include "net.h"
#include "guest_ram.h"
#include "ppc_funcs.h"

typedef void (*orig_t)(PPCContext *c);

#define G(off)       ld32(0x80430000u - (off))
#define INFO         G(24708)            /* dInfo_c: +900 who takes part */
#define MODE         G(24704)            /* 0x10: Free-for-All and Coin Battle */
#define PADS         G(24752)            /* the remotes: +4 each one's keys, there +28 pressed now */
#define PAD_FIRST    G(23452)            /* the first player's */
#define KEYS         G(23448)
#define SOUNDS       G(23416)
#define P_WHO        0x80354E60u         /* the character of each player */

/* dScGameSetup_c */
#define SETUP_STATE  116u
#define SETUP_WINDOW 184u
#define SETUP_NUMBER 208u                /* dSelectPlayer_c: +619 done, +620 players - 1, +624 1 or -1: back */
#define ST_CONNECTION 0x84C6F040u
/* dSelectPlayer_c */
#define NUMBER_STATE 112u
#define ST_BUTTON    0x84C62F40u
/* dNumberOfPeopleChange_c */
#define W_ARROW      148u
#define W_INDICATOR  164u
#define W_STATE      1436u
#define W_TITLE      1544u
#define W_REMOTES    1592u               /* a picture beside "Add Wii Remote" */
#define W_MODEL      1612u               /* the four characters */
#define W_OPEN       1662u
#define W_PAIRING    1664u               /* "+" adds a remote */
#define W_PLAYERS    1732u
#define W_BACK       1736u
#define W_SHOWN      1760u               /* who each player is, */
#define W_PLACE      1776u               /* and at each place */
#define ST_RECRUIT   0x84C61FA8u
#define ST_EXIT      0x84C62168u

/* a character there */
#define ST_HOP       0x84C6DDE0u
#define HOP_STEPS    40

#define KEY_RIGHT 4u
#define KEY_LEFT  8u
#define KEY_OK    0x900u

static int s_on, s_said;
static uint32_t s_height;               /* in front of a box, not in it */

static int pressed(PPCContext *c, uint32_t keys)
{
    c->r[3] = KEYS;
    c->r[4] = keys;
    ppc_call_indirect(c, ld32(ld32(c->r[3]) + 32));
    return c->r[3] != 0;
}

static void go(PPCContext *c, uint32_t states, uint32_t to)
{
    c->r[3] = states;
    c->r[4] = to;
    ppc_call_indirect(c, ld32(ld32(states) + 24));
}

static void sound(PPCContext *c, uint32_t id)
{
    c->r[3] = SOUNDS;
    c->r[4] = id;
    c->r[5] = 1;
    f_80195380(c);
}

static void show(uint32_t pane, int on) { st8(pane + 187, (uint8_t)((ld8(pane + 187) & 0xFE) | on)); }

/* dSelectPlayer_c, choosing how many: with one, Mario's voice waits for the choice */
void pick_Number(PPCContext *c, orig_t orig)
{
    uint32_t o = c->r[3];
    if (ld32(o + 620) || (MODE & 0x10) || net_live()) {
        orig(c);
        return;
    }
    if (!pressed(c, KEY_OK)) {
        c->r[3] = o;
        orig(c);
        return;
    }
    st32(o + 624, 1);
    go(c, o + NUMBER_STATE, ST_BUTTON);
}

/* dScGameSetup_c, that window has closed */
void pick_StartMember(PPCContext *c, orig_t orig)
{
    uint32_t o = c->r[3], n = ld32(o + SETUP_NUMBER);
    s_on = ld8(n + 619) && ld32(n + 624) == 1 && !ld32(n + 620) && !(MODE & 0x10) && !net_live();
    if (!s_on) {
        orig(c);
        return;
    }
    uint32_t info = INFO, w = ld32(o + SETUP_WINDOW);
    for (int i = 0; i < 4; i++)
        st32(info + 900 + i * 4, i ? 0 : 3);
    st8(w + W_OPEN, 1);
    st32(w + W_PLAYERS, 1);
    s_said = 0;
    go(c, o + SETUP_STATE, ST_CONNECTION);
}

/* the window is made ready */
void pick_Setup(PPCContext *c, orig_t orig)
{
    uint32_t w = c->r[3];
    for (uint32_t i = 0; i < 4; i++)     /* one that was not shown is still told to go */
        st8(ld32(w + W_MODEL + i * 4) + 617, 0);
    orig(c);
    show(ld32(ld32(ld32(w + W_REMOTES) + 12) + 12), !s_on);
    if (s_on) {                          /* "Select Players", as before */
        f_800CDC60(c);
        c->r[4] = c->r[3];
        c->r[3] = ld32(w + W_TITLE);
        c->r[5] = 0x6C;
        c->r[6] = 0x1E;
        c->r[7] = 0;
        c->cr[1].eq = 0;
        f_800C9A60(c);
    }
}

/* the first character is put in its place at every step: the others with it */
void pick_Place(PPCContext *c, orig_t orig)
{
    uint32_t w = c->r[3];
    orig(c);
    if (s_on)
        for (uint32_t i = 1; i < 4; i++) {
            uint32_t first = ld32(w + W_MODEL), m = ld32(w + W_MODEL + i * 4);
            for (uint32_t k = 0; k < 12; k += 4)
                st32(m + 172 + k, ld32(first + 172 + k));
        }
}

/* the window has opened: everybody is in already, but not yet as who */
void pick_Opened(PPCContext *c, orig_t orig)
{
    if (s_on)
        go(c, c->r[3] + W_STATE, ST_RECRUIT);
    else
        orig(c);
}

/* "NowEntrantRecruit" begins */
void pick_Begin(PPCContext *c, orig_t orig)
{
    uint32_t w = c->r[3];
    orig(c);
    if (!s_on)
        return;
    uint32_t arrow = ld32(w + W_ARROW), ind = ld32(w + W_INDICATOR);
    st8(w + W_PAIRING, 0);
    st32(arrow + 612, 2);                /* both sides */
    st32(arrow + 600, 0);
    st8(arrow + 619, 0);
    st8(arrow + 617, 1);
    st32(ind + 572, 0);
    st32(ind + 584, 3);
    st32(ind + 588, 2);                  /* "OK" */
    st8(ind + 569, 1);
    show(ld32(ld32(ld32(ind + 524) + 12) + 12), 0); /* the lights of a remote */
    st8(ld32(w + W_MODEL) + 618, 1);     /* Mario hops for the first remote's "2": not yet */
    s_height = ld32(ld32(w + W_MODEL) + 604);
}

static void leave(uint32_t w)
{
    s_on = 0;
    st8(ld32(w + W_MODEL) + 618, 0);
    st8(ld32(w + W_ARROW) + 619, 1);
    st8(ld32(w + W_INDICATOR) + 569, 0);
}

static void choose(PPCContext *c, uint32_t w, uint32_t who)
{
    static const uint16_t voice[4] = {0x323, 0x365, 0x3AC, 0x3F2};
    uint32_t m = ld32(w + W_MODEL + who * 4);
    sound(c, 0x79);
    sound(c, voice[who]);
    go(c, m + 300, ST_HOP);
    st32(w + W_SHOWN, who);
    st32(w + W_PLACE, who);
    st8(ld32(w + W_ARROW) + 619, 1);
    st8(ld32(w + W_INDICATOR) + 569, 0);
    s_said = HOP_STEPS;
}

/* .. and every step of it */
void pick_Step(PPCContext *c, orig_t orig)
{
    uint32_t w = c->r[3], who = ld32(w + W_SHOWN) & 3;
    if (!s_on) {
        orig(c);
        return;
    }
    uint32_t m = ld32(w + W_MODEL + who * 4);
    st32(m + 604, s_height);
    if (s_said) {
        if (--s_said)
            return;
        leave(w);
        st32(w + W_BACK, 0);
        go(c, w + W_STATE, ST_EXIT);
        return;
    }
    f_934375B0(c);                       /* back? */
    if (c->r[3]) {
        leave(w);
        c->r[3] = w;
        orig(c);
        return;
    }
    if (pressed(c, KEY_OK)) {
        choose(c, w, who);
        return;
    }
    uint32_t keys = ld32(ld32(PADS + 4 + PAD_FIRST * 4) + 28) & (KEY_LEFT | KEY_RIGHT);
    if (keys != KEY_LEFT && keys != KEY_RIGHT)
        return;
    st8(m + 609, 0);
    who = (who + (keys == KEY_RIGHT ? 1 : 3)) & 3;
    m = ld32(w + W_MODEL + who * 4);
    st8(m + 609, 1);
    st32(m + 604, s_height);
    st32(w + W_SHOWN, who);
    st32(w + W_PLACE, who);
    st32(ld32(w + W_ARROW) + 600, keys == KEY_RIGHT ? 2 : 1);
    sound(c, 0x78);
}

/* ------------------------------------------------------ and on the map */

/* There the first player is always Mario: his model is made without asking who
 * it is, and so is that of the choice of worlds. */
static int s_type = -1, s_who = -1;

void pick_MapMake(PPCContext *c, orig_t orig)
{
    s_type = (int)(ld32(P_WHO) & 3);     /* dPyMdlMng_c::ModelType_e: the first four are the characters */
    orig(c);
    s_type = -1;
}

void pick_MapDress(PPCContext *c, orig_t orig)
{
    s_who = (int)(ld32(P_WHO) & 3);
    orig(c);
    s_who = -1;
}

/* dPyMdlMng_c::dPyMdlMng_c(this, type) */
void pick_Model(PPCContext *c, orig_t orig)
{
    if (s_type >= 0)
        c->r[4] = (uint32_t)s_type;
    orig(c);
}

/* dPyMdlMng_c::create(this, who, power, scene) */
void pick_Look(PPCContext *c, orig_t orig)
{
    if (s_who >= 0)
        c->r[4] = (uint32_t)s_who;
    orig(c);
}

/* the same with what he says there (SE_VOC_MA_CS_*; SE_VOC_LU_, _KO_ and _KO2_ have the same order) */
uint32_t pick_voice(uint32_t id)
{
    static const uint8_t to[4] = {0, 71, 142, 212};
    return (id >= 805 && id <= 815) || id == 863 ? id + to[ld32(P_WHO) & 3] : id;
}
