/* Local wireless for two players.
 *
 * Nothing of the picture or the game's state is sent. Both consoles run the
 * whole game, start it from the same save and random seed, and exchange only
 * the buttons: a step runs when both consoles' buttons for it are known. The
 * game then does the same on both, as long as nothing else that differs gets
 * into it:
 *
 *  - the buttons: read once a step, used DELAY steps later on both consoles.
 *  - loading: the disc thread has to be idle at the end of every step, so that
 *    a file is there at the same step on both.
 *  - the clock: the game takes its random seed from it (net_random_seed).
 *  - the music: enemies dance to its beat and the sound runs on real time, so
 *    the host's beat travels with its buttons (net_BgmInfo).
 *  - pictures: what is drawn gets into the game (a player in his bubble comes
 *    back to where the last picture had him), so both draw after the same steps,
 *    as often as the slower one can (hle_main.c).
 *  - a new scene: it opens when both consoles have drawn it (frame_skip.c).
 *  - the lower screen: the host's menu and both players' touches on the item in
 *    reserve travel with the buttons. The menu does not stop the game.
 *  - the save: the host's, copied to the other console before the start. That
 *    one keeps it apart from its own, in net_save/.
 *
 * Every step has a fingerprint of the random generators and the players. They
 * are compared, and the log says at which step the two games parted.
 *
 *   net_mode   1 host, 2 join: without asking, for tests
 *   net_trace  the fingerprints of each step to net_trace.txt
 *   net_test   one console: both players from the pad script, and the
 *              fingerprints to net_trace.txt. Two runs must give the same file
 */
#include <stdio.h>
#include <stdlib.h>
#include "net.h"
#include "net_link.h"
#include "menu.h"
#include "hud.h"
#include "platform.h"
#include "guest_ram.h"
#include "ppc_funcs.h"

#define DELAY NET_DELAY
#define HIST 64
#define SENT 12                      /* steps in a packet: at least 2 * DELAY + 1 */
#define LOST_US 25000000             /* a slow card can take a while over a course */
#define RESEND_US 20000
#define SEND_EVERY 2                 /* steps: a packet has SENT of them, and DELAY is time enough */

#define SD_RND_GAME (-22332)         /* dGameCom's random state; small data, off r13 */
#define SD_RND_LIB  (-21232)
#define SD_BGM_TEMPO (-32082)
#define SD_BGM_BEAT  (-22807)        /* 3 bytes */
#define SD_SOUND (-20984)            /* the sound manager */
#define SD_NAND (-22216)             /* dNandThread_c: its command is at +116 */
#define SD_DVD_THREAD (-21092)
#define SD_DVD_QUEUE  (-21076)
#define PLAYER_IDS 0x80354E10u
#define EXECUTE_LIST 0x80377A34u

int g_net;

enum { READY = 1, DROP = 2, UI = 4 };
typedef struct { uint16_t pad, tempo; uint8_t beat[3], playing, flags, rate; int16_t tilt; uint32_t order; } Turn;
typedef struct {
    uint32_t magic, last;            /* turns [last - SENT + 1, last] */
    uint32_t print_step, print;
    Turn turn[SENT];
} StepPacket;
_Static_assert(sizeof(StepPacket) <= NET_PACKET, "a step packet has to fit");
#define STEP_MAGIC 0x4E534D31u

static Turn s_mine[HIST], s_theirs[HIST];
static uint32_t s_step, s_have;      /* this step; the other's turns below this are here */
static uint32_t s_print[HIST], s_their_print, s_their_print_step;
static uint32_t s_seed = 0x2F6E2B1u, s_seed_calls;
static int s_lost, s_parted;
static uint32_t s_pads[2];
static uint8_t s_flags[2], s_rate;
int pace_wish(void);                 /* hle_main.c */
static Turn s_music_now;             /* what is playing here */
static Turn s_host;                  /* the host's, for this step: beat and sounds */
static uint64_t s_wait_us;
static uint32_t s_waits;

uint32_t net_local_pad(void);        /* hle_input.c */
uint32_t act_player(uint32_t i);     /* actors.c */

void net_set_seed(uint32_t seed) { s_seed = seed; }

static uint32_t turn_pad(const Turn *t) { return t->pad | PAD_TILT(t->tilt); }

uint32_t net_pad(int chan) { return chan < 2 ? s_pads[chan] : 0; }

int net_live(void) { return g_net && !s_lost; }
int net_me(void) { return g_net == NET_JOIN && !s_lost; }
int net_both_ready(void) { return s_flags[0] & s_flags[1] & READY; }
uint32_t net_order(void) { return s_host.order; }
int net_drops(void) { return (s_flags[0] & DROP ? 1 : 0) | (s_flags[1] & DROP ? 2 : 0); }
int net_rate(void) { return s_rate < 10 || s_rate > 60 ? 30 : s_rate; }
int net_ui(void) { return (s_flags[0] & UI) != 0; }

