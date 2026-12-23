/* Hardware registers seen through mmio_* accesses (the lifter emits those when
 * the base register is a known 0xCCxxxxxx/0xCDxxxxxx constant).
 *
 * Values live in the scratch page that unmapped guest pages point at, so
 * accesses the lifter could not see statically still read back what was
 * written. Registers with side effects are handled here. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "runtime.h"
#include "platform.h"

/* PI interrupt causes */
#define PI_RSW      0x00000002u
#define PI_EXI      0x00000010u
#define PI_AI       0x00000020u
#define PI_DSP      0x00000040u
#define PI_VI       0x00000100u
#define PI_PE_TOKEN 0x00000200u
#define PI_PE_FINISH 0x00000400u
#define PI_WII_IPC  0x00004000u
#define PI_RSWST    0x00010000u   /* reset switch state: 1 = released */

static uint32_t s_pi_mask;
static volatile long s_pe_ctrl;     /* PE interrupt control/status (0xCC00100A) */
static volatile uint16_t s_pe_token;
static uint16_t s_vi_di[4][2];      /* display interrupt registers */
static uint64_t s_next_retrace_us;
static uint32_t s_retrace_count;
static uint32_t s_fifo_base, s_fifo_end, s_fifo_wptr;
static uint32_t s_unknown_logged;
static uint32_t s_stat_gx_bytes, s_stat_draw_done, s_stat_tokens, s_stat_vi_irq;
static uint32_t s_stat_fifo_calls;

#define FRAME_US s_frame_us
/* NTSC is 16,683 us a retrace. vi_period_us overrides it, for measuring
 * where a frame sits against the retrace rungs (see section 22 of the
 * performance report). */
static uint32_t s_frame_us = 16683;

static uint32_t reg_off(uint32_t a) { return a & 0xFFFF; }

static int is_pi(uint32_t a) { return (a & 0xFFFFF000u) == 0xCC003000u; }
static int is_vi(uint32_t a) { return (a & 0xFFFFFF00u) == 0xCC002000u; }
static int is_pe(uint32_t a) { return (a & 0xFFFFFF00u) == 0xCC001000u; }
static int is_cp(uint32_t a) { return (a & 0xFFFFFF00u) == 0xCC000000u; }
static int is_wgpipe(uint32_t a) { return (a & ~7u) == 0xCC008000u; }
static int is_exi(uint32_t a) { return (a & 0xFF7FFF00u) == 0xCD006800u || (a & 0xFFFFFF00u) == 0xCC006800u; }
static int is_dsp(uint32_t a) { return (a & 0xFFFFFF00u) == 0xCC005000u; }

uint16_t dsp_read16(uint32_t off);
void dsp_write16(uint32_t off, uint16_t v);
uint32_t dsp_read32(uint32_t off);
void dsp_write32(uint32_t off, uint32_t v);
int dsp_interrupt_pending(void);
void dsp_update(void);

static int is_ai(uint32_t a) { return (a & 0xFF7FFFE0u) == 0xCD006C00u || (a & 0xFFFFFFE0u) == 0xCC006C00u; }

/* AI: the sample counter runs at 48 kHz while AICR.PSTAT (bit 0) is set */
static uint32_t s_aicr;
static uint64_t s_ai_start_us;
static uint32_t s_ai_base_count;

static uint32_t ai_sample_count(void)
{
    if (!(s_aicr & 1))
        return s_ai_base_count;
    return s_ai_base_count + (uint32_t)((rt_time_us() - s_ai_start_us) * 48000 / 1000000);
}

static void stage_init(void);

void hw_init(void)
{
    {
        int us = rt_debug_num("vi_period_us", 0);
        if (us >= 8000 && us <= 40000)
            s_frame_us = (uint32_t)us;
    }
    s_next_retrace_us = rt_time_us() + FRAME_US;
    stage_init();
}

/* ------------------------------------------------------------------ VI */

static uint32_t vi_current_line(void)
{
    uint64_t now = rt_time_us();
    uint64_t into = FRAME_US - (s_next_retrace_us > now ? s_next_retrace_us - now : 0);
    return 1 + (uint32_t)(into * 525 / FRAME_US) % 525;
}

static void gx_publish(void);
static void stage_flush(void);
static int s_gx_threaded;
/* Monotonic: the GX thread is the only writer, and the reader below takes a
 * difference rather than zeroing it. It was a uint64_t the reader zeroed,
 * which lost resets -- the GX thread read it, the guest thread stored 0, the
 * GX thread stored back read+dt -- so a window's total carried into the next
 * one and the line reported 127% of wall clock for a single thread. 32 bits
 * because a single-word load or store is atomic on the ARM11 where a 64-bit
 * one can tear; the wrapping subtraction stays exact across the 71-minute
 * overflow. */
static volatile uint32_t s_gx_busy_us;

