/* DSP (0xCC005000) emulated at the mailbox level, plus the AI DMA that feeds
 * audio out.
 *
 *  - Boot: after reset the "ROM" mails 0x8071FEED; the CPU then sends five
 *    (0x80F3xxxx, value) pairs describing the microcode (DSP task). We don't
 *    run DSP code: once booted, the HLE AX microcode answers with 0xDCD10000.
 *  - AX: every 5 ms the AI DMA interrupt makes AX send 0xBABE0080 + the
 *    address of a command list; ax_hle.c executes it (mixing into the next AI
 *    buffer) and the "microcode" yields with 0xDCD10002, which the task
 *    manager answers (0xCDD10003) by calling AX's frame-done callback.
 *  - AI DMA: a buffer of 32 kHz stereo s16 (big endian) is played every
 *    len*32/4 samples; each period raises AIDINT and goes to the host. */
#include <stdio.h>
#include <stdlib.h>
#include "runtime.h"
#include "guest_ram.h"
#include "platform.h"
#include "voices.h"

#define CSR_RES       0x0001
#define CSR_PIINT     0x0002
#define CSR_HALT      0x0004
#define CSR_AIDINT    0x0008
#define CSR_AIDINTMSK 0x0010
#define CSR_ARINT     0x0020
#define CSR_ARINTMSK  0x0040
#define CSR_DSPINT    0x0080
#define CSR_DSPINTMSK 0x0100
#define CSR_INT_BITS  (CSR_AIDINT | CSR_ARINT | CSR_DSPINT)

#ifdef __3DS__
#define ON_CONSOLE 1
#else
#define ON_CONSOLE 0
#endif

int dsp_audio_off(void);                  /* defined above dsp_update; ax_hle.c asks too */

enum { DSP_OFF, DSP_ROM, DSP_UCODE };
enum { AX_WAIT_SIZE, AX_WAIT_ADDR, AX_WAIT_TASK };
static int s_ax_state = AX_WAIT_SIZE;

static uint16_t s_csr = CSR_HALT;
static int s_state = DSP_OFF;
static uint32_t s_out[64];                /* DSP -> CPU mail queue */
static uint8_t s_out_irq[64];             /* raise DSPINT when this mail reaches the head */
static int s_out_head, s_out_tail;
static uint16_t s_in_hi;                  /* CPU -> DSP, high half of a mail being written */
static uint32_t s_in_mails[16];
static int s_in_count;

/* AI DMA */
static uint16_t s_dma_hi, s_dma_lo, s_dma_ctrl;
static uint32_t s_dma_cur, s_dma_left;
static uint64_t s_next_aid_us;
static int s_debug = -1;

void dsp_push_mail(uint32_t m, int interrupt)
{
    int was_empty = s_out_head == s_out_tail;
    int next = (s_out_tail + 1) % 64;
    if (next == s_out_head)
        return;
    s_out[s_out_tail] = m;
    s_out_irq[s_out_tail] = (uint8_t)interrupt;
    s_out_tail = next;
    /* one interrupt per mail, raised when it is the one the CPU will read */
    if (interrupt && was_empty) {
        s_csr |= CSR_DSPINT;
        rt_raise();
    }
}

/* What the mixer has to say is kept until its list is done: it may be running
 * on another core. */
static volatile uint32_t s_syncs;
static uint32_t s_lists_given, s_lists_seen;

void dsp_ax_sync(void) { s_syncs++; }

static void list_finished(void)
{
    if (s_lists_seen == s_lists_given || aud_lists_done() != s_lists_given)
        return;
    __sync_synchronize();
    s_lists_seen = s_lists_given;
    for (; s_syncs; s_syncs--)
        dsp_push_mail(0xDCD10004, 1);          /* DSP_SYNC */
    dsp_push_mail(0xDCD10002, 1);              /* DSP_YIELD: frame done */
}

static int out_pending(void) { return s_out_head != s_out_tail; }

static void dsp_reset(void)
{
    aud_drain();
    s_lists_seen = s_lists_given;
    s_syncs = 0;
    s_out_head = s_out_tail = 0;
    s_in_count = 0;
    s_ax_state = AX_WAIT_SIZE;
    s_state = DSP_ROM;
    dsp_push_mail(0x8071FEED, 0);             /* boot ROM ready */
}