/* -------------------------------------------------------------- the steps */

static void send_turns(void)
{
    StepPacket p = {STEP_MAGIC, s_step + DELAY, s_step ? s_step - 1 : 0, 0, {{0}}};
    p.print = s_print[p.print_step % HIST];
    for (uint32_t i = 0; i < SENT; i++) {
        uint32_t at = p.last - (SENT - 1) + i;
        if ((int32_t)at >= 0)
            p.turn[i] = s_mine[at % HIST];
    }
    net_link_send(&p, sizeof p);
}

static void check_print(void)
{
    uint32_t n = s_their_print_step;
    if (s_parted || !n || n >= s_step || s_step - n >= HIST || s_print[n % HIST] == s_their_print)
        return;
    s_parted = 1;
    rt_log("[net] THE GAMES PARTED at step %lu: %08lX here, %08lX there", (unsigned long)n,
           (unsigned long)s_print[n % HIST], (unsigned long)s_their_print);
}

static void receive_turns(void)
{
    StepPacket p;
    int n;
    while ((n = net_link_recv(&p, sizeof p)) > 0) {
        if (n != sizeof p || p.magic != STEP_MAGIC)
            continue;
        for (uint32_t i = 0; i < SENT; i++) {
            uint32_t at = p.last - (SENT - 1) + i;
            if (at == s_have && (int32_t)at >= 0) {
                s_theirs[at % HIST] = p.turn[i];
                s_have++;
            }
        }
        if (p.print_step > s_their_print_step) {
            s_their_print_step = p.print_step;
            s_their_print = p.print;
        }
        check_print();
    }
}

/* the guest's other threads, the sound above all, go on meanwhile */
static void wait_a_little(PPCContext *c, uint32_t us)
{
    g_rt_pending = 1;
    if (c->msr & MSR_EE)
        rt_poll_slow(c);
    plat_sleep_us(us);
}

/* ---------------------------------------- "is this sound still playing?"
 *
 * The title screen and some scenes wait for a sound to end, and sounds run on
 * real time. The host's answer counts: the sounds asked about lately have a
 * place in a table, the same one on both consoles, and the host's turns say
 * which of them play. Until the first answer about a sound is there it does. */
#define ASKS 8
static struct { uint32_t id, since, asked; } s_ask[ASKS];
static int s_sampling;

static uint8_t sounds_playing(PPCContext *c)
{
    uint8_t bits = 0;
    uint32_t mgr = ld32(c->r[13] + (uint32_t)SD_SOUND);
    PPCContext saved = *c;
    s_sampling = 1;
    for (int i = 0; i < ASKS && mgr; i++) {
        if (!s_ask[i].id || s_step - s_ask[i].asked > 1)
            continue;
        c->r[3] = mgr;
        c->r[4] = s_ask[i].id;
        c->lr = 0x800E4E5Cu;
        f_80196600(c);
        bits |= (uint8_t)((c->r[3] != 0) << i);
        *c = saved;
    }
    s_sampling = 0;
    return bits;
}

/* CheckIfPlayingSound(mgr, id) */
void net_sound_playing(PPCContext *c, void (*orig)(PPCContext *))
{
    if (!g_net || s_sampling || (c->lr >= 0x80190000u && c->lr < 0x801AB000u)) {
        orig(c);
        return;
    }
    uint32_t id = c->r[4];
    int k = 0;
    for (int i = 0; i < ASKS; i++) {
        if (s_ask[i].id == id) {
            k = i;
            break;
        }
        if (s_ask[i].asked < s_ask[k].asked)
            k = i;                           /* the one not asked about for longest */
    }
    if (s_ask[k].id != id || s_step - s_ask[k].asked > 1) {
        s_ask[k].id = id;
        s_ask[k].since = s_step;
    }
    s_ask[k].asked = s_step;
    if (g_net == NET_TEST)
        c->r[3] = s_step - s_ask[k].since < 30;
    else
        c->r[3] = s_step > s_ask[k].since + DELAY ? s_host.playing >> k & 1 : 1;
}

