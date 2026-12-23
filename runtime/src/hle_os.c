/* OS-level HLE: guest threads, context switches, interrupt delivery, timers.
 *
 * The game's own scheduler (OSThread.c) stays recompiled. What we replace are
 * the CPU primitives it is built on:
 *
 *  - Every guest context that is running or suspended lives on a host thread
 *    with its own host stack. Only the thread holding the "baton" executes
 *    guest code; the others sleep on a semaphore.
 *  - OSSaveContext returns twice. The lifter emits setjmp() at each call site
 *    (in the caller's frame) and calls rt_save_context() to record it.
 *  - OSLoadContext either longjmps back to such a save point (possibly on
 *    another host thread: baton handoff) or starts a fresh context
 *    (OSCreateThread'd: srr0 = entry) on an idle host thread.
 *  - Interrupts are delivered only at safe points: OSEnableInterrupts /
 *    OSRestoreInterrupts and busy-wait loops (rt_poll). Delivery calls the
 *    game's real exception handler, which ends with OSLoadContext.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include "runtime.h"
#include "platform.h"

/* OSContext layout */
#define CTX_GPR   0x000
#define CTX_CR    0x080
#define CTX_LR    0x084
#define CTX_CTR   0x088
#define CTX_XER   0x08C
#define CTX_FPR   0x090
#define CTX_FPSCR 0x194
#define CTX_SRR0  0x198
#define CTX_SRR1  0x19C
#define CTX_STATE 0x1A2
#define CTX_GQR   0x1A4
#define CTX_PSF   0x1C8

#define OS_CURRENTCONTEXT_PADDR 0x800000C0u
#define OS_CURRENTCONTEXT       0x800000D4u
#define MARK_IRQ                0xFFFFFFF0u   /* srr0 of contexts saved by our dispatcher */

#define EXC_EXTERNAL   4
#define EXC_DECREMENTER 8

/* deep guest call chains; on the 3DS memory is tight (88 MiB of guest RAM in
 * ~110 MiB of heap) and measured depths stay well below this */
#ifdef __3DS__
#define HOST_STACK (512 * 1024)
#else
#define HOST_STACK (2 * 1024 * 1024)
#endif

volatile uint32_t g_rt_pending;

/* ------------------------------------------------------------------ log */

void rt_log(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    plat_log_write(buf);
}

#ifdef RT_TRACE_RING
uint32_t g_trace_ring[1024];
uint32_t g_trace_pos;
#endif

static struct HostThread *s_cur_for_dump(void);

/* called by the PC watchdog: recent guest function entries */
void rt_debug_dump(void)
{
#ifdef RT_TRACE_ENABLED
    const char *env = getenv("NSMBW_TRACE_DEPTH");
    uint32_t depth = env ? (uint32_t)atoi(env) : 64, pos = g_trace_pos;
    for (uint32_t k = depth > 1024 ? 1024 : depth; k > 0; k--) {
        uint32_t a = g_trace_ring[(pos - k) & 1023], off;
        const char *n = symbol_name(a, &off);
        if (!strncmp(n, "_savegpr", 8) || !strncmp(n, "_restgpr", 8))
            continue;
        rt_log("  %08lX %s%s", (unsigned long)a, off ? "~" : "", n);
    }
#endif
}

/* Guest OS threads with their call chains (state, priority, wait queue,
 * return addresses from the stack back chain), for diagnosing hangs. */
void rt_guest_threads_dump(void)
{
    static const char *states[] = {"?", "ready", "running", "?", "waiting", "?", "?", "?", "moribund"};
    uint32_t th = ld32(0x800000DC), cur = ld32(0x800000E4);
    rt_log("guest threads (current %08lX):", (unsigned long)cur);
    hw_state_log();
    rt_irq_log();
    PPCContext *c = (PPCContext *)s_cur_for_dump();
    if (c) {
        uint32_t off, sp = c->r[1];
        rt_log(" live: lr %08lX %s+0x%lX r3 %08lX r4 %08lX r5 %08lX r31 %08lX", (unsigned long)c->lr,
               symbol_name(c->lr, &off), (unsigned long)off, (unsigned long)c->r[3], (unsigned long)c->r[4],
               (unsigned long)c->r[5], (unsigned long)c->r[31]);
        for (int k = 0; k < 16 && sp >= 0x80000000u && sp < 0x94000000u; k++) {
            uint32_t next = ld32(sp);
            if (!next || next <= sp)
                break;
            uint32_t ra = ld32(next + 4);
            rt_log("   <- %08lX %s+0x%lX", (unsigned long)ra, symbol_name(ra, &off), (unsigned long)off);
            sp = next;
        }
    }
    for (int n = 0; th && n < 32; n++, th = ld32(th + 0x2FC)) {
        uint32_t state = ld16(th + 0x2C8);
        uint32_t srr0 = ld32(th + 0x198), lr = ld32(th + 0x84), sp = ld32(th + 4), off;
        rt_log(" thread %08lX %s prio %lu queue %08lX pc %08lX %s", (unsigned long)th,
               state < 9 ? states[state] : "?", (unsigned long)ld32(th + 0x2D0), (unsigned long)ld32(th + 0x2DC),
               (unsigned long)srr0, symbol_name(srr0, &off));
        rt_log("   lr %08lX %s", (unsigned long)lr, symbol_name(lr, &off));
        for (int k = 0; k < 14 && sp >= 0x80000000u && sp < 0x94000000u; k++) {
            uint32_t next = ld32(sp);
            if (!next || next <= sp)
                break;
            uint32_t ra = ld32(next + 4);
            rt_log("   <- %08lX %s+0x%lX", (unsigned long)ra, symbol_name(ra, &off), (unsigned long)off);
            sp = next;
        }
    }
}

/* OSFatal(GXColor fg, GXColor bg, const char *msg): the game gave up. The
 * SDK would draw msg and spin with interrupts off; log it and the guest call
 * stacks instead */