void hw_update(void)
{
    if (s_gx_threaded > 0)
        gx_publish();
    dsp_update();
    uint64_t now = rt_time_us();
    extern volatile int g_vi_hurry;
    static uint64_t s_last_retrace;
    if (g_vi_hurry && now < s_next_retrace_us && now - s_last_retrace >= 200) {
        /* The main loop is behind and waiting only for the display to be free.
         * Nothing here scans out line by line, so the retrace it waits for can
         * come now: standing out the rest of the period would lose half of one
         * for every picture. The flag stays up until the main loop has its
         * display: the wait is for two retraces, not one. */
        s_next_retrace_us = now;
    }
    if (now >= s_next_retrace_us) {
        s_last_retrace = now;
        s_next_retrace_us += FRAME_US;
        if (s_next_retrace_us < now)       /* we fell behind: don't burst */
            s_next_retrace_us = now + FRAME_US;
        s_retrace_count++;
        {
            static uint32_t frames;
            if (++frames == 120) {
                rt_time_adapt();
                frames = 0;
            }
        }
        if (s_vi_di[0][0] & 0x1000) {
            s_vi_di[0][0] |= 0x8000;
            s_stat_vi_irq++;
        }
        {
            /* no GX traffic for 5 s while the VI runs: the game is stuck waiting */
            static uint32_t last_bytes, stall;
            if (s_stat_gx_bytes != last_bytes) {
                last_bytes = s_stat_gx_bytes;
                stall = 0;
            } else if (++stall == 300) {
                extern void rt_guest_threads_dump(void);
                rt_log("no GX commands for 300 frames");
                rt_guest_threads_dump();
            }
        }
        if (s_retrace_count % 120 == 0 && s_gx_threaded > 0) {
            /* As a share of wall clock, which is the form that can be checked:
             * one thread cannot exceed 100%. The old line divided by 120 "VI
             * frames" and called the quotient milliseconds a frame, which was
             * wrong twice over. The VI is paced from the clock but only
             * advances when the guest reaches hw_update, so at these frame
             * rates it ticks about 43 times a second rather than 60 -- "per VI
             * frame" was not a fixed unit, and the figure was not comparable
             * between two builds running at different speeds. Combined with the
             * lost resets above it read 127%, and a 125 ms/frame figure taken
             * off it is what produced the wrong pipelining ceiling. */
            /* plat_time_us, not the "now" of this function, which is
             * rt_time_us: the guest clock, which rt_time_adapt deliberately
             * slows when the host falls behind -- to 80% of real time on the
             * world map. s_gx_busy_us is real microseconds, so dividing it by
             * a guest-clock span inflated the share by 1/0.80, and that -- not
             * the lost resets -- is where the impossible 126% came from. The
             * two clocks must not be mixed in one ratio. */
            static uint32_t gx_last, gx_frames;
            static uint64_t gx_t0;
            uint64_t gx_now = plat_time_us();
            uint32_t busy = s_gx_busy_us - gx_last;     /* wraps correctly */
            gx_last += busy;
            if (gx_t0 && gx_now > gx_t0) {
                uint64_t span = gx_now - gx_t0;
                uint32_t frames = g_progress - gx_frames;
                rt_log("[gx] GX thread busy %.0f%% of wall clock, %.1f ms per logical "
                       "frame (%lu frames in %.1f s)",
                       100.0 * busy / (double)span,
                       frames ? busy / 1000.0 / frames : 0.0,
                       (unsigned long)frames, span / 1e6);
            }
            gx_t0 = gx_now;
            gx_frames = g_progress;
        }
        /* Keyed on presented frames, not on the VI count: the VI is paced from
         * the wall clock, so "frame N" there is just the time again. The input
         * the intro_fixed auto-advance synthesises is a function of the poll
         * count, so the game is in the same state at the same presented frame
         * whatever the speed -- which makes "seconds to presented frame N" a
         * fixed-work number two builds can be compared on. */
        static uint32_t next_mark;
        if (g_progress >= next_mark) {
            next_mark = g_progress + 300;
            /* Elapsed time on this line is what makes two builds comparable.
             * A faster build reaches a different part of the game by any given
             * second, so "frames in 180 s" measures the scene mix as much as
             * the speed; "seconds to frame 3000" is the same work either way. */
            /* Real elapsed time, from plat_time_us. This line used rt_time_us,
             * so "at 198 s" was 198 guest seconds -- 247 real ones at the 80%
             * the guest clock had slowed to. Worse for comparing two builds:
             * rt_time_adapt sets that scale from how far behind each build is,
             * so a faster build also earns a faster clock and its "seconds to
             * frame N" shrinks twice over. The guest figure is still worth
             * printing, because it is the clock the game itself keeps. */
            static uint64_t t_start, g_start;
            uint64_t now = plat_time_us(), gnow = rt_time_us();
            if (!t_start) {
                t_start = now;
                g_start = gnow;
            }
            /* g_progress is logical frames, drawn or skipped; only
             * g_frames_drawn reached the screen. This line said "drawn" for
             * g_progress, which overstated the visible rate threefold under
             * the default one-in-three pacing. */
            rt_log("[stats] %lu logical frames, %lu drawn at %.1f s real (%.1f s guest) (vi %lu): vi irq %lu, gx %lu KiB in %lu pipe stores, draw-done %lu, tokens %lu (last %04X)",
                   (unsigned long)g_progress, (unsigned long)g_frames_drawn,
                   (now - t_start) / 1e6, (gnow - g_start) / 1e6,
                   (unsigned long)s_retrace_count,
                   (unsigned long)s_stat_vi_irq,
                   (unsigned long)(s_stat_gx_bytes >> 10),
                   (unsigned long)s_stat_fifo_calls, (unsigned long)s_stat_draw_done,
                   (unsigned long)s_stat_tokens, s_pe_token);
        }
        if (!plat_frame())
            rt_fatal("quit requested after %lu frames", (unsigned long)s_retrace_count);
    }
}