static void received_mail(uint32_t m)
{
    if (s_debug < 0)
        s_debug = getenv("NSMBW_DEBUG_DSP") != NULL;
    if (s_debug)
        rt_log("DSP <- %08lX", (unsigned long)m);
    if (s_state == DSP_ROM) {
        /* five (command, value) pairs, the last starting the microcode */
        s_in_mails[s_in_count++] = m;
        if (s_in_count == 10) {
            s_in_count = 0;
            s_state = DSP_UCODE;
            s_ax_state = AX_WAIT_SIZE;
            dsp_push_mail(0xDCD10000, 1);      /* DSP_INIT */
        }
        return;
    }
    switch (s_ax_state) {
    case AX_WAIT_SIZE:
        if ((m >> 16) == 0xBABE)
            s_ax_state = AX_WAIT_ADDR;
        break;
    case AX_WAIT_ADDR:
        /* Runs even with audio off. It mixes into a buffer nothing plays, but
         * it also advances the voice state the guest reads back, and the game
         * waits on that: skipping it left the attract demo stuck in light
         * scenes (2,480 primitives a frame against 12,350 with it). */
        s_ax_state = AX_WAIT_TASK;
        s_lists_given++;
        aud_give(AUD_LIST, m, NULL);
        list_finished();
        break;
    case AX_WAIT_TASK:
        switch (m | 0xCDD10000u) {
        case 0xCDD10000:                       /* MAIL_RESUME */
            dsp_push_mail(0xDCD10001, 1);      /* DSP_RESUME */
            s_ax_state = AX_WAIT_SIZE;
            break;
        case 0xCDD10002:                       /* MAIL_RESET: back to the boot ROM */
            dsp_reset();
            break;
        default:                               /* MAIL_CONTINUE, MAIL_NEW_UCODE */
            s_ax_state = AX_WAIT_SIZE;
            break;
        }
        if (!ON_CONSOLE)
            rt_raise();                        /* the next block may be due: dsp_update */
        break;
    }
}

/* ---------------------------------------------------------- registers */

uint16_t dsp_read16(uint32_t off)
{
    switch (off & 0xFF) {
    case 0x00: return s_in_hi & 0x7FFF;                         /* mail to DSP: already taken */
    case 0x02: return 0;
    case 0x04: return out_pending() ? (uint16_t)(0x8000 | (s_out[s_out_head] >> 16)) : 0;
    case 0x06: {
        if (!out_pending())
            return 0;
        uint16_t lo = (uint16_t)s_out[s_out_head];
        if (s_debug > 0)
            rt_log("DSP -> %08lX", (unsigned long)s_out[s_out_head]);
        s_out_head = (s_out_head + 1) % 64;
        if (s_out_head != s_out_tail && s_out_irq[s_out_head]) {
            s_csr |= CSR_DSPINT;
            rt_raise();
        }
        return lo;
    }
    case 0x0A: return s_csr;
    case 0x30: return s_dma_hi;
    case 0x32: return s_dma_lo;
    case 0x36: return s_dma_ctrl;
    case 0x3A: return (uint16_t)(s_dma_left / 32);
    default: return 0;
    }
}

void dsp_write16(uint32_t off, uint16_t v)
{
    switch (off & 0xFF) {
    case 0x00:
        s_in_hi = v;
        break;
    case 0x02:
        if (s_state != DSP_OFF)
            received_mail((uint32_t)(s_in_hi & 0x7FFF) << 16 | v | ((uint32_t)(s_in_hi & 0x8000) << 16));
        s_in_hi &= 0x7FFF;
        break;
    case 0x0A: {
        if (s_debug < 0) s_debug = getenv("NSMBW_DEBUG_DSP") != NULL;
        if (s_debug > 0) rt_log("DSP CSR <- %04X (was %04X)", v, s_csr);
        uint16_t clear = v & CSR_INT_BITS;
        int was_halted = s_csr & CSR_HALT;
        s_csr = (uint16_t)((s_csr & CSR_INT_BITS & ~clear) | (v & ~CSR_INT_BITS & ~CSR_RES));
        /* the DSP starts (boot ROM) on reset or when released from halt */
        if ((v & CSR_RES) || (was_halted && !(v & CSR_HALT)))
            dsp_reset();
        rt_raise();
        break;
    }
    case 0x30: s_dma_hi = v; break;
    case 0x32: s_dma_lo = v; break;
    case 0x36: {
        int was = s_dma_ctrl & 0x8000;
        s_dma_ctrl = v;
        if (!was && (v & 0x8000)) {       /* DMA started */
            s_dma_cur = ((uint32_t)s_dma_hi << 16 | s_dma_lo) & 0x03FFFFE0u;
            s_dma_left = (uint32_t)(v & 0x7FFF) * 32;
            s_next_aid_us = rt_time_us() + 5000;
        }
        break;
    }
    }
}