void hle_OSFatal(PPCContext *c)
{
    char msg[256];
    uint32_t i = 0, off;
    for (; i + 1 < sizeof msg && c->r[5]; i++) {
        msg[i] = (char)ld8(c->r[5] + i);
        if (!msg[i])
            break;
    }
    msg[i] = 0;
    rt_log("OSFatal called from %08lX %s: %s", (unsigned long)c->lr, symbol_name(c->lr, &off), msg);
    extern void ios_dump_recent(void);
    ios_dump_recent();
#ifdef RT_TRACE_RING
    rt_log("last guest functions entered:");
    for (uint32_t k = 96; k > 0; k--) {
        uint32_t a = g_trace_ring[(g_trace_pos - k) & 1023];
        rt_log("  %08lX %s", (unsigned long)a, symbol_name(a, &off));
    }
#endif
    rt_guest_threads_dump();
    rt_fatal("the game called OSFatal");
}

void rt_fatal(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    rt_log("FATAL: %s", buf);
    PPCContext *c = (PPCContext *)s_cur_for_dump();
    if (c) {
        for (int i = 0; i < 32; i += 4)
            rt_log("  r%-2d %08lX %08lX %08lX %08lX", i, (unsigned long)c->r[i], (unsigned long)c->r[i + 1],
                   (unsigned long)c->r[i + 2], (unsigned long)c->r[i + 3]);
        rt_log("  lr %08lX ctr %08lX msr %08lX", (unsigned long)c->lr, (unsigned long)c->ctr, (unsigned long)c->msr);
    }
#ifdef RT_TRACE_ENABLED
    rt_log("last guest functions entered (oldest first, register save/restore and interrupt toggles omitted):");
    const char *env = getenv("NSMBW_TRACE_DEPTH");
    uint32_t depth = env ? (uint32_t)atoi(env) : 64;
    if (depth > 1024)
        depth = 1024;
    for (uint32_t k = depth; k > 0; k--) {
        uint32_t a = g_trace_ring[(g_trace_pos - k) & 1023];
        uint32_t off;
        const char *n = symbol_name(a, &off);
        if (!strncmp(n, "_savegpr", 8) || !strncmp(n, "_restgpr", 8) || strstr(n, "Interrupts"))
            continue;
        rt_log("  %08lX %s%s", (unsigned long)a, off ? "~" : "", n);
    }
#endif
    exit(1);
}

/* ----------------------------------------------------------------- time */

uint64_t rt_ticks(void)
{
    static uint64_t t0;
    uint64_t us = rt_time_us();
    if (!t0)
        t0 = us;
    return (us - t0) * 243 / 4;     /* 60.75 ticks per microsecond */
}

static uint64_t s_dec_deadline;
static int s_dec_armed;

void rt_dec_write(uint32_t v)
{
    s_dec_deadline = rt_ticks() + (int64_t)(int32_t)v;
    s_dec_armed = 1;
    if ((int32_t)v <= 0)
        g_rt_pending = 1;
}

uint32_t rt_dec_read(void)
{
    return (uint32_t)(int32_t)(int64_t)(s_dec_deadline - rt_ticks());
}

#ifdef RT_TRACE_ENABLED
/* poor man's sampling profiler (trace builds): the timer thread counts the
 * guest function entered last, and the counts are logged every ~10 s */
#define SAMPLE_SLOTS 4096
struct sample_slot { uint32_t addr, hits; };
static struct sample_slot s_samples[SAMPLE_SLOTS], s_inc[SAMPLE_SLOTS];
static uint32_t s_nsamples, s_idle_samples;
static volatile int s_sample_report;

static void bump(struct sample_slot *tab, uint32_t a)
{
    uint32_t h = (a * 2654435761u) >> 20;
    for (int i = 0; i < SAMPLE_SLOTS; i++, h = (h + 1) & (SAMPLE_SLOTS - 1)) {
        if (tab[h].addr == a || !tab[h].addr) {
            tab[h].addr = a;
            tab[h].hits++;
            return;
        }
    }
}

/* how far back the inclusive histogram looks; the ring records entries only,
 * so this stands in for a call stack */
#define SAMPLE_DEPTH 12

static void take_sample(void)
{
    /* A sample taken while the guest OS has no runnable thread measures the
     * scheduler's idle spin, not the game. Over half the wall clock is that
     * spin -- the main thread is asleep in GXDrawDone waiting for the GX
     * thread to drain the frame -- and counting it buries every real hotspot
     * under SelectThread. Charge only the time the game is actually running. */
    if (!ld32(0x800000E4)) {
        s_idle_samples++;
        return;
    }
    uint32_t pos = g_trace_pos;
    /* Two histograms over the same samples. The exact one credits the newest
     * entry, which is badly biased: a leaf that has already returned stays
     * newest for the whole rest of its caller's body, so straight-line time
     * in the caller lands on the callee. The inclusive one credits the newest
     * SAMPLE_DEPTH distinct entries, so a caller keeps credit for its own body
     * and the answer names a subsystem instead of whichever helper happened to
     * return last. Neither is a true stack profile -- read them together. */
    bump(s_samples, g_trace_ring[(pos - 1) & 1023]);
    {
        uint32_t seen[SAMPLE_DEPTH];
        int n = 0;
        for (uint32_t k = 1; k <= SAMPLE_DEPTH; k++) {
            uint32_t e = g_trace_ring[(pos - k) & 1023];
            int dup = 0;
            for (int i = 0; i < n; i++)
                if (seen[i] == e) { dup = 1; break; }
            if (dup)
                continue;
            seen[n++] = e;
            bump(s_inc, e);
        }
    }
    if (++s_nsamples == 10000)
        s_sample_report = 1;
}

