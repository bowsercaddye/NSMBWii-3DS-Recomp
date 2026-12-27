/* Wii Remote HLE at the KPAD/WPAD level. The Bluetooth stack (WUD/BTE) never
 * runs: KPADInit is skipped and reads are served from host input.
 *
 * NSMBW holds the remote sideways (D-pad on the left), so a physical
 * direction maps to the rotated WPAD bit: left=UP, right=DOWN, up=RIGHT,
 * down=LEFT. Jump is 2, run/fire is 1, spin is a shake. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "runtime.h"
#include "platform.h"
#include "gx_state.h"
#include "net.h"

#define WPAD_LEFT  0x0001u
#define WPAD_RIGHT 0x0002u
#define WPAD_DOWN  0x0004u
#define WPAD_UP    0x0008u
#define WPAD_PLUS  0x0010u
#define WPAD_2     0x0100u
#define WPAD_1     0x0200u
#define WPAD_B     0x0400u
#define WPAD_A     0x0800u
#define WPAD_MINUS 0x1000u
#define WPAD_HOME  0x8000u

#define WPAD_ERR_NONE           0
#define WPAD_ERR_NO_CONTROLLER -1
#define WPAD_STATE_SETUP        3

/* KPADStatus (0x84 bytes) */
#define KS_HOLD        0x00
#define KS_TRIG        0x04
#define KS_RELEASE     0x08
#define KS_ACC         0x0C
#define KS_ACC_VALUE   0x18
#define KS_ACC_SPEED   0x1C
#define KS_POS         0x20
#define KS_DIST        0x48
#define KS_ACC_VERT    0x54
#define KS_DEV_TYPE    0x5C
#define KS_WPAD_ERR    0x5D
#define KS_DPD_VALID   0x5E
#define KS_DATA_FORMAT 0x5F
#define KS_SIZE        0x84

extern int g_world_map;                  /* map_still.c */
static uint32_t s_prev_hold[4];
static uint32_t s_frame, s_reads[4];

static void stf(uint32_t a, float f)
{
    uint32_t u;
    memcpy(&u, &f, 4);
    st32(a, u);
}

static uint32_t wpad_buttons(uint32_t in)
{
    uint32_t b = 0;
    if (in & PAD_LEFT)  b |= WPAD_UP;
    if (in & PAD_RIGHT) b |= WPAD_DOWN;
    if (in & PAD_UP)    b |= WPAD_RIGHT;
    if (in & PAD_DOWN)  b |= WPAD_LEFT;
    if (in & PAD_JUMP)  b |= WPAD_2;
    if (in & PAD_RUN)   b |= WPAD_1;
    if (in & PAD_PLUS)  b |= WPAD_PLUS;
    if (in & PAD_MINUS) b |= WPAD_MINUS;
    if (in & PAD_A)     b |= WPAD_A;
    if (in & PAD_B)     b |= WPAD_B;
    return b;
}

/* Auto-advance the opening: the wrist strap notice and the Peach cake movie
 * both leave on a button press, so synthesising presses skips them without
 * touching a single asset -- the game still loads everything it expects and
 * simply does not linger. Deleting MovieDemo/Cake.arc or Layout/openingTitle
 * instead risks the scene waiting forever on data that never arrives.
 *
 * The presses have to be pulses. Menus act on the press edge (KS_TRIG below
 * is hold & ~prev), so a button held down counts once and never again.
 *
 * Plus is only sent early, while the movie is on screen: in a level it is the
 * pause button, and a held pause would look exactly like the hang this is
 * meant to avoid. After that only A goes out, which at worst makes Mario jump.
 *
 * Only those two are skipped. From the moment the title screen loads the
 * buttons are the player's: presses there used to pick a save file and enter
 * the map by themselves. A file "skip_intro" in sdmc:/3ds/nsmbw/ holding a
 * frame count goes all the way to the map, for scripted runs; "no_skip_intro"
 * boots normally. */
#define INTRO_PLUS_UNTIL 240u            /* movie only; never once a level is up */
/* A course draws 12,000+ primitives a frame. The opening movie peaks at about
 * 4,200 and the world map sits near 2,500, so an earlier 4,000 threshold let
 * the cake cutscene itself look like gameplay: the auto-advance switched off
 * mid-movie and the intro then played out in full. Sit well above the movie,
 * and count the primitives the game offers, not those drawn: thinning and
 * culling both used to hide the map from this test. */