static uint32_t pi_cause(void)
{
    uint32_t c = PI_RSWST;
    for (int i = 0; i < 4; i++)
        if ((s_vi_di[i][0] & 0x9000) == 0x9000)
            c |= PI_VI;
    if ((s_pe_ctrl & 0x5) == 0x5)
        c |= PI_PE_TOKEN;
    if ((s_pe_ctrl & 0xA) == 0xA)
        c |= PI_PE_FINISH;
    if (dsp_interrupt_pending())
        c |= PI_DSP;
    return c;
}

int hw_external_pending(void) { return (pi_cause() & s_pi_mask & ~PI_RSWST) != 0; }

uint32_t hw_frame_count(void) { return s_retrace_count; }
uint64_t hw_next_retrace_us(void) { return s_next_retrace_us; }

/* -------------------------------------------------------------- GX FIFO */

void gx_feed(const uint8_t *data, uint32_t n);

/* PE status bits are set by the GX thread and cleared by the guest */
#ifdef _MSC_VER
#include <intrin.h>
static void pe_set(long bits) { _InterlockedOr(&s_pe_ctrl, bits); }
static int pe_cas(long old, long v) { return _InterlockedCompareExchange(&s_pe_ctrl, v, old) == old; }
static void full_fence(void) { _mm_mfence(); }
#else
static void pe_set(long bits) { __atomic_fetch_or(&s_pe_ctrl, bits, __ATOMIC_SEQ_CST); }
static int pe_cas(long old, long v)
{
    return __atomic_compare_exchange_n(&s_pe_ctrl, &old, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}
static void full_fence(void) { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
#endif

/* GX thread: like the real GPU, the command processor (parsing, vertex
 * transform, texture decoding, batching for the host renderer) runs
 * alongside the CPU. The guest appends to a ring buffer; bytes are published
 * in chunks and at sync points (interrupt polls, PE/CP register reads). Draw
 * done and token interrupts are raised by the GX thread when it gets there.
 * NSMBW_GX_THREAD=0 runs it synchronously instead. */
#ifdef __3DS__
#define RING_SIZE (2u << 20)        /* a few tens of KiB per frame */
#else
#define RING_SIZE (8u << 20)
#endif
#define PUBLISH_CHUNK 2048
static uint8_t *s_ring;
static volatile uint32_t s_ring_w, s_ring_r;   /* published write / consumed read */
static uint32_t s_ring_wl;                     /* producer's local write position */
static volatile long s_gx_sleeping;
static plat_sem *s_gx_wake;

static void gx_publish(void)
{
    stage_flush();
    if (s_ring_wl == s_ring_w)
        return;
    full_fence();
    s_ring_w = s_ring_wl;
    full_fence();
    if (s_gx_sleeping) {
        s_gx_sleeping = 0;
        plat_sem_post(s_gx_wake);
    }
}

static void gx_thread(void *arg)
{
    (void)arg;
    for (;;) {
        uint32_t r = s_ring_r, w = s_ring_w;
        if (r == w) {
            /* spin briefly, then sleep until the producer publishes */
            int spins = 0;
            while (s_ring_w == r && spins++ < 2000)
                plat_sleep_us(0);
            if (s_ring_w == r) {
                s_gx_sleeping = 1;
                full_fence();
                if (s_ring_w == r)
                    plat_sem_wait(s_gx_wake);
                s_gx_sleeping = 0;
            }
            continue;
        }
        full_fence();
        uint32_t n = w - r, off = r % RING_SIZE;
        if (n > RING_SIZE - off)
            n = RING_SIZE - off;
        if (n > 65536)
            n = 65536;
        uint64_t t0 = plat_time_us();
        gx_feed(s_ring + off, n);
        s_gx_busy_us += (uint32_t)(plat_time_us() - t0);
        full_fence();
        s_ring_r = r + n;
    }
}

/* Everything a stalled frame needs explaining. A guest blocked in GXDrawDone
 * is waiting for the PE finish interrupt, and that interrupt has to survive
 * three separate gates: the GX thread must reach the PE_DONE command in the
 * ring (draw-done), the status bit must still be set in pe_ctrl, and the PI
 * mask must let it through. Printing all three says which gate it died at,
 * which reading the code cannot. */
void hw_state_log(void)
{
    long pe = s_pe_ctrl;
    uint32_t cause = pi_cause();
    rt_log("[hw] pe_ctrl %02lX (finish: %s status, %s enabled), pi_cause %05lX, pi_mask %05lX, %s",
           (unsigned long)(pe & 0xF), (pe & 0x8) ? "has" : "no", (pe & 0x2) ? "is" : "not",
           (unsigned long)cause, (unsigned long)s_pi_mask,
           hw_external_pending() ? "EXTERNAL PENDING" : "nothing pending");
    rt_log("[hw] vi_di0 %04X, draw-done %lu, tokens %lu, gx thread %s, ring r %lu w %lu wl %lu",
           s_vi_di[0][0], (unsigned long)s_stat_draw_done, (unsigned long)s_stat_tokens,
           s_gx_threaded > 0 ? "on core 2" : "synchronous", (unsigned long)s_ring_r,
           (unsigned long)s_ring_w, (unsigned long)s_ring_wl);
}

static void gx_put(const uint8_t *b, uint32_t n)
{
    static int init;
    if (!init) {
        init = 1;
        const char *e = getenv("NSMBW_GX_THREAD");
        s_gx_threaded = e ? atoi(e) != 0 : plat_cpu_count() > 1;
        /* On a console the GX thread really does run beside the guest, on
         * core 2; under an emulator it only appears to. Anything that depends
         * on the two racing therefore behaves differently on hardware, so
         * "gx_single" takes the thread away and runs the command processor on
         * the guest thread, which is the control for that whole class of bug. */
        if (s_gx_threaded && rt_debug_flag("gx_single")) {
            rt_log("gx: gx_single set, running the command processor synchronously");
            s_gx_threaded = 0;
        }
        if (s_gx_threaded) {
            s_ring = malloc(RING_SIZE);
            s_gx_wake = plat_sem_create();
            if (!s_ring || plat_gx_thread_start(gx_thread, NULL, 1024 * 1024) < 0)
                s_gx_threaded = 0;
        }
    }
    if (!s_gx_threaded) {
        gx_feed(b, n);
        return;
    }
    if (s_ring_wl + n - s_ring_r > RING_SIZE) {        /* full: let the GX thread catch up */
        PROF_BEGIN(rf);
        do {
            gx_publish();
            plat_sleep_us(0);
        } while (s_ring_wl + n - s_ring_r > RING_SIZE);
        PROF_END(rf, PROF_RINGFULL);
    }
    {
        /* Two memcpys rather than a byte at a time: the guest pushes about
         * 66 KiB a frame through here, and every GX SDK call that writes the
         * write-gather pipe pays this per byte. RING_SIZE is a power of two,
         * so the offset is a mask. */
        uint32_t off = s_ring_wl & (RING_SIZE - 1);
        uint32_t first = RING_SIZE - off;
        if (first > n)
            first = n;
        memcpy(s_ring + off, b, first);
        if (n > first)
            memcpy(s_ring, b + first, n - first);
    }
    s_ring_wl += n;
    if (s_ring_wl - s_ring_w >= PUBLISH_CHUNK)
        gx_publish();
}

/* wait until the GX thread has processed everything written so far */
void gx_sync(void)
{
    if (s_gx_threaded <= 0)
        return;
    gx_publish();
    if (s_ring_r != s_ring_wl) {
        PROF_BEGIN(gs);
        do
            plat_sleep_us(0);
        while (s_ring_r != s_ring_wl);
        PROF_END(gs, PROF_GXSYNC);
    }
}

/* How far the GX thread is behind, in pictures. The ring holds dozens of them,
 * and with the guest the faster side it used to fill: a second and more of
 * latency, and the guest long since free to reuse the memory those pictures
 * were still going to be drawn from. The main loop keeps it to one picture. */
static uint32_t s_picture_end[2];              /* ring position after the last two */

void gx_picture_mark(void)
{
    gx_publish();
    s_picture_end[0] = s_picture_end[1];
    s_picture_end[1] = s_ring_wl;
}

int gx_pictures_behind(void)
{
    if (s_gx_threaded <= 0)
        return 0;
    uint32_t r = s_ring_r;
    return ((int32_t)(s_picture_end[0] - r) > 0) + ((int32_t)(s_picture_end[1] - r) > 0);
}

/* MEMFreeToExpHeap(heap, block): a big block going back is a display list, a
 * texture, a vertex buffer or a heap full of them, and what is queued may
 * still draw from it. The hardware's fence is GXDrawDone, which is answered
 * early here (see sniff_draw_done), so the wait has to happen at this end. */
void hook_heap_free(PPCContext *c)
{
    uint32_t p = c->r[4];
    if (p && ld32(p - 12) >= 4096 && s_ring_r != s_ring_wl)
        gx_sync();
}

static uint32_t s_cp_base, s_cp_end;    /* GP (read side) FIFO, from CP registers */
static uint16_t s_cp_regs[0x40];

/* finish interrupts already raised early by sniff_draw_done below */
static volatile int s_early_pending;

/* BP writes with side effects, called by the command processor (gx.c) */
void hw_bp_event(uint32_t reg, uint32_t val)
{
    switch (reg) {
    case 0x45:                      /* PE_DONE: draw done -> finish interrupt */
        if (val & 2) {
            s_stat_draw_done++;
            /* Already signalled on the guest side by the sniffer in fifo_put:
             * signalling again would deliver the finish interrupt twice for
             * one GXDrawDone, and the guest counts them. */
            if (s_early_pending > 0) {
                s_early_pending--;
                break;
            }
            pe_set(0x8);
            rt_raise();
        }
        break;
    case 0x47:                      /* PE_TOKEN_INT */
        s_stat_tokens++;
        s_pe_token = (uint16_t)val;
        pe_set(0x4);
        rt_raise();
        break;
    case 0x48:                      /* PE_TOKEN */
        s_pe_token = (uint16_t)val;
        break;
    }
}

/* The write-gather pipe stores into the CPU FIFO (PI registers). The GPU only
 * consumes it when its FIFO is the same buffer ("linked"); while a display
 * list is being recorded the CPU FIFO points at the list instead. */
static int gp_linked(void)
{
    return s_cp_base == 0 || ((s_cp_base ^ s_fifo_base) & 0x1FFFFFE0u) == 0;
}

/* GXDrawDone serialises the whole pipeline: the game emits a PE_DONE write,
 * then sleeps until the finish interrupt. That interrupt is raised by the
 * command processor, which runs on the GX thread, so it cannot arrive until
 * the GX thread has chewed through the entire frame -- about 97 ms against the
 * guest's own 51 ms. The two never overlap, and the guest sleeping shows up
 * as "no runnable thread" (two thirds of the wall clock) rather than as a GX
 * wait.
 *
 * With gx_early_done the finish interrupt is raised where the guest emits the
 * command instead, so the guest starts the next frame while the GX thread is
 * still drawing this one. That is exactly what real hardware does NOT
 * guarantee: GXDrawDone is the game's signal that the GP has stopped reading,
 * and the GX thread here reads display lists and indexed vertex arrays
 * straight out of guest RAM. If the game reuses either within a frame, this
 * tears or corrupts.
 *
 * It is on by default because it is worth about 1.3x and the picture does
 * survive: the world map, its HUD and the menus render identically to the
 * serialised build. That is evidence, not proof -- the test harness cannot
 * get past the map, so this has never been seen inside a level -- so
 * no_early_done turns it off if anything ever tears. */
static uint8_t s_sniff_st;        /* draw-done sniffer: bytes matched of 61 45 v v v */

static void sniff_draw_done(const uint8_t *b, uint32_t n)
{
    static int on = -1;
    if (on < 0)
        on = !rt_debug_flag("no_early_done");
    if (!on)
        return;
    /* BP write: opcode 0x61, register, then a 24-bit value; bit 1 of its low
     * byte is the one that matters.
     *
     * A five-byte state machine, not the rolling 64-bit window this used to
     * be. The window shifted a 64-bit value and did two masked compares for
     * every byte the guest pushed -- about 66 KiB a frame, and a 64-bit shift
     * is several instructions on the 32-bit ARM11. Here the common byte costs
     * one compare against 0x61 and nothing else.
     *
     * It is also stricter, in the one way that matters: the window anchored
     * on any 0x61 four bytes back, so the value bytes of one BP write could
     * themselves be read as the opcode and register of another and raise a
     * draw-done that was never written. This consumes a write's three value
     * bytes instead of re-anchoring inside them. Both can still anchor on
     * vertex data that happens to read as 0x61 0x45, which is why this is a
     * sniffer and not a parser: it only brings draw-done forward, the real
     * one still arrives from the command parse on core 2, and no_early_done
     * switches it off. */
    for (uint32_t i = 0; i < n; i++) {
        uint8_t v = b[i];
        switch (s_sniff_st) {
        case 0: if (v == 0x61) s_sniff_st = 1; break;
        case 1: s_sniff_st = v == 0x45 ? 2 : (v == 0x61 ? 1 : 0); break;
        case 2: s_sniff_st = 3; break;
        case 3: s_sniff_st = 4; break;
        default:
            s_sniff_st = 0;
            if (v & 2) {
                s_early_pending++;
                pe_set(0x8);
                rt_raise();
            }
            break;
        }
    }
}

/* The guest reaches the GX FIFO four bytes at a time, through the
 * write-gather pipe, and each of those stores used to pay for the draw-done
 * scan and a ring append of its own: a full-detail frame is about 66 KiB, so
 * roughly 16,500 trips through the ring-full test, the wrap mask, two memcpy
 * calls and the publish test. The bytes are staged here and handed on in
 * blocks instead, which divides all of that by the block size. The mirror
 * write into guest memory stays per store, because that is the copy the
 * guest itself can read.
 *
 * gx_publish flushes the stage, so every path that needs core 2 to have seen
 * the stream -- hw_update, gx_sync, a read of a PE register -- gets it
 * without knowing the stage exists. gx_put calls gx_publish back, hence the
 * reentry guard.
 *
 * The cost is latency: the early draw-done can now be raised up to a block
 * late. The ring already batched by PUBLISH_CHUNK (2 KiB) before core 2 saw
 * anything, so a 256-byte block adds no order of magnitude to that. */
#define STAGE_CAP 1024
static uint8_t s_stage[STAGE_CAP];
static uint32_t s_stage_len;
static uint32_t s_stage_flush_at = 1;      /* 1: hand on every store, as before */
static int s_in_stage_flush, s_stage_init;
/* With gx_defer_mirror the copy into the guest's own FIFO memory is batched
 * with the rest instead of being made per store, which takes a host_ptr
 * lookup and a four-byte memcpy out of each of the 20,400 stores a frame and
 * leaves about eighty block copies. s_stage_w is the guest address the open
 * block begins at; s_fifo_wptr still advances per store, so anything reading
 * it sees the same value as before.
 *
 * Nothing in this runtime reads that memory back -- core 2 is fed from the
 * ring, display lists are parsed from their own buffers, and the CP registers
 * are kept separately -- so the copy only has to be in place before anyone
 * could look. Off by default all the same, because "very likely unread" is
 * not "unread". */
static int s_defer_mirror;
static uint32_t s_stage_w;

static void stage_flush(void)
{
    if (!s_stage_len || s_in_stage_flush)
        return;
    s_in_stage_flush = 1;
    uint32_t n = s_stage_len;
    s_stage_len = 0;
    if (s_defer_mirror) {
        /* One memcpy per 64 KiB guest page the block spans: host_ptr is only
         * linear within a page. */
        uint32_t w = s_stage_w, done = 0;
        while (done < n) {
            uint32_t page_left = 0x10000u - ((w + done) & 0xFFFFu);
            uint32_t chunk = n - done < page_left ? n - done : page_left;
            memcpy(host_ptr(w + done), s_stage + done, chunk);
            done += chunk;
        }
    }
    sniff_draw_done(s_stage, n);
    gx_put(s_stage, n);
    s_in_stage_flush = 0;
}

static void stage_init(void)
{
    if (s_stage_init)
        return;
    s_stage_init = 1;
    /* 256 is where the gain stopped; 1024 measured the same, and 1 -- the
     * behaviour this replaced -- costs 3 fps on a flat world map. gx_block
     * sets it, and gx_block:1 is the control. Read once from hw_init, because
     * a "have I initialised" test in the hot path is one of the things this
     * set out to remove. */
    int blk = rt_debug_num("gx_block", 256);
    if (blk < 1) blk = 1;
    if (blk > (int)STAGE_CAP) blk = STAGE_CAP;
    s_stage_flush_at = (uint32_t)blk;
    /* On by default: measured worth about 5% of core 0 and nothing in this
     * runtime reads that memory back. gx_mirror_per_store restores the copy
     * per store, which is the thing to try first if the FIFO ever looks
     * stale on hardware. */
    s_defer_mirror = !rt_debug_flag("gx_mirror_per_store");
    rt_log("gx: write-gather pipe handed on in blocks of %lu bytes, mirror %s",
           (unsigned long)s_stage_flush_at,
           s_defer_mirror ? "batched with it" : "written per store");
}

static inline __attribute__((always_inline))
void stage_add(const uint8_t *b, uint32_t n, uint32_t w)
{
    if (n >= STAGE_CAP) {                  /* far larger than any store: pass it straight on */
        stage_flush();
        if (s_defer_mirror) {
            s_stage_w = w;
            memcpy(s_stage, b, n < STAGE_CAP ? n : STAGE_CAP);
        }
        sniff_draw_done(b, n);
        gx_put(b, n);
        return;
    }
    if (s_stage_len + n > STAGE_CAP)
        stage_flush();
    if (!s_stage_len)
        s_stage_w = w;
    memcpy(s_stage + s_stage_len, b, n);
    s_stage_len += n;
    if (s_stage_len >= s_stage_flush_at)
        stage_flush();
}

/* How much of the guest's time this path costs cannot be measured by
 * switching it off. Two attempts hung: dropping the bytes outright parked
 * every thread of the game in SelectThread, because the guest blocks in
 * OSReceiveMessage on GX draw-done and sniff_draw_done below is what raises
 * it; keeping the sniffer but cutting the feed to core 2 hung too, and its
 * log says why -- "0 frames in 2.0 s", because gfx_present is called from
 * gfx_efb_copy inside the command stream, so the ring is the frame clock and
 * a guest deprived of it never finishes a frame at all. Hence a measurement
 * rather than a bisection.
 *
 * Timing it from the inside failed as well, and is worth recording so it is
 * not tried again: sampling one call in 256 and scaling reported the path as
 * 93% of core 0's wall clock where game code was 87% of it, which cannot be,
 * and one window read 481%. plat_time_us is an SVC and costs more than the
 * few dozen instructions it was bracketing, so the estimator was measuring
 * itself and multiplying the error by 256. What is counted here instead is
 * calls, which is free, and the question of cost is settled by cutting the
 * path and watching the frame rate. */
/* The wrap case and anything else the fast path below will not take. Out of
 * line so that the fast path can be inlined into gx_fifo_write8/16/32
 * without dragging this loop into each of them. */
static void fifo_put_slow(const uint8_t *b, uint32_t n)
{
    uint32_t base = s_fifo_base & 0x1BFFFFFFu, end = s_fifo_end & 0x1BFFFFFFu;
    for (uint32_t i = 0; i < n && base && end > base; i++) {
        uint32_t w = s_fifo_wptr & 0x1BFFFFFFu;    /* bit 26 is the wrap flag */
        if (w < base || w > end) {
            s_fifo_wptr = s_fifo_base;
            w = base;
        }
        st8(w, b[i]);
        s_fifo_wptr++;
        if (s_fifo_end && (s_fifo_wptr & 0x1BFFFFFFu) > (s_fifo_end & 0x1BFFFFFFu))
            s_fifo_wptr = s_fifo_base | 0x04000000u;     /* wrap flag */
    }
    s_stat_gx_bytes += n;
    /* This path wrote the bytes itself, so the block must not write them
     * again: flush what is open, then hand these on without staging. */
    if (gp_linked()) {
        stage_flush();
        sniff_draw_done(b, n);
        gx_put(b, n);
    }
    s_stat_fifo_calls++;
}

/* Fast path for the overwhelmingly common case: the burst is a few bytes from
 * one write-gather-pipe store, it lands inside the FIFO well short of the end,
 * and it does not straddle a 64 KiB guest page (so the host bytes are
 * contiguous). fifo_put_slow above is correct for every case but pays a bounds
 * test, a wrap test and a page lookup per byte.
 *
 * Inlined into the three entry points rather than called: a store used to
 * descend four calls deep -- mmio_st32, gx_fifo_write32, fifo_put, stage_add
 * -- building a four-byte buffer on the way, and the guest makes 20,400 of
 * them a frame. */
static inline __attribute__((always_inline))
void fifo_put(const uint8_t *b, uint32_t n)
{
    uint32_t base = s_fifo_base & 0x1BFFFFFFu, end = s_fifo_end & 0x1BFFFFFFu;
    uint32_t w = s_fifo_wptr & 0x1BFFFFFFu;
    if (base && end > base && w >= base && n && w + n < end &&
        (w >> 16) == ((w + n - 1) >> 16)) {
        /* unlinked is a display list being recorded: the block never sees it */
        int linked = gp_linked();
        if (!s_defer_mirror || !linked)
            memcpy(host_ptr(w), b, n);
        s_fifo_wptr += n;
        s_stat_gx_bytes += n;
        if (linked)
            stage_add(b, n, w);
        s_stat_fifo_calls++;
        return;
    }
    fifo_put_slow(b, n);
}

void gx_fifo_write8(uint8_t v) { fifo_put(&v, 1); }

/* a whole matrix at once, for the native uploads in hle_math.c */
void gx_fifo_write_block(const uint8_t *b, uint32_t n) { fifo_put(b, n); }

void gx_fifo_write16(uint16_t v)
{
    uint8_t b[2] = {(uint8_t)(v >> 8), (uint8_t)v};
    fifo_put(b, 2);
}

void gx_fifo_write32(uint32_t v)
{
    uint8_t b[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
    fifo_put(b, 4);
}

/* ---------------------------------------------------------- register I/O */

static void unknown(const char *what, uint32_t a, uint32_t v)
{
    if (s_unknown_logged++ < 200)
        rt_log("mmio %s %08lX = %08lX", what, (unsigned long)a, (unsigned long)v);
}

static uint32_t reg_read32(uint32_t a)
{
    if (is_dsp(a))
        return dsp_read32(a & 0xFF);
    if (is_pi(a)) {
        switch (reg_off(a) & 0xFFF) {
        case 0x000: return pi_cause();
        case 0x004: return s_pi_mask;
        case 0x00C: return s_fifo_base;
        case 0x010: return s_fifo_end;
        case 0x014: return s_fifo_wptr;
        case 0x024: return 0;                 /* reset code: cold boot */
        case 0x02C: return 0x246500B1;        /* Flipper/Hollywood revision */
        }
    }
    if (is_vi(a)) {
        uint32_t o = reg_off(a) & 0xFF;
        if (o == 0x2C)
            return vi_current_line() << 16 | 1;
        if (o >= 0x30 && o < 0x40) {
            int i = (o - 0x30) / 4;
            return (uint32_t)s_vi_di[i][0] << 16 | s_vi_di[i][1];
        }
    }
    if (is_exi(a) && (reg_off(a) & 0xF) == 0xC)
        return 0;                             /* transfer never busy */
    if (is_ai(a)) {
        switch (reg_off(a) & 0x1F) {
        case 0x00: return s_aicr;
        case 0x08: return ai_sample_count();
        }
    }
    return ld32(a);                           /* scratch-backed register file */
}

static uint32_t reg_read16(uint32_t a)
{
    if (is_dsp(a))
        return dsp_read16(a & 0xFF);
    if (is_vi(a)) {
        uint32_t o = reg_off(a) & 0xFF;
        if (o == 0x2C) return vi_current_line();
        if (o == 0x2E) return 1;
        if (o >= 0x30 && o < 0x40)
            return s_vi_di[(o - 0x30) / 4][(o & 2) >> 1];
    }
    if (is_pe(a)) {
        uint32_t o = reg_off(a) & 0xFF;
        if (s_gx_threaded > 0)
            gx_publish();
        if (o == 0x0A) return (uint16_t)s_pe_ctrl;
        if (o == 0x0E) return s_pe_token;
    }
    if (is_cp(a)) {
        uint32_t o = reg_off(a) & 0xFF;
        if (o == 0x00) {                      /* CP status: GP idle once the GX thread caught up */
            gx_sync();
            return 0x000C;
        }
    }
    if (is_pi(a) || is_exi(a))
        return reg_read32(a & ~3u) >> ((a & 2) ? 0 : 16) & 0xFFFF;
    return ld16(a);
}

static void reg_write32(uint32_t a, uint32_t v)
{
    if (is_dsp(a)) {
        dsp_write32(a & 0xFF, v);
        return;
    }
    st32(a, v);
    if (is_pi(a)) {
        switch (reg_off(a) & 0xFFF) {
        case 0x004: s_pi_mask = v; rt_raise(); return;
        case 0x00C: s_fifo_base = v; return;
        case 0x010: s_fifo_end = v; return;
        case 0x014: s_fifo_wptr = v & 0x3FFFFFFF; return;
        }
        return;
    }
    if (is_vi(a)) {
        uint32_t o = reg_off(a) & 0xFF;
        if (o >= 0x30 && o < 0x40) {
            int i = (o - 0x30) / 4;
            uint16_t hi = (uint16_t)(v >> 16);
            s_vi_di[i][0] = (hi & 0x7FFF) | (s_vi_di[i][0] & hi & 0x8000);
            s_vi_di[i][1] = (uint16_t)v;
        }
        return;
    }
    if (is_exi(a) && (reg_off(a) & 0xF) == 0xC) {
        st32(a, v & ~1u);                     /* transfer completes instantly */
        st32((a & ~0xFu), ld32(a & ~0xFu) | 0x8);   /* CSR: TCINT */
        return;
    }
    if (is_ai(a)) {
        switch (reg_off(a) & 0x1F) {
        case 0x00: {
            uint32_t was = s_aicr & 1;
            if (v & 0x20)                     /* SCRESET */
                s_ai_base_count = 0;
            else if (was && !(v & 1))
                s_ai_base_count = ai_sample_count();
            if (!was && (v & 1))
                s_ai_start_us = rt_time_us();
            if (v & 0x20)
                s_ai_start_us = rt_time_us();
            s_aicr = v & ~0x20u & ~0x8u;      /* SCRESET self-clears, AIINT never set */
            return;
        }
        case 0x08:
            s_ai_base_count = v;
            s_ai_start_us = rt_time_us();
            return;
        }
    }
}

static void reg_write16(uint32_t a, uint16_t v)
{
    if (is_dsp(a)) {
        dsp_write16(a & 0xFF, v);
        return;
    }
    if (is_vi(a)) {
        uint32_t o = reg_off(a) & 0xFF;
        if (o >= 0x30 && o < 0x40) {
            int i = (o - 0x30) / 4;
            if (o & 2) {
                s_vi_di[i][1] = v;
            } else {
                s_vi_di[i][0] = (v & 0x7FFF) | (s_vi_di[i][0] & v & 0x8000);
            }
            return;
        }
    }
    if (is_cp(a)) {
        uint32_t o = (reg_off(a) & 0x7F) >> 1;
        s_cp_regs[o] = v;
        s_cp_base = (uint32_t)s_cp_regs[0x22 >> 1] << 16 | s_cp_regs[0x20 >> 1];
        s_cp_end = (uint32_t)s_cp_regs[0x26 >> 1] << 16 | s_cp_regs[0x24 >> 1];
        st16(a, v);
        return;
    }
    if (is_pe(a) && (reg_off(a) & 0xFF) == 0x0A) {
        /* bits 2/3 are write-1-to-clear status, bits 0/1 enables */
        for (;;) {
            long old = s_pe_ctrl;
            if (pe_cas(old, (long)((v & 0x3) | (old & 0xC & ~(v & 0xC)))))
                break;
        }
        rt_raise();
        return;
    }
    if (is_pi(a) || is_exi(a)) {
        uint32_t w = reg_read32(a & ~3u);
        w = (a & 2) ? (w & 0xFFFF0000u) | v : (w & 0xFFFFu) | (uint32_t)v << 16;
        reg_write32(a & ~3u, w);
        return;
    }
    st16(a, v);
}

/* ---------------------------------------------------------------- mmio_* */

uint32_t mmio_ld8(uint32_t a)  { return ld8(a); }
uint32_t mmio_ld16(uint32_t a) { return reg_read16(a); }
uint32_t mmio_ld32(uint32_t a) { return reg_read32(a); }
uint64_t mmio_ld64(uint32_t a) { return (uint64_t)reg_read32(a) << 32 | reg_read32(a + 4); }
double mmio_ldf32(uint32_t a)  { unknown("ldf32", a, 0); return ldf32(a); }

void mmio_st8(uint32_t a, uint8_t v)
{
    if (is_wgpipe(a))
        gx_fifo_write8(v);
    else
        st8(a, v);
}

void mmio_st16(uint32_t a, uint16_t v)
{
    if (is_wgpipe(a))
        gx_fifo_write16(v);
    else
        reg_write16(a, v);
}

void mmio_st32(uint32_t a, uint32_t v)
{
    if (is_wgpipe(a))
        gx_fifo_write32(v);
    else
        reg_write32(a, v);
}

void mmio_st64(uint32_t a, uint64_t v)
{
    mmio_st32(a, (uint32_t)(v >> 32));
    mmio_st32(a + 4, (uint32_t)v);
}

void mmio_stf32(uint32_t a, double v)
{
    float f = (float)v;
    uint32_t u;
    memcpy(&u, &f, 4);
    mmio_st32(a, u);
}