static void sample_report(void)
{
    s_sample_report = 0;
    rt_log("[samples] %lu running samples, %lu idle (%.0f%% of the wall clock had no runnable guest thread)",
           (unsigned long)s_nsamples, (unsigned long)s_idle_samples,
           100.0 * s_idle_samples / (s_idle_samples + s_nsamples ? s_idle_samples + s_nsamples : 1));
    for (int pass = 0; pass < 2; pass++) {
        struct sample_slot *tab = pass ? s_inc : s_samples;
        rt_log("[samples] %s, excluding idle:",
               pass ? "inclusive: anywhere in the newest 12 entries" : "exact: last guest function entered");
        for (int k = 0; k < 24; k++) {
            int best = -1;
            for (int i = 0; i < SAMPLE_SLOTS; i++)
                if (tab[i].hits && (best < 0 || tab[i].hits > tab[best].hits))
                    best = i;
            if (best < 0)
                break;
            uint32_t off;
            rt_log("  %5.1f%%  %08lX %s", 100.0 * tab[best].hits / s_nsamples, (unsigned long)tab[best].addr,
                   symbol_name(tab[best].addr, &off));
            tab[best].hits = 0;
        }
    }
    memset(s_samples, 0, sizeof s_samples);
    memset(s_inc, 0, sizeof s_inc);
    s_nsamples = 0;
    s_idle_samples = 0;
}
#endif

static void timer_thread(void *arg)
{
    (void)arg;
    for (;;) {
        plat_sleep_us(1000);
#ifdef RT_TRACE_ENABLED
        take_sample();
#endif
        g_rt_pending = 1;
    }
}

void rt_raise(void) { g_rt_pending = 1; }

#ifdef __3DS__
uint64_t g_prof_us[PROF_SLOTS];
uint32_t g_prof_tick;
#endif

/* Called once per presented frame by the 3DS backend. Returns the number of
 * frames in the window it just reported, 0 otherwise, so the backend can log
 * its own per-frame counters over the same window.
 *
 * A window ends after 120 frames or 10 seconds, whichever comes first: at the
 * frame rates being optimized against, 120 frames can be two minutes. */
uint32_t rt_prof_frame(void)
{
#ifdef __3DS__
    /* frame time buckets, to tell a steady frame rate from an average of fast
     * and very slow frames */
    static const uint32_t k_edge[7] = {17000, 34000, 50000, 67000, 100000, 200000, 500000};
    static uint32_t s_bucket[8];
    static uint64_t s_worst;
    static uint64_t t0, tprev;
    static uint32_t n;
    uint64_t now = plat_time_us();
    if (!t0) {
        /* This call opens the window; it is not a frame inside it. Counting it
         * gave n frames for n-1 intervals, overstating the first window's
         * rate, and its dt of zero put a phantom sample in the "over 60 fps"
         * bucket. */
        t0 = now;
        tprev = now;
        return 0;
    }
    uint64_t dt = now - tprev;
    tprev = now;
    {
        int b = 7;
        for (int i = 0; i < 7; i++)
            if (dt < k_edge[i]) { b = i; break; }
        s_bucket[b]++;
        if (dt > s_worst)
            s_worst = dt;
    }
    n++;
    double total = (double)(now - t0);
    if (n < 120 && total < 10e6)
        return 0;
    if (total <= 0)
        return 0;
    /* Two threads, two lines. The guest runs on core 0 and the renderer on
     * core 2 at the same time, so their buckets share a wall clock but not a
     * budget: each line is a share of the same window on its own thread and
     * sums to at most 100%. The single line this replaced divided core 2's
     * T&L, submit and GPU-wait time by core 0's wall clock and then subtracted
     * all of it to form "game+rest", which is why that figure was -31%.
     *
     * "blocked on the GX thread" is the number that says which core is the
     * critical path: high means core 2 is, and making guest code faster buys
     * nothing; near zero means the reverse. */
    rt_log("[prof] %.1f fps logical: guest core 0 -- game code %.0f%%, audio %.0f%%, "
           "idle %.0f%%, blocked on the GX thread %.0f%% (ring full %.0f%%, GXDrawDone %.0f%%)",
           n * 1e6 / total,
           100 * (total - g_prof_us[PROF_AUDIO] - g_prof_us[PROF_IDLE] -
                  g_prof_us[PROF_RINGFULL] - g_prof_us[PROF_GXSYNC]) / total,
           100 * g_prof_us[PROF_AUDIO] / total, 100 * g_prof_us[PROF_IDLE] / total,
           100 * (g_prof_us[PROF_RINGFULL] + g_prof_us[PROF_GXSYNC]) / total,
           100 * g_prof_us[PROF_RINGFULL] / total, 100 * g_prof_us[PROF_GXSYNC] / total);
    /* PROF_TEX is a part of submit, shown inside it rather than added to it. */
    rt_log("[prof] renderer core 2 -- T&L %.0f%%, draw submit %.0f%% (textures %.0f%%), "
           "GPU wait %.0f%%; busy %.0f%% of wall clock",
           100 * g_prof_us[PROF_TL] / total, 100 * g_prof_us[PROF_SUBMIT] / total,
           100 * g_prof_us[PROF_TEX] / total, 100 * g_prof_us[PROF_GPUWAIT] / total,
           100 * (g_prof_us[PROF_TL] + g_prof_us[PROF_SUBMIT] + g_prof_us[PROF_GPUWAIT]) / total);
    rt_log("[frame] %lu frames, worst %lu ms; over 60/30/20/15/10/5/2 fps: "
           "%lu %lu %lu %lu %lu %lu %lu, slower %lu",
           (unsigned long)n, (unsigned long)(s_worst / 1000),
           (unsigned long)s_bucket[0], (unsigned long)s_bucket[1], (unsigned long)s_bucket[2],
           (unsigned long)s_bucket[3], (unsigned long)s_bucket[4], (unsigned long)s_bucket[5],
           (unsigned long)s_bucket[6], (unsigned long)s_bucket[7]);
    uint32_t frames = n;
    memset(g_prof_us, 0, sizeof g_prof_us);
    memset(s_bucket, 0, sizeof s_bucket);
    s_worst = 0;
    n = 0;
    t0 = now;
    return frames;
#else
    return 0;
#endif
}