#define INTRO_GAMEPLAY_PRIMS 9000u
#define INTRO_GAMEPLAY_HOLD  2u          /* each press past here toggles the map's free look */

static uint32_t intro_skip(uint32_t frame)
{
    static int n = -1, done, through;
    if (n < 0) {
        through = rt_debug_num("skip_intro", 0);
#ifndef __3DS__
        if (!through)                    /* a PC is quick enough to watch it */
            done = through = 1;
#endif
        n = rt_debug_flag("no_skip_intro") ? 0 : through ? through : 0x7FFFFFFF;
    }
    if (!through) {
        if (!n || (g_opening != OPENING_BOOT && g_opening != OPENING_MOVIE))
            return 0;
        return (frame % 4) >= 2 ? 0 : WPAD_A | WPAD_2 | WPAD_PLUS;
    }
    if (g_world_map)
        done = 1;
    /* Stop for good the moment a level is actually drawing. A frame count
     * alone cannot tell the title screen from gameplay, and pressing on into
     * a course is how a stray Plus becomes a pause menu. The cap is only a
     * backstop for the case where no level is ever reached. */
    if (done || frame >= (uint32_t)n)
        return 0;
    static int fixed = -1;
    if (fixed < 0)
        fixed = rt_debug_flag("intro_fixed");
    /* For measurement: end the auto-advance at a fixed poll instead of when
     * gameplay is spotted. The detection counts presented frames, so its
     * timing moves with the frame rate and two builds end up in different
     * parts of the demo -- useless for comparing them. */
    if (fixed)
        return (frame % 10) >= 3 ? 0
               : (WPAD_A | WPAD_2 | (frame < INTRO_PLUS_UNTIL ? WPAD_PLUS : 0));
    static uint32_t high;
    if (g_gfx_prims_last > INTRO_GAMEPLAY_PRIMS) {
        if (++high >= INTRO_GAMEPLAY_HOLD) {
            done = 1;
            rt_log("[intro] gameplay reached at poll %lu (%lu primitives), "
                   "auto-advance off", (unsigned long)frame,
                   (unsigned long)g_gfx_prims_last);
            return 0;
        }
    } else {
        high = 0;
    }
    /* 2 polls down, 2 up: one clean edge every four, where it used to be
     * one every ten. Each poll is a read by the game, so two is already
     * margin on the press edge, and the opening is paced in presses, not
     * seconds -- at four frames a second the old cadence left the cake
     * movie on screen for the best part of a minute. */
    if ((frame % 4) >= 2)
        return 0;
    return WPAD_A | WPAD_2 | (frame < INTRO_PLUS_UNTIL ? WPAD_PLUS : 0);
}

/* Blind autoplay, for testing that levels can be completed at all when no
 * human can hold the pad. It is not skilled play: it runs right, jumps on a
 * fixed rhythm, and taps A often enough to walk the world map and enter the
 * level it is standing on.
 *
 * The remote is held sideways, so the game's "right" is WPAD_DOWN -- see
 * wpad_buttons above, which maps PAD_RIGHT to it. Getting that wrong walks
 * Mario into the nearest pit.
 *
 * Create a file "autoplay" in sdmc:/3ds/nsmbw/ to switch it on. Off by
 * default: it holds a direction forever, which would fight a real player. */
static uint32_t autoplay(uint32_t frame)
{
    static int on = -1;
    if (on < 0)
        on = rt_debug_flag("autoplay");
    if (!on)
        return 0;
    uint32_t b = WPAD_DOWN;                      /* sideways remote: run right */
    if ((frame % 20) < 7)
        b |= WPAD_2;                             /* jump, in pulses */
    if ((frame % 20) < 14)
        b |= WPAD_1;                             /* hold run most of the time */
    if ((frame % 150) < 4)
        b |= WPAD_A;                             /* confirm / enter a level */
    return b;
}

/* Scripted pad, for driving a measurement into a level. The file "pad_script"
 * in sdmc:/3ds/nsmbw/ holds steps "poll:keys:polls", separated by spaces,
 * counted from when the world map has settled: keys are the port's own
 * directions L R U D, J jump, Y run, A, B, + and -, and l and r for the
 * remote turned 30 degrees to the left or to the right. The opening's presses
 * stop there too. A last step with 0 polls holds for good, pulsing jump. Steps
 * may overlap. */