uint32_t dsp_read32(uint32_t off) { return (uint32_t)dsp_read16(off) << 16 | dsp_read16(off + 2); }

void dsp_write32(uint32_t off, uint32_t v)
{
    dsp_write16(off, (uint16_t)(v >> 16));
    dsp_write16(off + 2, (uint16_t)v);
}

int dsp_interrupt_pending(void)
{
    return ((s_csr & CSR_AIDINT) && (s_csr & CSR_AIDINTMSK)) ||
           ((s_csr & CSR_ARINT) && (s_csr & CSR_ARINTMSK)) ||
           ((s_csr & CSR_DSPINT) && (s_csr & CSR_DSPINTMSK));
}

/* ------------------------------------------------------------- AI DMA */

/* Sound off: how many of its 3 ms turns the sound library does in one. Its
 * clock is an argument of the three routines wrapped here -- the tempo of a
 * sequence, the envelope and the vibrato of a note -- and process_voice in
 * ax_hle.c moves the samples on by as much. */
uint32_t g_aud_ticks = 1;
extern uint32_t g_snd_turns;              /* hle_os.c, for the log */
void snd_Clock(PPCContext *c, void (*orig)(PPCContext *))
{
    c->r[4] *= g_aud_ticks;
    orig(c);
}

/* With a file named "no_audio" in sdmc:/3ds/nsmbw/, or with nothing to play
 * it on (no dspfirm.cdc), sound is off: the channel swap, peak meter and host
 * submit below are skipped, so nothing is audible. Everything the guest can
 * observe still runs -- the AX command list in ax_hle.c and the AI completion
 * interrupt in dsp_update -- because the game waits on both, and cutting
 * either one hangs it (see the notes at each). That leaves this worth only a
 * few per cent, not the 15% first measured at a 300% clock when the interrupt
 * was suppressed too. */
int dsp_audio_off(void)
{
    static int v = -1;
    if (v < 0)
        /* Old 3DS: off unless there is a file "enable_audio". With the sound
         * chip doing the work (dsp_direct) it costs little in Azahar, but the
         * first version took a console from 10 frames a second to 5. */
        v = (g_old3ds && !rt_debug_flag("enable_audio")) || rt_debug_flag("no_audio") || !plat_audio_init();
    return v;
}

/* The sound chip plays the voices itself (voices.c). On an Old 3DS, which has
 * no core to spare for mixing; a file "soft_mix" goes back to that. */
int dsp_direct(void)
{
    static int v = -1;
#ifdef RT_FAKE_NDSP
    v = 1;                                 /* a test on the PC */
#endif
    if (v < 0)
        v = g_old3ds && !dsp_audio_off() && !rt_debug_flag("soft_mix");
    return v;
}

/* The game's reverb, chorus and delay: three effects over every 3 ms of sound,
 * computed by the CPU. With the sound off that was a sixth of an Old 3DS's
 * time on the title screen and more in the menus, for something nobody hears.
 * All that is left of them is what they do when told to restart: they clear a
 * request bit and return. `at` is where each keeps those bits. */
static void aux_effect(PPCContext *c, void (*orig)(PPCContext *), uint32_t at)
{
    if (!dsp_audio_off() && !g_old3ds && !dsp_direct()) {     /* too much for an Old 3DS */
        orig(c);
        return;
    }
    uint32_t busy = ld32(c->r[4] + at);
    if (busy)
        st32(c->r[4] + at, busy & ~2u);
}
/* heard: natively, on the mixer's core (aux_fx.c) */
void hle_ReverbProcess(PPCContext *c);
void hle_DelayProcess(PPCContext *c);
void snd_ReverbHi(PPCContext *c, void (*orig)(PPCContext *))  { (void)orig; aux_effect(c, hle_ReverbProcess, 268); }
void snd_ReverbStd(PPCContext *c, void (*orig)(PPCContext *))
{
    if (!dsp_audio_off())
        aud_drain();
    aux_effect(c, orig, 316);
}
void snd_Delay(PPCContext *c, void (*orig)(PPCContext *))     { (void)orig; aux_effect(c, hle_DelayProcess, 52); }