int rt_debug_flag(const char *name)
{
    char path[128];
    snprintf(path, sizeof path, "%s%s", plat_data_dir(), name);
    FILE *f = fopen(path, "rb");
    if (f)
        fclose(f);
    rt_log("[debug] %s: %s", name, f ? "on" : "off");
    return f != NULL;
}

/* Like rt_debug_flag, but the file holds a decimal number, so an experiment
 * can be retuned on the device without a rebuild. An absent file, an empty
 * one, or a value <= 0 all mean "use def". */
int rt_debug_num(const char *name, int def)
{
    char path[128];
    snprintf(path, sizeof path, "%s%s", plat_data_dir(), name);
    FILE *f = fopen(path, "rb");
    if (!f) {
        rt_log("[debug] %s: %d (default)", name, def);
        return def;
    }
    char buf[32];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    int v = (int)strtol(buf, NULL, 0);
    if (v <= 0)
        v = def;
    rt_log("[debug] %s: %d", name, v);
    return v;
}

/* ------------------------------------------------------- virtual clock */

static uint64_t s_vt_base, s_rt_base, s_idle_us;
static uint32_t s_vt_scale = 1024;     /* guest us per real us, x1024 */

uint64_t rt_time_us(void)
{
    uint64_t r = plat_time_us();
    if (!s_rt_base)
        s_rt_base = r;
    return s_vt_base + (r - s_rt_base) * s_vt_scale / 1024;
}

/* real (plat_time_us) time at which the guest clock reads `guest` */
uint64_t rt_guest_to_real_us(uint64_t guest)
{
    if (guest <= s_vt_base)
        return s_rt_base;
    return s_rt_base + (guest - s_vt_base) * 1024 / s_vt_scale;
}

/* Called every 120 guest VI frames. A guest that never idles cannot keep up
 * with real time: its timer-driven threads (Wiimote, sound) then always have
 * work, never sleep, and starve the main thread. Guest time is slowed until
 * the guest idles again, as on a slower console. */
void rt_time_adapt(void)
{
    /* This slows the guest clock so a machine that cannot keep up takes fewer
     * retrace interrupts. The main loop paces itself by real time now, and
     * having no idle time to spare is its normal state, not a sign of falling
     * behind. */
    extern int g_step_pacing;
    if (g_step_pacing)
        return;
    static uint64_t t0;
    uint64_t now = plat_time_us();
    if (!t0 || now <= t0) {
        t0 = now;
        s_idle_us = 0;
        return;
    }
    uint32_t idle = (uint32_t)(s_idle_us * 1024 / (now - t0)), scale = s_vt_scale;
    t0 = now;
    s_idle_us = 0;
    if (idle < 40)                    /* < 4% idle: falling behind */
        scale = scale * 820 / 1024;
    else if (idle > 250)              /* > 25% idle: room to speed up */
        scale = scale * 1180 / 1024;
    if (scale < 100) scale = 100;     /* 10%: the emulated 3DS at 268 MHz needs it */
    if (scale > 1024) scale = 1024;
    if (scale == s_vt_scale)
        return;
    uint64_t r = plat_time_us();
    s_vt_base = rt_time_us();
    s_rt_base = r;
    s_vt_scale = scale;
    rt_log("[time] guest clock at %lu%% of real time", (unsigned long)(scale * 100 / 1024));
}

/* ------------------------------------------------------- context records */

typedef struct HostThread HostThread;

typedef struct SaveRec {
    uint32_t ctx;           /* guest OSContext address */
    uint32_t marker;        /* srr0 written at save time */
    HostThread *owner;
    int valid;
    jmp_buf jb;
} SaveRec;

enum { CMD_NONE, CMD_RESUME, CMD_START };

struct HostThread {
    PPCContext cpu;
    plat_sem *wake;
    jmp_buf top;
    int cmd;
    SaveRec *rec;
    uint32_t start_ctx;
    int nsaved;
    int id;
    uintptr_t stack_base;   /* host SP at thread entry, for stack depth checks */
    uintptr_t stack_peak;   /* deepest depth seen */
    HostThread *next;
};

#define MAX_RECS 512
static SaveRec s_recs[MAX_RECS];
static HostThread *s_cur;        /* baton holder */

/* cpu is the first member: the baton holder's guest registers */
static HostThread *s_cur_for_dump(void) { return s_cur; }
uint32_t rt_guest_sp(void) { return s_cur ? ((PPCContext *)s_cur)->r[1] : 0; }

/* for a host crash handler: the guest thread running and the last guest
 * functions entered, oldest first */