uint32_t net_step_begin(PPCContext *c)
{
    static uint64_t own_us;
    uint64_t took = 0, begin = plat_time_us();
    if (!g_net)
        return 0;
    Turn t = {0};
    uint32_t pad = net_local_pad();
    t.pad = (uint16_t)pad;
    t.tilt = PAD_TILT_OF(pad);
    t.tempo = s_music_now.tempo;
    memcpy(t.beat, s_music_now.beat, 3);
    if (g_net != NET_TEST)
        t.playing = sounds_playing(c);
    uint32_t order = menu_order();       /* taken in any case: one from before is not for later */
    t.order = g_net == NET_JOIN && !s_lost ? 0 : order;
    t.flags = (uint8_t)((scene_ready() ? READY : 0) | (hud_let_go() ? DROP : 0) | (g_opt_ui ? UI : 0));
    t.rate = (uint8_t)pace_wish();
    s_mine[(s_step + DELAY) % HIST] = t;

    if (g_net == NET_TEST) {
        s_pads[0] = turn_pad(&s_mine[s_step % HIST]);
        s_pads[1] = s_step >= 7 ? turn_pad(&s_mine[(s_step - 7) % HIST]) : 0;   /* the same, a little later */
        memset(&s_host, 0, sizeof s_host);
        s_host.tempo = 120;
        s_host.beat[1] = s_step % 32 == 0;
        s_host.order = s_mine[s_step % HIST].order;
        s_flags[0] = s_flags[1] = s_step % 40 == 0 ? READY : 0;      /* a renderer that is always as fast */
        return 0;
    }
    if (!s_lost) {
        if (s_step % SEND_EVERY == 0)
            send_turns();
        receive_turns();
        uint64_t t0 = plat_time_us(), sent = t0;
        own_us += t0 - begin;
        while (s_have <= s_step) {
            wait_a_little(c, 300);
            receive_turns();
            uint64_t now = plat_time_us();
            if (now - sent >= RESEND_US) {
                send_turns();
                sent = now;
            }
            if (now - t0 > (s_step < 600 ? 2u : 1u) * (uint64_t)LOST_US || (now - t0 > 100000 && !net_link_alive())) {
                s_lost = 1;
                net_link_lost();
                rt_log("[net] connection lost at step %lu: going on alone", (unsigned long)s_step);
                break;
            }
        }
        took = plat_time_us() - t0;
        s_wait_us += took;
        s_waits += took > 2000;
        if (s_step % 600 == 599) {
            rt_log("[net] step %lu: waited %.1f ms a step for the other console, %lu times over 2 ms; %d pictures a second here, %d for both%s",
                   (unsigned long)s_step, s_wait_us / 600000.0, (unsigned long)s_waits, pace_wish(), net_rate(), s_parted ? ", PARTED" : "");
            char link[128];
            net_link_stats(link, sizeof link);
            rt_log("[net] wireless: %s; the game's own thread %.2f ms a step", link, own_us / 600000.0);
            own_us = 0;
            s_wait_us = 0;
            s_waits = 0;
        }
    }
    /* whoever is left alone goes on as the first player */
    const Turn *mine = &s_mine[s_step % HIST], *theirs = &s_theirs[s_step % HIST];
    const Turn *host = g_net == NET_HOST || s_lost ? mine : theirs;
    s_pads[0] = turn_pad(host);
    s_pads[1] = s_lost ? 0 : turn_pad(g_net == NET_HOST ? theirs : mine);
    s_host = *host;
    s_rate = mine->rate < theirs->rate || s_lost ? mine->rate : theirs->rate;
    s_flags[0] = host->flags;
    s_flags[1] = s_lost ? 0 : g_net == NET_HOST ? theirs->flags : mine->flags;
    return (uint32_t)took;
}

/* The disc thread has done all it was asked to -- no requests in its list, and
 * it sleeps until there is one -- and the save thread too. */
static int loading(PPCContext *c)
{
    uint32_t t = ld32(c->r[13] + (uint32_t)SD_DVD_THREAD), q = ld32(c->r[13] + (uint32_t)SD_DVD_QUEUE);
    uint32_t nand = ld32(c->r[13] + (uint32_t)SD_NAND);
    if (nand && ld32(nand + 116))
        return 1;
    if (!t || !q)
        return 0;
    uint32_t os = ld32(t + 8);
    return ld32(q + 0x18) != 0 || ld16(os + 0x2C8) != 4 || ld32(os + 0x2DC) != q + 0x20;
}

static uint32_t mix(uint32_t h, uint32_t v) { return (h ^ v) * 16777619u; }