/* The chip keeps real time, whatever has become of the game's own clock
 * (frame_clock in hle_os.c), so the sound library has to as well: a turn every
 * 30 ms, or as soon as the game lets it, for all the time since the last. A
 * turn costs an Old 3DS some 3 ms, however long the time it stands for; at
 * 15 ms a recording is no closer to the software mixer's than at 30. */
#define DIRECT_US 30000u
static void direct_turn(void)
{
    static uint64_t due, done;
    uint64_t now = plat_time_us();
    if (now < due || (s_csr & CSR_AIDINT) || s_ax_state != AX_WAIT_SIZE)
        return;
    uint32_t len = (uint32_t)(s_dma_ctrl & 0x7FFF) * 32, period = len / 4 * 1000 / 32;
    if (!period)
        period = 3000;
    uint32_t n = (uint32_t)((now - done) / period);
    if (!done || n > 64) {                 /* it has been away: not all of that at once */
        n = 1;
        done = now;
    } else {
        done += (uint64_t)n * period;
    }
    due = now + DIRECT_US;
    g_aud_ticks = n ? n : 1;
    s_dma_cur = ((uint32_t)s_dma_hi << 16 | s_dma_lo) & 0x03FFFFE0u;
    s_dma_left = len;
    g_snd_turns++;
    s_csr |= CSR_AIDINT;
    rt_raise();
}