void rt_crash_report(void (*out)(const char *line))
{
    char buf[160];
    HostThread *t = s_cur_for_dump();
    if (t) {
        snprintf(buf, sizeof buf, "guest thread %d: lr %08lX r1 %08lX r3 %08lX ctr %08lX", t->id,
                 (unsigned long)t->cpu.lr, (unsigned long)t->cpu.r[1], (unsigned long)t->cpu.r[3],
                 (unsigned long)t->cpu.ctr);
        out(buf);
        /* The whole register file. lr/r1/r3/ctr alone cannot say why a loop is
         * not terminating: that needs the counter and the bound it is compared
         * against, whichever registers those happen to be. FPRs print as the
         * single-precision value guest code actually computes with. */
        for (int i = 0; i < 32; i += 4) {
            snprintf(buf, sizeof buf, "r%-2d %08lX %08lX %08lX %08lX", i,
                     (unsigned long)t->cpu.r[i], (unsigned long)t->cpu.r[i + 1],
                     (unsigned long)t->cpu.r[i + 2], (unsigned long)t->cpu.r[i + 3]);
            out(buf);
        }
        for (int i = 0; i < 32; i += 4) {
            snprintf(buf, sizeof buf, "f%-2d %-14.7g %-14.7g %-14.7g %-14.7g", i,
                     (double)(float)t->cpu.f[i].d, (double)(float)t->cpu.f[i + 1].d,
                     (double)(float)t->cpu.f[i + 2].d, (double)(float)t->cpu.f[i + 3].d);
            out(buf);
        }
        /* Guest call chain from the r1 back chain. The trace ring only records
         * entries, so a function spinning in a loop over its callees never
         * reappears in it -- the loop's own frame is exactly what the ring
         * cannot show. The lifted prologue stores the caller's r1 at 0(new r1)
         * and this function's return address at 4(caller r1), so each link of
         * the chain yields one return address.
         *
         * Every one of the 65536 pages is mapped (unmapped ones point at
         * scratch, see mem_init), so a wild link reads a junk value rather than
         * faulting; the range and ordering checks below stop it running away. */
        out("guest call chain (innermost first):");
        {
            uint32_t sp = t->cpu.r[1];
            for (int depth = 0; depth < 24; depth++) {
                uint32_t hi = (sp & 0xF0000000u) == 0x80000000u ? 0x81800000u : 0x94000000u;
                uint32_t lo = (sp & 0xF0000000u) == 0x80000000u ? 0x80000000u : 0x90000000u;
                if ((sp & 3) || sp < lo || sp + 8 > hi)
                    break;
                uint32_t next = ld32(sp);
                if (next <= sp)        /* the stack grows down: the chain goes up */
                    break;
                uint32_t ra = ld32(next + 4), off;
                if (ra < 0x80000000u || ra >= 0x81800000u)
                    break;
                snprintf(buf, sizeof buf, "  %08lX %s+0x%lX", (unsigned long)ra,
                         symbol_name(ra, &off), (unsigned long)off);
                out(buf);
                sp = next;
            }
        }
    }
#ifdef RT_TRACE_RING
    /* symbol_name returns the nearest symbol at or below the address, with up
     * to 64 KiB of slack, so an address inside a function the symbol table does
     * not name is reported under the previous named one. Printing the name
     * without its offset turns that into a confident lie: a hang at 80079060
     * read as "getRightLimit__5dBg_cFv", which actually starts at 80078C10, 450
     * bytes earlier. Print the offset -- a large one means "not really this
     * function", as where() in cpu.c already does.
     *
     * The register save/restore helpers (_savefpr_23 .. _restgpr_27, one
     * contiguous block) are entered around almost every guest call, so in a
     * 32-entry window they crowd out the callers worth seeing. Skip them and
     * scan further back instead; the ring holds 1024. */
    /* Which functions dominate the whole 1024-entry ring, not just the tail.
     * A spin shows up here as a handful of addresses sharing all the counts;
     * the printed tail alone cannot distinguish "these are the hot cycle" from
     * "these are merely the last few before the stall". */
    out("hottest functions in the trace ring (of 1024):");
    {
        enum { TOP = 14, HLO = 0x802DCCCCu, HHI = 0x802DCDC0u };
        uint32_t addr[TOP], cnt[TOP];
        int n = 0;
        for (int k = 0; k < 1024; k++) {
            uint32_t a = g_trace_ring[k];
            if (!a || (a >= HLO && a <= HHI))   /* skip the save/restore helpers */
                continue;
            int j = 0;
            while (j < n && addr[j] != a)
                j++;
            if (j < n) {
                cnt[j]++;
            } else if (n < TOP) {
                addr[n] = a;
                cnt[n++] = 1;
            }
        }
        for (int i = 0; i < n; i++) {           /* selection sort, n <= 12 */
            int best = i;
            for (int j = i + 1; j < n; j++)
                if (cnt[j] > cnt[best])
                    best = j;
            uint32_t ta = addr[i], tc = cnt[i];
            addr[i] = addr[best]; cnt[i] = cnt[best];
            addr[best] = ta; cnt[best] = tc;
            uint32_t off;
            snprintf(buf, sizeof buf, "  %4lu  %08lX %s+0x%lX", (unsigned long)cnt[i],
                     (unsigned long)addr[i], symbol_name(addr[i], &off), (unsigned long)off);
            out(buf);
        }
    }
    out("last guest functions entered:");
    {
        enum { TRACE_SHOW = 32, HELPER_LO = 0x802DCCCCu, HELPER_HI = 0x802DCDC0u };
        uint32_t pick[TRACE_SHOW], n = 0;
        for (uint32_t k = 1; k <= 1024 && n < TRACE_SHOW; k++) {
            uint32_t a = g_trace_ring[(g_trace_pos - k) & 1023];
            if (!a || (a >= HELPER_LO && a <= HELPER_HI))
                continue;
            pick[n++] = a;         /* collected newest first */
        }
        for (uint32_t i = n; i > 0; i--) {   /* printed oldest first */
            uint32_t off;
            const char *nm = symbol_name(pick[i - 1], &off);
            snprintf(buf, sizeof buf, "  %08lX %s+0x%lX", (unsigned long)pick[i - 1], nm,
                     (unsigned long)off);
            out(buf);
        }
    }
#endif
}
static HostThread *s_threads;
static int s_nthreads;

static SaveRec *rec_find(uint32_t ctx)
{
    for (int i = 0; i < MAX_RECS; i++)
        if (s_recs[i].ctx == ctx)
            return &s_recs[i];
    return NULL;
}

static SaveRec *rec_get(uint32_t ctx)
{
    SaveRec *r = rec_find(ctx);
    if (r) {
        if (r->valid) {
            rt_log("ctx: record for %08lX (marker %08lX, t%d) replaced by t%d", (unsigned long)ctx,
                   (unsigned long)r->marker, r->owner->id, s_cur->id);
#ifndef __3DS__
            { extern void plat_dump_stack(void); plat_dump_stack(); }
#endif
            r->valid = 0;
            r->owner->nsaved--;
        }
        return r;
    }
    for (int i = 0; i < MAX_RECS; i++)
        if (!s_recs[i].valid) {
            s_recs[i].ctx = ctx;
            return &s_recs[i];
        }
    rt_fatal("too many saved guest contexts");
}