void net_step_end(PPCContext *c)
{
    if (!g_net)
        return;
    static uint32_t load_waits;
    uint64_t t0 = plat_time_us();
    if (loading(c)) {
        load_waits++;
        while (loading(c)) {
            wait_a_little(c, 100);
            if (plat_time_us() - t0 > 10000000) {
                rt_log("[net] the disc thread does not come to rest");
                break;
            }
        }
    }
    uint32_t rnd = ld32(c->r[13] + (uint32_t)SD_RND_GAME), rnd2 = ld32(c->r[13] + (uint32_t)SD_RND_LIB);
    uint32_t h = mix(mix(2166136261u, rnd), rnd2), pos[4] = {0}, count = 0, names = 0;
    for (uint32_t i = 0; i < 2; i++) {
        uint32_t p = act_player(i);
        if (p) {
            pos[i * 2] = ld32(p + 0xAC);
            pos[i * 2 + 1] = ld32(p + 0xB0);
        }
    }
    for (uint32_t n = ld32(EXECUTE_LIST); n && count < 2000; n = ld32(n + 4), count++) {
        uint32_t obj = ld32(n + 8);
        if (obj)
            names = mix(names, ld16(obj + 8));
    }
    for (int i = 0; i < 4; i++)
        h = mix(h, pos[i]);
    h = mix(mix(h, names), count);
    s_print[s_step % HIST] = h;
#ifdef RT_TRACE_ENABLED
    /* net_dump: the game functions entered in the 8 steps around this one */
    static int around = -1;
    static uint32_t from;
    if (around < 0)
        around = rt_debug_num("net_dump", 1);
    if (around > 1 && s_step + 4 >= (uint32_t)around && s_step < (uint32_t)around + 4) {
        static FILE *d;
        if (!d)
            d = fopen("sdmc:/3ds/nsmbw/net_dump.txt", "w");
        uint32_t end = g_trace_pos;
        rt_log("[net] dump of step %lu: %lu entries", (unsigned long)s_step, (unsigned long)(end - from));
        for (uint32_t i = from; d && i != end; i++) {
            uint32_t a = g_trace_ring[i & RT_TRACE_MASK];
            if (a < 0x80170000u || a >= 0x93400000u)
                fprintf(d, "%lu %08lX\n", (unsigned long)s_step, (unsigned long)a);
        }
        if (d)
            fflush(d);
    }
    from = g_trace_pos;
#endif
    static int trace = -1;
    if (trace < 0)
        trace = g_net == NET_TEST || rt_debug_flag("net_trace");
    if (trace) {
        static FILE *f;
        char path[128];
        if (!f) {
            snprintf(path, sizeof path, "%snet_trace.txt", plat_data_dir());
            f = fopen(path, "w");
        }
        uint32_t fader = ld32(c->r[13] + (uint32_t)-21056);
        if (f && fader) {
            fprintf(f, "%lu %08lX %08lX %08lX %08lX %08lX %08lX %lu %08lX %04lX fader %04lX %lu %lu %lu\n", (unsigned long)s_step, (unsigned long)rnd,
                    (unsigned long)rnd2, (unsigned long)pos[0], (unsigned long)pos[1], (unsigned long)pos[2],
                    (unsigned long)pos[3], (unsigned long)count, (unsigned long)names, (unsigned long)s_pads[0],
                    (unsigned long)(ld32(fader) & 0xFFFF), (unsigned long)ld32(fader + 4), (unsigned long)ld16(fader + 12),
                    (unsigned long)ld32(fader + 436));
            if (s_step % 300 == 299) {
                fflush(f);
                rt_log("[net] step %lu, %lu steps waited for the disc", (unsigned long)s_step, (unsigned long)load_waits);
            }
        }
    }
    s_step++;
}

/* ------------------------------------------- what else gets into the game */

/* 800D9760: a hash of the clock and the remotes' noise, for the random seed */
void net_random_seed(PPCContext *c, void (*orig)(PPCContext *))
{
    if (!g_net) {
        orig(c);
        return;
    }
    uint32_t x = s_seed + ++s_seed_calls * 0x9E3779B9u;
    x = (x ^ x >> 16) * 0x85EBCA6Bu;
    x = (x ^ x >> 13) * 0xC2B2AE35u;
    c->r[3] = x ^ x >> 16;
}

/* dAudio::updateBgmInfo */
void net_BgmInfo(PPCContext *c, void (*orig)(PPCContext *))
{
    orig(c);
    if (!g_net)
        return;
    uint32_t tempo = c->r[13] + (uint32_t)SD_BGM_TEMPO, beat = c->r[13] + (uint32_t)SD_BGM_BEAT;
    s_music_now.tempo = ld16(tempo);
    st16(tempo, s_host.tempo ? s_host.tempo : 120);
    for (uint32_t i = 0; i < 3; i++) {
        s_music_now.beat[i] = ld8(beat + i);
        st8(beat + i, s_host.beat[i]);
    }
}

#ifndef __3DS__                      /* the wireless is in net_3ds.c */
void net_menu(void) { g_net = rt_debug_flag("net_test") ? NET_TEST : NET_OFF; }
int net_link_send(const void *p, uint32_t n) { (void)p; (void)n; return -1; }
int net_link_recv(void *p, uint32_t n) { (void)p; (void)n; return 0; }
int net_link_alive(void) { return 0; }
void net_link_lost(void) {}
void net_link_stats(char *out, uint32_t n) { snprintf(out, n, "none"); }
void net_shutdown(void) {}
#endif