void dsp_update(void)
{
    list_finished();
    if (!(s_dma_ctrl & 0x8000))
        return;
    if (dsp_direct()) {
        direct_turn();
        return;
    }
    uint64_t now = rt_time_us();
    if (now < s_next_aid_us)
        return;
    uint32_t len = (uint32_t)(s_dma_ctrl & 0x7FFF) * 32;
    uint32_t samples = len / 4;                         /* stereo s16 frames */
    uint64_t period = (uint64_t)samples * 1000000 / 32000;
    if (!period)
        period = 5000;
    if (!dsp_audio_off()) {
        /* Heard, a block may come late but none may be left out: those that
         * fell due while the game was busy follow one another as soon as it is
         * done with each. The queue on the host decides the pace in the end:
         * a little faster while it is short, slower while it is long. */
        static uint64_t s_free_us;           /* since when the last block is done with */
        if ((s_csr & CSR_AIDINT) || s_ax_state != AX_WAIT_SIZE) {
            s_free_us = 0;
            return;
        }
        /* the game gets a turn between any two, however late the sound is; a
         * PC has the time, and may not look here again for a whole frame */
        if (!s_free_us)
            s_free_us = now;
        if (ON_CONSOLE && now - s_free_us < 500)
            return;
        s_free_us = 0;
        int queued = plat_audio_queued();
        if (queued >= 0)
            period = queued < 2048 ? period - period / 50 : queued > 4096 ? period + period / 50 : period;
        s_next_aid_us += period;
        if (s_next_aid_us + 100000 < now)
            s_next_aid_us = now - 100000;
    } else if ((s_next_aid_us += period) < now)                            /* fell behind: don't burst */
        s_next_aid_us = now + period;
    /* play the current buffer, then latch the (possibly new) start address */
    uint32_t addr = ((uint32_t)s_dma_hi << 16 | s_dma_lo) & 0x03FFFFE0u;
    if (!dsp_audio_off() && len && len <= 0x4000) {
        /* the AI plays (right, left) pairs; the host wants (left, right) */
        static uint8_t lr[0x4000];
        const uint32_t *src = (const uint32_t *)guest_ptr(addr | 0x80000000u);
        for (uint32_t i = 0; i < samples; i++) {
            uint32_t v = src[i] << 16 | src[i] >> 16;
            memcpy(lr + i * 4, &v, 4);
        }
        plat_audio_submit(lr, samples);
        /* peak meter for debugging (NSMBW_DEBUG_DSP) */
        static int peak, blocks;
        for (uint32_t i = 0; s_debug > 0 && i < samples * 2; i++) {
            int v = (int16_t)(lr[i * 2] << 8 | lr[i * 2 + 1]);
            if (v < 0) v = -v;
            if (v > peak) peak = v;
        }
        if (++blocks >= 1000) {
            if (s_debug > 0)
                rt_log("[audio] peak %d over %d blocks", peak, blocks);
            peak = blocks = 0;
        }
    }
    /* Keep audio and video in the proportion the game was written for.
     *
     * The AI completion interrupt is paced from the guest clock, and the
     * guest's own sound thread runs on it: nw4r::snd and the AX library,
     * recompiled PowerPC, counted in "game+rest" rather than in the audio
     * slice of the [prof] line. On the console that interrupt lands about
     * every 3 ms against a 16.7 ms video frame, so the sound library runs
     * five or six times per frame drawn.
     *
     * Here the renderer manages a few frames a second while the AI keeps
     * firing at its own rate, so the ratio ran to about fifty audio frames
     * per video frame -- nine times the console's, none of it audible with
     * the output off. Measured by stretching the period eightfold: the same
     * scene reached presented frame 600 in 58 s instead of 94, and 1800
     * frames came up in the time the uncapped build took to reach 600.
     * The cap itself, on the same scene: presented frame 1500 came up in
     * 188 s where the uncapped build managed about 600 in 200 s, and the
     * adaptive guest clock in hle_os.c climbed 80 -> 92 -> 100% instead of
     * sagging to 51-67%, so the game runs at its proper speed as well as
     * drawing more often. Audio fell from 7-8% of the frame to 1%.
     *
     * Capping the ratio is better than stretching the period, because it is
     * the ratio the game sequences on: a sound then lasts the number of
     * video frames it was written to last, whatever the frame rate.
     *
     * The escape hatch matters. A loading screen presents no frames at all,
     * and the game does wait on sounds there, so a cap keyed on presented
     * frames alone would hold the interrupt back for as long as the load
     * ran. After a second with nothing drawn, video is plainly not the
     * thing to be in proportion with, and the cap lifts. */
    {
        /* One video frame's worth, worked out from the period the game asked
         * for rather than from a constant: the AX frame is 3 ms on this title,
         * but the buffer length is the game's to choose and a 5 ms frame wants
         * a cap of three, not six. aud_per_frame overrides it for measuring;
         * lower is faster and more slurred, and 2 bought about another 20%. */
        uint32_t cap = (uint32_t)(16683 / period);
        /* That derived cap keeps the console's audio-to-video ratio, which
         * is right when anyone can hear the result. In this build the output
         * is muted, so the only reason to run the sound library at all is
         * that the game waits on it. One turn per video frame is enough for
         * that, and at the derived cap the sound library was still the
         * largest single cost in the guest profile: 15.6% of samples against
         * 2.0% at one. That turn has to stand for all the time since the
         * last, though (g_aud_ticks): counted as 3 ms it made every sound
         * last five times as long, and the game does wait for some of them:
         * after "Select Players", for one. */
        if (dsp_audio_off())
            cap = 1;
        static int over = -1;
        if (over < 0)
            over = rt_debug_num("aud_per_frame", 0);
        if (over > 0)
            cap = (uint32_t)over;
        if (cap < 1)
            cap = 1;
        /* heard, the queue above sets the pace, also while nothing is drawn */
        if (dsp_audio_off() || over > 0) {
            static uint32_t frame, used;
            static uint64_t last_real;
            uint64_t real = plat_time_us();
            if (frame != g_progress) {
                frame = g_progress;
                used = 0;
            }
            int brief = dsp_audio_off() && over <= 0;
            if (used >= cap && real - last_real < (brief ? 50000u : 1000000u))
                return;              /* this frame has had its share */
            used++;
            last_real = real;
            if (brief) {
                static uint64_t s_heard_us;
                uint32_t n = (uint32_t)((now - s_heard_us) / period);
                if (now < s_heard_us || n > 16) {
                    n = 16;
                    s_heard_us = now;
                } else {
                    s_heard_us += n * period;
                }
                g_aud_ticks = n ? n : 1;
            }
        }
    }
    s_dma_cur = addr;
    s_dma_left = len;
    /* Raised even with audio off. This is the AI DMA completion interrupt --
     * the game's "an audio block finished" signal -- and the sound library
     * advances its frame state on it. Suppressing it stopped the game dead
     * after the player-count screen, because the transition waits for a sound
     * to finish and the voice never completed. Muting belongs above, in the
     * submit, not here in the guest's timing. */
    g_snd_turns++;
    s_csr |= CSR_AIDINT;
    rt_raise();
}