static void ctx_store(PPCContext *c, uint32_t ctx, uint32_t srr0)
{
    for (int i = 0; i < 32; i++)
        st32(ctx + CTX_GPR + i * 4, c->r[i]);
    st32(ctx + CTX_CR, ppc_get_cr(c));
    st32(ctx + CTX_LR, c->lr);
    st32(ctx + CTX_CTR, c->ctr);
    st32(ctx + CTX_XER, ppc_get_xer(c));
    for (int i = 0; i < 32; i++) {
        st64(ctx + CTX_FPR + i * 8, c->f[i].u);
        fpr_t p;
        p.d = c->ps1[i];
        st64(ctx + CTX_PSF + i * 8, p.u);
    }
    st32(ctx + CTX_FPSCR, c->fpscr);
    st32(ctx + CTX_SRR0, srr0);
    st32(ctx + CTX_SRR1, c->msr);
    for (int i = 0; i < 8; i++)
        st32(ctx + CTX_GQR + i * 4, c->gqr[i]);
}

static void ctx_load(PPCContext *c, uint32_t ctx)
{
    for (int i = 0; i < 32; i++)
        c->r[i] = ld32(ctx + CTX_GPR + i * 4);
    ppc_set_cr(c, ld32(ctx + CTX_CR), 0xFF);
    c->lr = ld32(ctx + CTX_LR);
    c->ctr = ld32(ctx + CTX_CTR);
    ppc_set_xer(c, ld32(ctx + CTX_XER));
    for (int i = 0; i < 32; i++) {
        c->f[i].u = ld64(ctx + CTX_FPR + i * 8);
        fpr_t p;
        p.u = ld64(ctx + CTX_PSF + i * 8);
        c->ps1[i] = p.d;
    }
    c->fpscr = ld32(ctx + CTX_FPSCR);
    c->msr = ld32(ctx + CTX_SRR1);
    for (int i = 0; i < 8; i++)
        c->gqr[i] = ld32(ctx + CTX_GQR + i * 4);
}

static int s_debug_ctx = -1;
#define CTXLOG(...) do { if (s_debug_ctx < 0) s_debug_ctx = getenv("NSMBW_DEBUG_CTX") != NULL;                          if (s_debug_ctx) rt_log(__VA_ARGS__); } while (0)

jmp_buf *rt_save_context(PPCContext *c)
{
    uint32_t ctx = c->r[3];
    CTXLOG("[t%d] save ctx %08lX", s_cur->id, (unsigned long)ctx);
    SaveRec *r = rec_get(ctx);
    c->r[3] = 1;                  /* what the context returns when loaded */
    ctx_store(c, ctx, c->lr);
    c->r[3] = 0;                  /* what this call returns now */
    r->marker = c->lr;
    r->owner = s_cur;
    r->valid = 1;
    s_cur->nsaved++;
    return &r->jb;
}

/* ---------------------------------------------------------- host threads */

static void host_thread_main(void *arg);

static RT_NORETURN void wait_for_baton(HostThread *me)
{
    plat_sem_wait(me->wake);
    if (me->cmd == CMD_RESUME) {
        SaveRec *r = me->rec;
        me->cmd = CMD_NONE;
        ctx_load(&me->cpu, r->ctx);
        longjmp(r->jb, 1);
    }
    longjmp(me->top, 1);          /* CMD_START */
}

static RT_NORETURN void handoff(HostThread *t)
{
    HostThread *me = s_cur;
    s_cur = t;
    plat_sem_post(t->wake);
    wait_for_baton(me);
}

static HostThread *new_host_thread(int spawn)
{
    HostThread *t = calloc(1, sizeof *t);
    t->wake = plat_sem_create();
    t->id = s_nthreads++;
    t->next = s_threads;
    s_threads = t;
    if (spawn && plat_thread_start(host_thread_main, t, HOST_STACK))
        rt_fatal("cannot create host thread");
    return t;
}

static HostThread *idle_host_thread(void)
{
    for (HostThread *t = s_threads; t; t = t->next)
        if (t != s_cur && t->nsaved == 0 && t->cmd == CMD_NONE)
            return t;
    rt_log("spawning host thread %d", s_nthreads);
    return new_host_thread(1);
}

static RT_NORETURN void run_fresh(HostThread *me)
{
    PPCContext *c = &me->cpu;
    uint32_t ctx = me->start_ctx;
    me->cmd = CMD_NONE;
    ctx_load(c, ctx);
    uint32_t pc = ld32(ctx + CTX_SRR0);
    rt_log("[t%d] start context %08lX at %08lX (%s)", me->id, (unsigned long)ctx,
           (unsigned long)pc, symbol_name(pc, NULL));
    ppc_call_indirect(c, pc);
    /* the entry returned: continue at its return address (OSExitThread) */
    ppc_call_indirect(c, c->lr);
    rt_fatal("guest thread ran past its exit function");
}

static void host_thread_main(void *arg)
{
    HostThread *me = arg;
    me->stack_base = (uintptr_t)&me;
    if (setjmp(me->top))
        run_fresh(me);
    wait_for_baton(me);
}

static RT_NORETURN void switch_to_context(uint32_t ctx)
{
    uint32_t srr0 = ld32(ctx + CTX_SRR0);
    SaveRec *r = rec_find(ctx);
    CTXLOG("[t%d] load ctx %08lX srr0 %08lX rec %s", s_cur->id, (unsigned long)ctx, (unsigned long)srr0,
           r && r->valid ? (r->marker == srr0 ? "resume" : "stale") : "none");
    st16(ctx + CTX_STATE, (uint16_t)(ld16(ctx + CTX_STATE) & ~2));   /* OSLoadContext clears EXC */
    if (r && r->valid && r->marker == srr0) {
        HostThread *owner = r->owner;
        r->valid = 0;
        owner->nsaved--;
        if (owner == s_cur) {
            ctx_load(&owner->cpu, ctx);
            longjmp(r->jb, 1);
        }
        owner->cmd = CMD_RESUME;
        owner->rec = r;
        handoff(owner);
    }
    /* fresh context (OSCreateThread / OSInitContext set srr0 = entry) */
    if (!lookup_function(srr0)) {
        rt_log("ctx: [t%d] load %08lX srr0 %08lX: no resume record (rec %p valid %d marker %08lX)",
               s_cur->id, (unsigned long)ctx, (unsigned long)srr0, (void *)r, r ? r->valid : -1,
               r ? (unsigned long)r->marker : 0ul);
        for (int i = 0; i < MAX_RECS; i++)
            if (s_recs[i].valid)
                rt_log("  rec %d: ctx %08lX marker %08lX t%d", i, (unsigned long)s_recs[i].ctx,
                       (unsigned long)s_recs[i].marker, s_recs[i].owner->id);
        rt_debug_dump();
    }
    HostThread *t = s_cur->nsaved == 0 ? s_cur : idle_host_thread();
    t->cmd = CMD_START;
    t->start_ctx = ctx;
    if (t == s_cur)
        longjmp(t->top, 1);
    handoff(t);
}