#define PAD_STEPS 48
#define KEY_TURN_L 0x10000u          /* not buttons: s_script_tilt */
#define KEY_TURN_R 0x20000u
static int s_script_live;            /* 1 once the map is up */
static int s_script_tilt;            /* as PAD_TILT */
static uint32_t pad_script(void)
{
    static struct { uint32_t at, len, keys; } st[PAD_STEPS];
    static int n = -1;
    static uint32_t t, settled;
    if (n < 0) {
        char path[128], buf[1024];
        n = 0;
        snprintf(path, sizeof path, "%spad_script", plat_data_dir());
        FILE *f = fopen(path, "rb");
        if (!f)
            return 0;
        size_t len = fread(buf, 1, sizeof buf - 1, f);
        fclose(f);
        buf[len] = 0;
        for (char *tok = strtok(buf, " \r\n"); tok && n < PAD_STEPS; tok = strtok(NULL, " \r\n")) {
            unsigned at, dur;
            char k[16];
            if (sscanf(tok, "%u:%15[^:]:%u", &at, k, &dur) != 3)
                continue;
            st[n].at = at;
            st[n].len = dur;
            for (char *c = k; *c; c++)
                switch (*c) {
                case 'L': st[n].keys |= WPAD_UP; break;
                case 'R': st[n].keys |= WPAD_DOWN; break;
                case 'U': st[n].keys |= WPAD_RIGHT; break;
                case 'D': st[n].keys |= WPAD_LEFT; break;
                case 'J': st[n].keys |= WPAD_2; break;
                case 'Y': st[n].keys |= WPAD_1; break;
                case 'A': st[n].keys |= WPAD_A; break;
                case 'B': st[n].keys |= WPAD_B; break;
                case '+': st[n].keys |= WPAD_PLUS; break;
                case '-': st[n].keys |= WPAD_MINUS; break;
                case 'l': st[n].keys |= KEY_TURN_L; break;
                case 'r': st[n].keys |= KEY_TURN_R; break;
                }
            n++;
        }
        rt_log("[pad] %d scripted steps", n);
    }
    if (!n)
        return 0;
    if (!s_script_live) {
        /* the renderer's count is not the same on two consoles, the step is */
        settled = g_world_map || (!g_net && g_gfx_prims_last > INTRO_GAMEPLAY_PRIMS) ? settled + 1 : 0;
        if (settled < 60)
            return 0;
        s_script_live = 1;
        rt_log("[pad] world map up at poll %lu", (unsigned long)s_frame);
    }
    t++;
    uint32_t b = 0;
    for (int i = 0; i < n; i++) {
        if (t < st[i].at || (st[i].len && t >= st[i].at + st[i].len))
            continue;
        if (t == st[i].at)
            rt_log("[pad] step %d at poll %lu, %lu primitives drawn", i, (unsigned long)t,
                   (unsigned long)g_gfx_prims_last);
        uint32_t k = st[i].keys;
        if (!st[i].len && (t % 40) >= 22)
            k &= ~WPAD_2;
        b |= k;
    }
    s_script_tilt = b & KEY_TURN_R ? 0x2000 : b & KEY_TURN_L ? -0x2000 : 0;
    return b & 0xFFFFu;
}

/* This console's buttons, for net.c. The script gives the remote's bits. */
uint32_t net_local_pad(void)
{
    static const uint16_t k_map[][2] = {
        {WPAD_UP, PAD_LEFT}, {WPAD_DOWN, PAD_RIGHT}, {WPAD_RIGHT, PAD_UP}, {WPAD_LEFT, PAD_DOWN}, {WPAD_2, PAD_JUMP},
        {WPAD_1, PAD_RUN}, {WPAD_PLUS, PAD_PLUS}, {WPAD_MINUS, PAD_MINUS}, {WPAD_A, PAD_A}, {WPAD_B, PAD_B},
    };
    uint32_t in = plat_input(), s = pad_script();
    for (size_t i = 0; i < sizeof k_map / sizeof k_map[0]; i++)
        if (s & k_map[i][0])
            in |= k_map[i][1];
    return s_script_tilt ? (in & 0xFFFFu) | PAD_TILT(s_script_tilt) : in;
}

/* KPADInit / KPADInitEx */
#define WPAD_BLOCKS 0x8039E330u          /* pointers to a control block for each remote */
void hle_KPADInit(PPCContext *c)
{
    (void)c;
    /* the parts of WPAD that are not replaced (the speaker's, the sound
     * library calls them) look into these: empty ones say "not there" */
    for (uint32_t i = 0; i < 4; i++)
        st32(WPAD_BLOCKS + i * 4, RT_WPAD_BLOCKS + i * 0x1000u);
}