void hle_OSLoadContext(PPCContext *c) { switch_to_context(c->r[3]); }

void hle_OSSaveContext_indirect(PPCContext *c)
{
    rt_fatal("OSSaveContext reached through an indirect call (lr=%08lX)", (unsigned long)c->lr);
}

/* ------------------------------------------------------------ interrupts */

static int s_in_irq;
static uint32_t s_resched_fn;
static uint32_t s_n_external, s_n_decrementer, s_n_callbacks, s_n_blocked;

/* A guest that stops making progress while the VI keeps ticking is either not
 * being handed its interrupts or is being handed them and ignoring them. The
 * counts below tell those apart: s_n_blocked rising with the others flat means
 * check_interrupts is bailing out at the top (interrupts masked, or s_in_irq
 * left set by a handler that switched context instead of returning). */
void rt_irq_log(void)
{
    PPCContext *c = (PPCContext *)s_cur_for_dump();
    rt_log("[irq] pending %lu, in_irq %d, live msr %08lX (EE %s)", (unsigned long)g_rt_pending, s_in_irq,
           c ? (unsigned long)c->msr : 0ul, c ? ((c->msr & MSR_EE) ? "on" : "OFF") : "?");
    rt_log("[irq] delivered: %lu external, %lu decrementer, %lu callbacks; %lu polls declined",
           (unsigned long)s_n_external, (unsigned long)s_n_decrementer, (unsigned long)s_n_callbacks,
           (unsigned long)s_n_blocked);
}

static void reschedule(PPCContext *c)
{
    if (!s_resched_fn)
        return;
    PPCContext saved = *c;
    ppc_call_indirect(c, s_resched_fn);
    *c = saved;
}

static void dispatch_exception(PPCContext *c, int exc)
{
    CTXLOG("[t%d] exception %d", s_cur->id, exc);
    uint32_t table = ld32(c->r[13] - 20536);   /* OSExceptionTable (see __OSSetExceptionHandler) */
    uint32_t handler = table ? ld32(table + exc * 4) : 0;
    if (!handler)
        return;
    uint32_t ctx = ld32(OS_CURRENTCONTEXT_PADDR) | 0x80000000u;
    PPCContext saved = *c;
    SaveRec *r = rec_get(ctx);
    ctx_store(c, ctx, MARK_IRQ);
    /* like the exception vector stub: the context now holds a full exception
     * state, so SelectThread switches away without OSSaveContext */
    st16(ctx + CTX_STATE, (uint16_t)(ld16(ctx + CTX_STATE) | 2));
    r->marker = MARK_IRQ;
    r->owner = s_cur;
    r->valid = 1;
    s_cur->nsaved++;
    s_in_irq++;
    if (!setjmp(r->jb)) {
        c->msr &= ~MSR_EE;
        c->r[3] = exc;
        c->r[4] = ctx;
        ppc_call_indirect(c, handler);
        if (r->valid) {           /* handler returned instead of OSLoadContext */
            r->valid = 0;
            s_cur->nsaved--;
        }
    }
    s_in_irq--;
    *c = saved;
}

/* Native "interrupt" callbacks (IOS async replies): run with the OS current
 * context pointing at a scratch exception context, like the SDK's handlers do,
 * so the scheduler only sets RunQueueHint instead of switching. */
typedef struct { uint32_t fn, a0, a1; } Callback;
static Callback s_cbq[64];
static int s_cbq_head, s_cbq_tail;

void rt_queue_callback(uint32_t fn, uint32_t a0, uint32_t a1)
{
    int next = (s_cbq_tail + 1) % 64;
    if (next == s_cbq_head)
        rt_fatal("callback queue full");
    s_cbq[s_cbq_tail] = (Callback){fn, a0, a1};
    s_cbq_tail = next;
    g_rt_pending = 1;
}

static void run_callbacks(PPCContext *c)
{
    while (s_cbq_head != s_cbq_tail) {
        Callback cb = s_cbq[s_cbq_head];
        s_cbq_head = (s_cbq_head + 1) % 64;
        PPCContext saved = *c;
        uint32_t cur = ld32(OS_CURRENTCONTEXT);
        memset(guest_ptr(RT_EXC_CONTEXT), 0, 0x2C8);
        st32(OS_CURRENTCONTEXT, RT_EXC_CONTEXT);
        st32(OS_CURRENTCONTEXT_PADDR, RT_EXC_CONTEXT & 0x3FFFFFFF);
        s_in_irq++;
        c->msr &= ~MSR_EE;
        c->r[1] -= 0x100;
        c->r[3] = cb.a0;
        c->r[4] = cb.a1;
        ppc_call_indirect(c, cb.fn);
        s_in_irq--;
        st32(OS_CURRENTCONTEXT, cur);
        st32(OS_CURRENTCONTEXT_PADDR, cur & 0x3FFFFFFF);
        *c = saved;
    }
}

/* host stack depth of guest threads: the recompiled code nests as deep as
 * the guest, and an overflow corrupts the heap silently on the 3DS */
static void note_stack_depth(void)
{
    char here;
    HostThread *t = s_cur;
    if (!t || !t->stack_base)
        return;
    uintptr_t depth = t->stack_base - (uintptr_t)&here;
    if (depth > t->stack_peak + 32 * 1024) {
        t->stack_peak = depth;
        rt_log("[stack] host thread %d at %lu KiB (sp %08lX)", t->id, (unsigned long)(depth >> 10), (unsigned long)(uintptr_t)&here);
    }
}

static void check_interrupts(PPCContext *c)
{
    note_stack_depth();
#ifdef RT_TRACE_ENABLED
    if (s_sample_report)
        sample_report();
#endif
    {
        /* idle: no current guest thread (the scheduler's idle loop) */
        static uint64_t last;
        static int was_idle;
        uint64_t now = plat_time_us();
        if (was_idle && last) {
            s_idle_us += now - last;
#ifdef __3DS__
            g_prof_us[PROF_IDLE] += now - last;
#endif
        }
        was_idle = ld32(0x800000E4) == 0;
        last = now;
        /* With no runnable thread the guest OS does not stop: it spins in
         * SelectThread waiting for an interrupt, and that spin is recompiled
         * PowerPC -- 46% of the sampler once the audio fix stopped masking
         * it. The spin is on the application core and the renderer is on
         * core 2, so the wasted cycles cost nothing by themselves, but the
         * two cores share L2 on a New 3DS and a spin that walks the thread
         * queues every pass takes memory bandwidth the GX thread wants.
         * Yielding instead should hand that bandwidth over. Kept short, and
         * behind a flag, because sleeping here delays interrupt delivery and
         * so the start of the next frame. */
        if (was_idle) {
            static int us = -1;
            if (us < 0) {
                us = rt_debug_num("idle_sleep", 0);
                if (us > 2000)
                    us = 2000;
            }
            if (us > 0)
                plat_sleep_us((uint32_t)us);
        }
    }
    if (!(c->msr & MSR_EE) || s_in_irq) {
        s_n_blocked++;
        return;
    }
    extern volatile int g_vi_hurry;
    g_rt_pending = g_vi_hurry;       /* waiting only for the display: do not wait for the tick */
    hw_update();
    int delivered = 0;
    /* IOS replies first: requests complete when they are made (disc reads
     * are synchronous), before any timer that ran out during a slow read.
     * Otherwise the DVD library's timeout alarm can fire ahead of the reply
     * and it shows its fatal "An error has occurred" screen. */
    if (s_cbq_head != s_cbq_tail) {
        run_callbacks(c);
        s_n_callbacks++;
        delivered = 1;
    }
    if (s_dec_armed && (int64_t)(rt_ticks() - s_dec_deadline) >= 0) {
        s_dec_armed = 0;
        dispatch_exception(c, EXC_DECREMENTER);
        s_n_decrementer++;
        delivered = 1;
    }
    for (int n = 0; n < 8 && hw_external_pending(); n++) {
        dispatch_exception(c, EXC_EXTERNAL);
        s_n_external++;
        delivered = 1;
    }
    if (delivered)
        reschedule(c);
}

/* A link-register sampler used to run here. It was removed: one sample a
 * millisecond still lands at the first poll after the tick, so time migrated
 * out of poll-sparse code into poll-dense code, and it blamed the AX audio
 * library for 70% of guest time where switching audio off proved 15%. Use the
 * gx_* switches and compare frame rates instead -- that is what measured the
 * renderer honestly. */
void rt_poll_slow(PPCContext *c) { check_interrupts(c); }

/* DCZeroRange: zero whole 32-byte blocks, as dcbz does. The guest loop runs
 * one dcbz per block with an interrupt poll each time round -- 2,048 of them
 * to clear 64 KiB -- where the host can do the whole range at once. The
 * address arithmetic below is the guest's own: round the start down to a
 * block, and count blocks over the length plus the start's offset into its
 * block. The sibling cache calls (flush, store, invalidate, icbi) are mapped
 * to hle_nop instead: there is no guest cache here, stores already go
 * straight to memory, so maintaining it is pure loop overhead. */
void hle_DCZeroRange(PPCContext *c)
{
    uint32_t addr = c->r[3], len = c->r[4];
    if (!len)
        return;
    uint32_t blocks = (len + (addr & 31u) + 31u) >> 5;
    memset(host_ptr(addr & ~31u), 0, (size_t)blocks * 32u);
}

void hle_OSEnableInterrupts(PPCContext *c)
{
    uint32_t old = (c->msr >> 15) & 1;
    c->msr |= MSR_EE;
    c->r[3] = old;
    if (g_rt_pending)
        check_interrupts(c);
}

void hle_OSRestoreInterrupts(PPCContext *c)
{
    uint32_t old = (c->msr >> 15) & 1;
    if (c->r[3])
        c->msr |= MSR_EE;
    else
        c->msr &= ~MSR_EE;
    c->r[3] = old;
    if (g_rt_pending && (c->msr & MSR_EE))
        check_interrupts(c);
}

/* ------------------------------------------------------------ misc stubs */

void hle_nop(PPCContext *c) { (void)c; }

void hle_RealMode(PPCContext *c)
{
    /* RealMode(fn): runs fn with translation off; our memory map has no MMU */
    ppc_call_indirect(c, c->r[3] | 0x80000000u);
}

/* ------------------------------------------------------------------ boot */

void rt_os_boot(uint32_t entry)
{
    s_resched_fn = symbol_addr("__OSReschedule");
    if (!s_resched_fn)
        rt_log("warning: __OSReschedule unknown, no preemption after interrupts");
    plat_service_thread_start(timer_thread, NULL, 16 * 1024);

    HostThread *main = new_host_thread(0);
    s_cur = main;
    if (setjmp(main->top))
        run_fresh(main);
    PPCContext *c = &main->cpu;
    c->r[1] = 0x816FFFF0;
    c->msr = 0x00002032;      /* FP, IR, DR; interrupts off like at boot */
    ppc_call_indirect(c, entry);
    rt_fatal("__start returned");
}