/* WPADGetStatus */
void hle_WPADGetStatus(PPCContext *c) { c->r[3] = WPAD_STATE_SETUP; }

/* WPADProbe(chan, u32 *type) */
void hle_WPADProbe(PPCContext *c)
{
    if (c->r[3] == 0 || (g_net && c->r[3] == 1)) {
        if (c->r[4])
            st32(c->r[4], 0);          /* WPAD_DEV_CORE */
        c->r[3] = WPAD_ERR_NONE;
    } else {
        c->r[3] = (uint32_t)WPAD_ERR_NO_CONTROLLER;
    }
}

/* KPADSetConnectCallback(chan, cb): returns the old callback. The per-channel
 * KPAD block layout (0x80391AC8 + chan*0x578, callback at +0x550) comes from
 * the original function. */
void hle_KPADSetConnectCallback(PPCContext *c)
{
    uint32_t chan = c->r[3], cb = c->r[4];
    uint32_t slot = 0x80391AC8u + chan * 1400 + 1360;
    uint32_t old = ld32(slot);
    st32(slot, cb);
    if ((chan == 0 || (g_net && chan == 1)) && cb)
        rt_queue_callback(cb, chan, WPAD_ERR_NONE);   /* the remote "connects" */
    c->r[3] = old;
}

/* Common body of KPADRead/KPADReadEx: (chan, samples, len, s32 *err, flag) */
void hle_KPADRead(PPCContext *c)
{
    uint32_t chan = c->r[3], out = c->r[4], len = c->r[5], err = c->r[6];
    if (chan > (g_net ? 1u : 0u) || !len || !out) {
        if (err)
            st32(err, (uint32_t)WPAD_ERR_NO_CONTROLLER);
        c->r[3] = 0;
        return;
    }
    uint32_t in, hold;
    if (g_net) {
        in = net_pad((int)chan);
        hold = wpad_buttons(in) | (chan || g_world_map ? 0 : intro_skip(s_frame));
    } else {
        in = plat_input();
        hold = wpad_buttons(in) | (s_script_live ? 0 : intro_skip(s_frame)) | autoplay(s_frame) | pad_script();
        if (s_script_tilt)
            in = (in & 0xFFFFu) | PAD_TILT(s_script_tilt);
    }
    memset(guest_ptr(out), 0, KS_SIZE);
    st32(out + KS_HOLD, hold);
    st32(out + KS_TRIG, hold & ~s_prev_hold[chan]);
    st32(out + KS_RELEASE, s_prev_hold[chan] & ~hold);
    s_prev_hold[chan] = hold;

    /* remote at rest, face up. dGameKeyCore_c counts a shake when the Y axis
     * changes by more than a threshold on 4 reads in a row (and Z does not
     * dominate), so a shake flips Y hard on every read. */
    float ax = 0.0f, ay = 0.0f, az = 1.0f, speed = 0.0f;
    s_frame += chan == 0;
    s_reads[chan]++;
    if (in & PAD_SHAKE) {
        ay = (s_reads[chan] & 1) ? 2.5f : -2.5f;
        speed = 2.5f;
    }
    stf(out + KS_ACC, ax);
    stf(out + KS_ACC + 4, ay);
    stf(out + KS_ACC + 8, az);
    stf(out + KS_ACC_VALUE, 1.0f);
    stf(out + KS_ACC_SPEED, speed);
    stf(out + KS_DIST, 1.0f);
    /* The angle for what moves with the remote (seesaws, fences, platforms on
     * rails, trampolines, cannons): dGameKeyCore_c takes 0x4000 * y. */
    float tilt = (float)PAD_TILT_OF(in) / 16384.0f;
    stf(out + KS_ACC_VERT, sqrtf(1.0f - tilt * tilt));
    stf(out + KS_ACC_VERT + 4, tilt);
    st8(out + KS_DEV_TYPE, 0);
    st8(out + KS_WPAD_ERR, WPAD_ERR_NONE);
    st8(out + KS_DPD_VALID, 0);
    st8(out + KS_DATA_FORMAT, 1);
    if (err)
        st32(err, WPAD_ERR_NONE);
    c->r[3] = 1;
}

/* WPADControlMotor / WPADEnableMotor and friends */
void hle_ret0(PPCContext *c) { c->r[3] = 0; }
void hle_ret1(PPCContext *c) { c->r[3] = 1; }
