/* 3DS platform layer (libctru). */
#ifdef __3DS__
#include <math.h>
#include <3ds.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "platform.h"
#include "menu.h"
#include "hud.h"
#include "runtime.h"
#include "guest_ram.h"
#include "net.h"
#include "ppc_context.h"   /* g_trace_ring: the profiler samples it */

/* Recompiled code nests host calls as deep as the guest call stack. */
u32 __stacksize__ = 256 * 1024;

/* The one title runs on both consoles: its header asks for 80 MiB on an Old 3DS
 * (SystemMode) and 178 MiB on a New one (SystemModeExt), and what the system
 * really gave decides the sizes here and all over the runtime (g_old3ds).
 *
 * The normal heap's address range holds 96 MiB (0x08000000-0x0E000000). Guest
 * RAM takes the top 80 of them (guest_ram.c), so libctru's heap has to end
 * below 0x08F00000. Linear memory holds the GPU's buffers and textures. */
int g_old3ds;
u32 __ctru_heap_size;
u32 __ctru_linear_heap_size;

void __real___system_allocateHeaps(void);
void __wrap___system_allocateHeaps(void)
{
    g_old3ds = OS_KernelConfig->app_memtype < 6;   /* 6, 7: 124 and 178 MiB, New 3DS only */
    __ctru_heap_size = (g_old3ds ? 9 : 28) * 512 * 1024;
    __ctru_linear_heap_size = (g_old3ds ? 33 : 104) * 512 * 1024;
    __real___system_allocateHeaps();
}

struct plat_sem { LightSemaphore s; };

plat_sem *plat_sem_create(void)
{
    plat_sem *s = malloc(sizeof *s);
    if (!s)
        rt_fatal("out of memory for a thread semaphore");
    LightSemaphore_Init(&s->s, 0, 0x7FFF);
    return s;
}

void plat_sem_wait(plat_sem *s) { LightSemaphore_Acquire(&s->s, 1); }
void plat_sem_post(plat_sem *s) { LightSemaphore_Release(&s->s, 1); }

/* ---- crashes: every thread gets an exception handler that writes
 * sdmc:/3ds/nsmbw/crash.txt (ARM registers, guest state) and exits */
static char s_report[8192];
static size_t s_report_len;

static void report_line(const char *line)
{
    size_t n = strlen(line);
    if (s_report_len + n + 1 >= sizeof s_report)
        return;
    memcpy(s_report + s_report_len, line, n);
    s_report_len += n;
    s_report[s_report_len++] = '\n';
}

/* straight to the FS service: newlib's stdio lock may be held by the thread
 * that crashed or hung */
static void report_write(const char *name)
{
    char path[64];
    snprintf(path, sizeof path, "/3ds/nsmbw/%s", name);
    Handle f;
    if (R_FAILED(FSUSER_OpenFileDirectly(&f, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""), fsMakePath(PATH_ASCII, path),
                                         FS_OPEN_WRITE | FS_OPEN_CREATE, 0)))
        return;
    u32 written;
    FSFILE_SetSize(f, 0);
    FSFILE_Write(f, &written, 0, s_report, (u32)s_report_len, FS_WRITE_FLUSH);
    FSFILE_Close(f);
}

static void crash_handler(ERRF_ExceptionInfo *e, CpuRegisters *r)
{
    static const char *const kind[] = {"prefetch abort", "data abort", "undefined instruction", "VFP"};
    char buf[160];
    s_report_len = 0;
    snprintf(buf, sizeof buf, "%s at pc %08lX, fault address %08lX (fsr %08lX)",
             e->type < 4 ? kind[e->type] : "exception", (unsigned long)r->pc, (unsigned long)e->far,
             (unsigned long)e->fsr);
    report_line(buf);
    for (int i = 0; i < 13; i += 4) {
        snprintf(buf, sizeof buf, "r%-2d %08lX %08lX %08lX %08lX", i, (unsigned long)r->r[i],
                 (unsigned long)(i + 1 < 13 ? r->r[i + 1] : 0), (unsigned long)(i + 2 < 13 ? r->r[i + 2] : 0),
                 (unsigned long)(i + 3 < 13 ? r->r[i + 3] : 0));
        report_line(buf);
    }
    snprintf(buf, sizeof buf, "sp %08lX lr %08lX cpsr %08lX  (host addresses: arm-none-eabi-addr2line -e nsmbw3ds.elf)",
             (unsigned long)r->sp, (unsigned long)r->lr, (unsigned long)r->cpsr);
    report_line(buf);
    snprintf(buf, sizeof buf, "graphics stage %lu", (unsigned long)g_gfx_stage);
    report_line(buf);
    rt_crash_report(report_line);
    report_write("crash.txt");
    svcExitProcess();
}

#define CRASH_STACK (16 * 1024)

static void catch_crashes(void)
{
    void *stack = malloc(CRASH_STACK);
    if (stack)
        threadOnException(crash_handler, (u8 *)stack + CRASH_STACK, WRITE_DATA_TO_HANDLER_STACK);
    else
        rt_log("no handler stack: a crash on this thread will not write crash.txt");
}

/* The calling thread's stack: every word of it that points into the program.
 * arm-none-eabi-addr2line -f -e nsmbw3ds.elf names them; some are left from
 * earlier calls. */
void plat_dump_stack(void)
{
    extern char __start__[], __exidx_start[];
    uint32_t *sp = (uint32_t *)__builtin_frame_address(0);
    char buf[128];
    int n = 0, len = 0, lines = 0;
    MemInfo mi;
    PageInfo pi;
    if (R_FAILED(svcQueryMemory(&mi, &pi, (u32)sp)))
        return;
    uint32_t *end = (uint32_t *)(mi.base_addr + mi.size);
    for (; sp < end && lines < 16; sp++) {
        if (*sp < (uint32_t)__start__ || *sp >= (uint32_t)__exidx_start)
            continue;
        len += snprintf(buf + len, sizeof buf - len, " %08lX", (unsigned long)*sp);
        if (++n % 8 == 0) {
            rt_log("  host stack:%s", buf);
            len = 0;
            lines++;
        }
    }
    if (len)
        rt_log("  host stack:%s", buf);
}

/* hangs: no presented frame for 30 s writes hang.txt once (graphics stage,
 * guest thread, last guest functions) */
volatile uint32_t g_gfx_stage, g_progress, g_frames_drawn;

/* ---------------------------------------------------------------- profiler
 * Where does the guest actually spend its time? Every recompiled function
 * already stores its own address into g_trace_ring on entry, for crash
 * reports, so the hook costs nothing extra -- this thread just reads the
 * newest entry at a fixed rate and tallies it.
 *
 * Sampling on a timer is the whole point. An earlier attempt sampled the
 * link register inside rt_poll_slow, which only runs at interrupt polls:
 * those cluster in particular code paths, so it reported where polls happen,
 * not where time goes, and it blamed the audio mixer for 70% of a frame that
 * turning audio off proved was worth a few per cent. A thread on a fixed
 * tick is unbiased in time.
 *
 * It attributes time to the most recently entered function, so a caller is
 * credited to its last callee -- near enough to find a hotspot. Enable with
 * sdmc:/3ds/nsmbw/gx_profile. Only built when the trace ring exists:
 * TRACE=0 strips it, and there is nothing to sample without it. */
#ifdef RT_TRACE_RING
#define PROF_SLOTS 2048
static struct { uint32_t addr, hits; } s_psamp[PROF_SLOTS];
static uint32_t s_psamp_total;

static void prof_note(uint32_t addr)
{
    uint32_t h = (addr * 2654435761u) >> 19 & (PROF_SLOTS - 1);
    for (uint32_t i = 0; i < 64; i++) {
        uint32_t k = (h + i) & (PROF_SLOTS - 1);
        if (s_psamp[k].addr == addr || !s_psamp[k].addr) {
            s_psamp[k].addr = addr;
            s_psamp[k].hits++;
            s_psamp_total++;
            return;
        }
    }
}

static void prof_report(void)
{
    if (s_psamp_total < 100) {
        rt_log("[guest] only %lu samples", (unsigned long)s_psamp_total);
        return;
    }
    rt_log("[guest] %lu samples, busiest guest functions:", (unsigned long)s_psamp_total);
    for (int rank = 0; rank < 70; rank++) {
        uint32_t best = 0, besti = PROF_SLOTS;
        for (uint32_t i = 0; i < PROF_SLOTS; i++)
            if (s_psamp[i].hits > best) { best = s_psamp[i].hits; besti = i; }
        if (besti == PROF_SLOTS || !best)
            break;
        uint32_t off = 0;
        const char *n = symbol_name(s_psamp[besti].addr, &off);
        rt_log("[guest]  %2d. %5lu.%01lu%%  %08lX  %s+%lu", rank + 1,
               (unsigned long)(best * 1000ull / s_psamp_total / 10),
               (unsigned long)(best * 1000ull / s_psamp_total % 10),
               (unsigned long)s_psamp[besti].addr, n ? n : "?", (unsigned long)off);
        s_psamp[besti].hits = 0;        /* consumed: next loop finds the runner-up */
    }
    memset(s_psamp, 0, sizeof s_psamp);
    s_psamp_total = 0;
}
#endif /* RT_TRACE_RING */

#ifdef RT_GXPROF
/* The renderer's call stack, kept by the hooks GXPROF=1 compiles in. */
static void *volatile s_gxstk[64];
static volatile int s_gxdep;
__attribute__((no_instrument_function)) void __cyg_profile_func_enter(void *fn, void *site)
{
    (void)site;
    s_gxstk[++s_gxdep & 63] = fn;
}
__attribute__((no_instrument_function)) void __cyg_profile_func_exit(void *fn, void *site)
{
    (void)fn; (void)site;
    if (s_gxdep > 0)
        s_gxdep--;
}
static struct { uint32_t fn, self, all, stamp; } s_gxf[256];
static void gxprof_sample(void)
{
    static uint32_t n;
    int d = s_gxdep;
    n++;
    for (int i = d > 63 ? 63 : d; i >= 1; i--) {
        uint32_t f = (uint32_t)s_gxstk[i], h = (f >> 2) & 255;
        for (int k = 0; k < 256; k++, h = (h + 1) & 255)
            if (s_gxf[h].fn == f || !s_gxf[h].fn) {
                s_gxf[h].fn = f;
                s_gxf[h].self += i == d;
                if (s_gxf[h].stamp != n) { s_gxf[h].stamp = n; s_gxf[h].all++; }
                break;
            }
    }
    if (n % 10000 == 0) {
        for (int k = 0; k < 256; k++)
            if (s_gxf[k].all >= 20)
                rt_log("[gxf] %08lX %lu %lu", (unsigned long)s_gxf[k].fn, (unsigned long)s_gxf[k].self, (unsigned long)s_gxf[k].all);
        rt_log("[gxf] end %lu", (unsigned long)n);
        memset(s_gxf, 0, sizeof s_gxf);
    }
}
#endif

static void profiler(void *arg)
{
    (void)arg;
#ifdef RT_TRACE_RING
    rt_log("[guest] profiler thread running");
    uint64_t next_report = plat_time_us() + 10000000ull;
    for (;;) {
        svcSleepThread(1000000LL);            /* 1 ms: about 50 samples a frame */
        prof_note(g_trace_ring[(g_trace_pos - 1) & RT_TRACE_MASK]);
#ifdef RT_GXPROF
        gxprof_sample();
#endif
        if (plat_time_us() >= next_report) {
            next_report = plat_time_us() + 10000000ull;
            prof_report();
        }
    }
#elif defined RT_GXPROF
    for (;;) {
        svcSleepThread(1000000LL);
        gxprof_sample();
    }
#endif
}

/* Inclusive profile: "stack_prof" walks the guest's stack back chain every
 * millisecond and credits each function on it once, so a function's figure is
 * the time spent in it and everything it called -- which part of the game's
 * frame, rather than which leaf. Works without the trace ring. The guest may
 * be anywhere when it is read; a torn chain costs one odd sample. Function
 * addresses only: build/gen/symbols.txt has the names there are. */
#define SPROF_SLOTS 4096
static struct { uint32_t addr, hits, parent; } *s_sprof;

static uint32_t func_start(uint32_t a)
{
    uint32_t lo = 0, hi = g_ppc_func_count;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        if (g_ppc_funcs[mid].addr <= a) lo = mid + 1; else hi = mid;
    }
    return lo ? g_ppc_funcs[lo - 1].addr : 0;
}

static void stack_profiler(void *arg)
{
    (void)arg;
    s_sprof = calloc(SPROF_SLOTS, sizeof *s_sprof);
    if (!s_sprof)
        return;
    uint32_t total = 0;
    uint64_t next_report = plat_time_us() + 10000000ull;
    for (;;) {
        svcSleepThread(1000000LL);
        uint32_t ra[48], n = 0, sp = rt_guest_sp();
        for (int k = 0; k < 48 && sp >= 0x80000000u && sp < GUEST_END && !(sp & 3); k++) {
            uint32_t next = ld32(sp);
            if (next <= sp || next >= GUEST_END)
                break;
            uint32_t a = func_start(ld32(next + 4));
            uint32_t dup = 0;
            for (uint32_t j = 0; j < n; j++)
                dup |= ra[j] == a;
            if (a && !dup)
                ra[n++] = a;
            sp = next;
        }
        total++;
        for (uint32_t j = 0; j < n; j++) {
            uint32_t h = (ra[j] * 2654435761u) >> 20;
            for (uint32_t i = 0; i < 64; i++) {
                uint32_t k = (h + i) & (SPROF_SLOTS - 1);
                if (s_sprof[k].addr == ra[j] || !s_sprof[k].addr) {
                    s_sprof[k].addr = ra[j];
                    s_sprof[k].hits++;
                    s_sprof[k].parent = j + 1 < n ? ra[j + 1] : 0;
                    break;
                }
            }
        }
        if (plat_time_us() < next_report)
            continue;
        rt_log("[stack] %lu samples", (unsigned long)total);
        for (int rank = 0; rank < 90; rank++) {
            uint32_t b = 0;
            for (uint32_t i = 1; i < SPROF_SLOTS; i++)
                if (s_sprof[i].hits > s_sprof[b].hits) b = i;
            if (s_sprof[b].hits * 100 < total)
                break;
            rt_log("[stack] %lu.%lu %08lX %08lX", (unsigned long)(s_sprof[b].hits * 100ull / total),
                   (unsigned long)(s_sprof[b].hits * 1000ull / total % 10),
                   (unsigned long)s_sprof[b].addr, (unsigned long)s_sprof[b].parent);
            s_sprof[b].hits = 0;
        }
        memset(s_sprof, 0, SPROF_SLOTS * sizeof *s_sprof);
        total = 0;
        next_report = plat_time_us() + 10000000ull;
    }
}

static void watchdog(void *arg)
{
    (void)arg;
    uint32_t last = g_progress, still = 0;
#ifdef RT_TRACE_RING
    uint32_t trace_rate = 0;
#endif
    for (;;) {
#ifdef RT_TRACE_RING
        uint32_t trace_before = g_trace_pos;
#endif
        svcSleepThread(5000000000LL);
#ifdef RT_TRACE_RING
        /* Guest function entries over the last 5 s. Without this a stalled
         * frame cannot be told apart from a slow one: a guest blocked on a
         * semaphore and a guest spinning in a hot loop both just stop
         * presenting. g_trace_pos advances once per guest function entry. */
        trace_rate = g_trace_pos - trace_before;
#endif
        if (g_progress != last) {
            last = g_progress;
            still = 0;
            continue;
        }
        if (++still != 6)
            continue;
        char buf[128];
        s_report_len = 0;
        snprintf(buf, sizeof buf, "no frame for 30 s: graphics stage %lu, frames %lu", (unsigned long)g_gfx_stage,
                 (unsigned long)g_progress);
        report_line(buf);
#ifdef RT_TRACE_RING
        snprintf(buf, sizeof buf, "guest function entries in the last 5 s: %lu (0 means blocked, not spinning)",
                 (unsigned long)trace_rate);
        report_line(buf);
#else
        report_line("built with TRACE=0: no guest function trace (rebuild without it to tell a");
        report_line("blocked guest from a spinning one, and to get the guest backtrace)");
#endif
        /* also where it can be photographed: 0x10400034 is the GPU's busy flags */
        u32 gpu = 0;
        GSPGPU_ReadHWRegs(0x400034, &gpu, 4);
        snprintf(buf, sizeof buf, "GPU busy flags %08lX", (unsigned long)gpu);
        report_line(buf);
        gfxSetDoubleBuffering(GFX_BOTTOM, false);     /* to the picture the text is written on */
        gfxScreenSwapBuffers(GFX_BOTTOM, false);
        printf("\x1b[25;1H\x1b[31mSTOPPED: no picture for 30 seconds\x1b[0m\n"
               "stage %lu, GPU %08lX, frames %lu\nSee sdmc:/3ds/nsmbw/hang.txt",
               (unsigned long)g_gfx_stage, (unsigned long)gpu, (unsigned long)g_progress);
        gfxFlushBuffers();
        rt_crash_report(report_line);
        report_write("hang.txt");
    }
}

typedef struct { void (*fn)(void *); void *arg; } ThreadStart;

static void thread_entry(void *p)
{
    ThreadStart s = *(ThreadStart *)p;
    free(p);
    catch_crashes();
    s.fn(s.arg);
}

/* ---- thread priorities
 *
 * The 3DS kernel schedules strictly by priority and does not time-slice
 * between threads of equal priority: a thread keeps the core until it blocks
 * or until a higher-priority thread becomes ready. Guest code busy-waits for
 * interrupts rather than blocking (see rt_poll in hle_os.c), so a guest thread
 * waiting on the 1 ms timer never yields -- and if the timer thread shares its
 * priority, the timer never runs and the wait never ends. That is a deadlock
 * on hardware. Azahar round-robins equal priorities, so the very same build
 * runs there, which is why this only ever showed up on a real console: the
 * boot reached the first guest thread that waits on an interrupt (the nw4r
 * sound thread) and froze with no further log output.
 *
 * The service threads must therefore outrank the guest. The exheader fixes
 * the main thread's priority and nothing may be created above it, so the
 * guest tier moves down rather than the services up. The main thread runs
 * guest code itself, so it joins the guest tier once the services exist. */
#define GUEST_PRIO_DROP 1
static s32 s_base_prio = 0x30;    /* services: watchdog, timer, profiler */
static s32 s_guest_prio = 0x31;   /* guest host threads, and main once lowered */

static void init_priorities(void)
{
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    s_base_prio = prio;
    s_guest_prio = prio + GUEST_PRIO_DROP;
    if (s_guest_prio < 0x1A)      /* below ndsp's own thread (0x18) */
        s_guest_prio = 0x1A;
    if (s_guest_prio > 0x3F)
        s_guest_prio = 0x3F;
}

static Thread create_thread(void (*fn)(void *), void *arg, uint32_t stack_size, s32 prio, int core)
{
    ThreadStart *s = malloc(sizeof *s);
    if (!s)
        return NULL;
    s->fn = fn;
    s->arg = arg;
    Thread t = threadCreate(thread_entry, s, stack_size, prio, core, true);
    if (!t)
        free(s);
    return t;
}

int plat_thread_start(void (*fn)(void *), void *arg, uint32_t stack_size)
{
    /* same core as the main thread: guest threads never run concurrently */
    Thread t = create_thread(fn, arg, stack_size, s_guest_prio, -2);
    if (!t)
        rt_log("cannot create a guest host thread (priority %ld, %lu KiB stack)",
               (long)s_guest_prio, (unsigned long)(stack_size / 1024));
    return t ? 0 : -1;
}

int plat_service_thread_start(void (*fn)(void *), void *arg, uint32_t stack_size)
{
    /* above the guest tier, so a busy-waiting guest thread cannot starve it */
    Thread t = create_thread(fn, arg, stack_size, s_base_prio, -2);
    if (!t)
        rt_log("cannot create a service thread (priority %ld): the guest will hang "
               "waiting for an interrupt that never arrives", (long)s_base_prio);
    return t ? 0 : -1;
}

uint64_t plat_time_us(void)
{
    /* ticks * 1e6 / SYSCLOCK_ARM11, as a multiply and a shift. The ARM11 has
     * no divider, so dividing a 64-bit tick count called __aeabi_uldivmod on
     * every time query, and the clock is read often. Splitting the tick count
     * keeps both products inside 64 bits for any tick value.
     *
     * M = round(2^32 * 1e6 / SYSCLOCK_ARM11). This is also more accurate than
     * dividing by the truncated 268 ticks/us: about 2 ms of drift a day
     * instead of 36 s. */
    uint64_t t = svcGetSystemTick();
    const uint64_t M = 16019311u;
    return (t >> 32) * M + (((t & 0xFFFFFFFFu) * M) >> 32);
}

void plat_sleep_us(uint32_t us) { svcSleepThread((s64)us * 1000); }

/* core 2 belongs to the application on the New 3DS (New 3DS mode, see the
 * rsf); the Old 3DS only shares core 1 with the system */
static int is_new3ds(void)
{
    bool n = false;
    APT_CheckNew3DS(&n);
    return n;
}

uint32_t plat_cpu_count(void)
{
    return !is_new3ds() && rt_debug_flag("gx_core0") ? 1 : 2;      /* see plat_gx_thread_start */
}

int plat_gx_thread_start(void (*fn)(void *), void *arg, uint32_t stack_size)
{
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    /* Old 3DS: borrow most of the system core for graphics. Never fall back to
     * a thread on core 0: threads of one priority do not take turns, so a
     * guest that polls for the end of drawing would keep it from ever running.
     * With -1 the caller draws on the guest's own thread. */
    int core = is_new3ds() ? 2 : 1;
    Result rc = core == 1 ? APT_SetAppCpuTimeLimit(80) : 0;
    Thread t = R_SUCCEEDED(rc) ? create_thread(fn, arg, stack_size, prio, core) : NULL;
    if (t)
        rt_log("gx: graphics thread on core %d", core);
    else
        rt_log("gx: no thread on core %d (%08lX), drawing on core 0", core, (unsigned long)rc);
    return t ? 0 : -1;
}

int plat_audio_thread_start(void (*fn)(void *), void *arg, uint32_t stack_size)
{
    return create_thread(fn, arg, stack_size, 0x20, 2) ? 0 : -1;
}

static FILE *s_log;

/* The bottom screen used to be a raw scroll of every log line, which is 96
 * lines a window of stats nobody can read as it flies past. Lines now go to a
 * small ring that the status panel prints at a fixed place, so the screen
 * stays legible and log.txt still receives everything. */
extern int g_gfx_skip_frame;              /* gfx_c3d.c */
#define LOGRING 7
#define LOGCOLS 40
static char s_ring[LOGRING][LOGCOLS];
static unsigned s_ring_head;

void plat_log_write(const char *line)
{
    snprintf(s_ring[s_ring_head % LOGRING], LOGCOLS, "%s", line);
    s_ring_head++;
    if (!s_log)
        s_log = fopen("sdmc:/3ds/nsmbw/log.txt", "w");
    if (s_log) {
        fputs(line, s_log);
        fputc('\n', s_log);
        /* A write to the SD card takes milliseconds: the statistics, two dozen
         * lines at a time, wait for the "[gx]" one that closes them. */
        if (line[0] != '[' || !strncmp(line, "[gx]", 4) || !strncmp(line, "[debug]", 7) ||
            !strncmp(line, "[net]", 5))
            fflush(s_log);
    }
}

/* The bottom screen console is 40 columns by 30 rows -- 320 pixels over an
 * 8-pixel font. Every line is clamped to 39 characters here rather than
 * padded by hand at each call site: the first version of this panel wrote
 * 42- and 50-character lines, each of which wrapped onto a second row and
 * scrolled the whole layout apart. */
#define PANEL_COLS 39

static void panel_at(int row, int col) { printf("\x1b[%d;%dH", row, col); }

static void panel_line(const char *fmt, ...)
{
    char b[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    printf("%-*.*s\n", PANEL_COLS, PANEL_COLS, b);
}

/* 40x30 characters on the bottom screen. Redrawn twice a second: a console
 * printf is not free, and at 8-30 fps a per-frame redraw would be a
 * measurable slice of the very frame time it reports. Cursor positioning
 * rather than a clear, so nothing flickers. */
/* The bottom screen a player sees: the title, what the buttons do, and
 * the frame rate. Drawn once; after that only the frame rate changes, once a
 * second, because a console printf is not free at four frames a second.
 *
 * The statistics screen this replaced reported heap, linear and VRAM free,
 * the flag list and a scrolling log. That is the right screen for finding a
 * bug and the wrong one for playing a game, so it moved behind a flag:
 * "debug_panel" in sdmc:/3ds/nsmbw/ brings it back. log.txt is unchanged
 * either way and still records every line. */
static void panel_port(void)
{
    panel_at(1, 1);
    panel_line("");
    panel_line("");
    panel_line("      New Super Mario Bros. Wii");
    panel_line("");
    panel_line("           for Nintendo 3DS");
    panel_line("   by cadster/bowsercaddy and spa");
    panel_line("  -----------------------------------");
    panel_line("");
    panel_line("    Circle Pad / Pad      Move");
    panel_line("");
    panel_line("    A  /  B               Jump");
    panel_line("    X  /  Y               Run");
    panel_line("    L  /  R               Spin");
    panel_line("");
    panel_line("    X  (on the map)       View Map");
    panel_line("    START                 Pause / Menu");
    panel_line("    SELECT                Select World");
    panel_line("    SELECT (hold)         Menu");
    panel_line("    START + SELECT        Quit");
    panel_line("");
    panel_line("  -----------------------------------");
    panel_line("");
    int dsp_audio_off(void);
    if (g_old3ds && dsp_audio_off())
        panel_line("    Sound off: add enable_audio");
    else if (!plat_audio_init())
        panel_line("  No sound: run the DSP1 app once");
    else
        panel_line(dsp_audio_off() ? "    Sound is off (no_audio)." : "");
    if (g_net == NET_HOST || g_net == NET_JOIN) {
        panel_line(g_net == NET_HOST ? "    You are player 1. On the map:" : "    You are player 2. On the map:");
        panel_line("    START, Add/Drop Players, then");
        panel_line("    player 2 presses A twice.");
    }
}

/* pictures shown in a second, on the second row: one short line a second */
static void panel_fps(void)
{
    static uint64_t since;
    static uint32_t shown;
    uint64_t now = plat_time_us();
    shown += !g_gfx_skip_frame;
    if (!since)
        since = now;
    if (now - since < 1000000)
        return;
    panel_at(2, 1);
    panel_line("               %5.1f fps", (double)shown * 1e6 / (double)(now - since));
    since = now;
    shown = 0;
}

void plat_memory(uint32_t *heap, uint32_t *linear, uint32_t *title)
{
    struct mallinfo mi = mallinfo();
    *heap = (uint32_t)mi.fordblks;
    *linear = linearSpaceFree();
    *title = (uint32_t)osGetMemRegionFree(MEMREGION_APPLICATION);
}

/* ---- the lower screen's pictures (hud_art.c)
 *
 * On a thread of their own: the scenery of a new place takes a good part of a
 * second to read and put together. On a New 3DS it has the graphics thread's
 * core when that one waits. On an Old one it cannot: a title gets a single
 * thread on core 1, and that is the graphics thread (Azahar lets it have more,
 * a console does not). So there it shares core 0 with the game. */
static int s_hud_shares;
static LightLock s_hud_lock;              /* held for good once the screens are closed */

/* Onto the screen, which has the same order of pixels. `light`: 0 - 256. It has
 * two pictures, one shown while the other is drawn: what was drawn on the one
 * is still missing on the other, the next time. */
static void show(const HudRect *r, int n, int light)
{
    static HudRect late[16];
    static int late_n;
    LightLock_Lock(&s_hud_lock);
    uint16_t *fb = (uint16_t *)gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
    const uint16_t *from = hud_art_pixels();
    for (int i = r[0].w == HUD_W ? late_n : 0; i < late_n + n; i++) {
        HudRect q = i < late_n ? late[i] : r[i - late_n];
        for (int x = q.x; x < q.x + q.w; x++) {
            size_t at = (size_t)(x * HUD_H + HUD_H - q.y - q.h), len = (size_t)q.h;
            if (light >= 256) {
                memcpy(fb + at, from + at, len * 2);
            } else if (light <= 0) {
                memset(fb + at, 0, len * 2);
            } else {                      /* two at a time: whole columns begin at even ones */
                const uint32_t *a = (const uint32_t *)(from + (at & ~1u));
                uint32_t *b = (uint32_t *)(fb + (at & ~1u)), l = (uint32_t)light;
                for (size_t k = (len + (at & 1) + 1) / 2; k--; a++, b++)
                    *b = ((*a >> 11 & 0x001F001Fu) * l << 3 & 0xF800F800u) | ((*a >> 5 & 0x003F003Fu) * l >> 3 & 0x07E007E0u) |
                         ((*a & 0x001F001Fu) * l >> 8 & 0x001F001Fu);
            }
        }
    }
    int x0 = HUD_W, x1 = 0;
    for (int i = 0; i < late_n + n; i++) {
        const HudRect *q = i < late_n ? &late[i] : &r[i - late_n];
        x0 = q->x < x0 ? q->x : x0;
        x1 = q->x + q->w > x1 ? q->x + q->w : x1;
    }
    svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)(fb + x0 * HUD_H), (u32)(x1 - x0) * HUD_H * 2);
    memcpy(late, r, sizeof *r * (size_t)n);
    late_n = n;
    gfxScreenSwapBuffers(GFX_BOTTOM, false);
    LightLock_Unlock(&s_hud_lock);
}

static void hud_thread(void *arg)
{
    static const HudRect all = {0, 0, HUD_W, HUD_H};
    static MenuScreen m;
    /* from dark to light at least; a smaller step of the light is not to be seen, and costs a whole screen */
    enum { FULL = 256, FADE_US = 350000, SOFT_US = 100000, STEP = 7 };
    (void)arg;
    s32 prio = 0x3F;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    uint64_t t0 = plat_time_us();
    int ok = hud_art_load(), menu = 0, fresh = 1, shown = -1;
    float lit = 0;
    rt_log("lower screen: %s, ready in %lu ms", ok ? "pictures" : "text", (unsigned long)(plat_time_us() - t0) / 1000);
    int dsp_audio_off(void);
    const char *note = g_old3ds && dsp_audio_off() ? "Sound off: add enable_audio" : !plat_audio_init() ? "No sound: run the DSP1 app once"
                     : dsp_audio_off() ? "Sound is off (no_audio)" : NULL;
    if (ok)
        gfxSetDoubleBuffering(GFX_BOTTOM, true);
    hud_ready(ok);
    /* a picture shown takes the place of the other at the next retrace: until
     * then the other must not be drawn on */
    int moving = 0;
    for (t0 = plat_time_us(); ok; svcSleepThread(moving ? 28000000 : s_hud_shares ? 45000000 : 17500000)) {
        HudView v;
        HudRect r[16];
        uint64_t now = plat_time_us();
        float us = now - t0 > 100000 ? 100000.0f : (float)(now - t0);
        t0 = now;
        hud_view(&v);
        v.note = note;
        if (g_menu_open) {
            if ((menu_draw(&m) || !menu) && hud_art_menu(&m, !menu))
                show(&all, 1, FULL);
            menu = 1;
            continue;
        }
        /* Another place: this one goes dark first, if the game has not done
         * that already. And the light follows the game's, which moves a few
         * steps at a time, smoothly. */
        int other = !fresh && hud_art_other(&v);
        float to = other ? 0 : (float)(v.light * (FULL / 32)), by = (to - lit) * us / SOFT_US, most = FULL * us / FADE_US;
        by = by > most ? most : by < -most ? -most : by;
        lit = to - lit < STEP && lit - to < STEP ? to : lit + by;
        int n = 0, light = (int)lit;
        moving = lit != to;
        /* What is seen to change must do so at an even pace, and a new place
         * be there when the game is: both before the graphics thread, that is
         * busy just then. The rest of the time this is only for its pauses,
         * but the game's thread has hardly any: a small change goes before it. */
        svcSetThreadPriority(CUR_THREAD_HANDLE, moving || other || !v.light || s_hud_shares ? s_base_prio : prio);
        if (!other || !light) {
            uint64_t t = plat_time_us();
            n = hud_art_draw(&v, fresh || menu, r, 16);
            fresh = 0;
            if (other) {
                rt_log("lower screen: scenery %d in %lu ms", v.scene, (unsigned long)(plat_time_us() - t) / 1000);
                t0 = plat_time_us();
            }
        }
        if (moving && !n && !menu && light - shown < STEP && shown - light < STEP)
            continue;
        if (light != shown || menu)
            show(&all, 1, light);
        else if (n && light)
            show(r, n, light);
        shown = light;
        menu = 0;
    }
}

void plat_hud_start(void)
{
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    s_hud_shares = !is_new3ds();
    if (rt_debug_flag("debug_panel")) {
        hud_ready(0);
    } else if (prio >= 0x3F || !create_thread(hud_thread, NULL, 32 * 1024, prio + 1, s_hud_shares ? -2 : 2)) {
        rt_log("lower screen: no thread (priority %ld), text only", (long)prio + 1);
        hud_ready(0);
    }
}

/* The menu, in place of the panel. Only the lines that changed are printed, in
 * runs of one colour. */
static void panel_menu(int fresh)
{
    static MenuScreen now, was;
    static const char *const color[] = {
        [MC_TEXT] = "\x1b[0m", [MC_TITLE] = "\x1b[0;33;1m", [MC_BUTTON] = "\x1b[0;37;44m",
        [MC_ON] = "\x1b[0;30;42m", [MC_FOCUS] = "\x1b[0;30;43m", [MC_NOTE] = "\x1b[0;36m",
    };
    if (!menu_draw(&now) && !fresh)
        return;
    for (int r = 0; r < 30; r++) {
        if (!fresh && !memcmp(now.ch[r], was.ch[r], 40) && !memcmp(now.color[r], was.color[r], 40))
            continue;
        panel_at(r + 1, 1);
        /* the last cell of the last line would scroll the screen */
        for (int c = 0, e, end = r == 29 ? 39 : 40; c < end; c = e) {
            for (e = c; e < end && now.color[r][e] == now.color[r][c]; e++) {}
            printf("%s%.*s", color[now.color[r][c]], e - c, &now.ch[r][c]);
        }
    }
    printf("\x1b[0m");
    fflush(stdout);
    was = now;
}

void plat_status(uint32_t prims)
{
    static int menu;
    HudView v;
    if (hud_view(&v))                     /* pictures, or not known yet */
        return;
    if (g_menu_open) {
        panel_menu(!menu);
        menu = 1;
        return;
    }
    int closed = menu;
    menu = 0;
    if (closed)
        printf("\x1b[2J");
    static int debug = -1;
    if (debug < 0)
        debug = rt_debug_flag("debug_panel");
    if (!debug) {
        static int drawn;
        if (!drawn || closed) {
            drawn = 1;
            panel_port();
        }
        panel_fps();
        return;
    }
    static uint64_t next_us, prev_us;
    static uint32_t frames, pictures;
    static float fps, pps, frame_ms;
    uint64_t now = plat_time_us();
    frames++;
    pictures += !g_gfx_skip_frame;
    if (prev_us && now > prev_us) {
        float ms = (float)(now - prev_us) / 1000.0f;
        frame_ms = frame_ms ? frame_ms * 0.9f + ms * 0.1f : ms;   /* smoothed */
    }
    prev_us = now;
    if (now < next_us)
        return;
    if (next_us) {
        uint64_t span = now - (next_us - 500000);
        if (span)
            fps = (float)frames * 1e6f / (float)span, pps = (float)pictures * 1e6f / (float)span;
    }
    next_us = now + 500000;
    frames = pictures = 0;

    struct mallinfo mi = mallinfo();
    panel_at(1, 1);
    panel_line("New Super Mario Bros. Wii");
    panel_line("3DS, built " __DATE__ " " __TIME__);
    panel_line("");
    panel_line("   %6.1f fps     %6.1f ms/frame", (double)fps, (double)frame_ms);
    panel_line("   %6.1f pictures a second", (double)pps);
    panel_line("   %6lu primitives last frame", (unsigned long)prims);
    panel_line("");
    panel_line("   heap   %5lu / %5lu KiB",
               (unsigned long)(mi.uordblks >> 10), (unsigned long)(mi.arena >> 10));
    panel_line("   linear %5lu KiB free",
               (unsigned long)(linearSpaceFree() >> 10));
    panel_line("   VRAM   %5lu KiB free",
               (unsigned long)(vramSpaceFree() >> 10));
    panel_line("");
    panel_line("sdmc:/3ds/nsmbw/ flags:");
    panel_line("  no_audio  fps_limit  no_skip_intro");
    panel_line("  autoplay      vtx_stats");
    panel_line("---------------------------------------");
    for (unsigned i = 0; i < LOGRING; i++) {
        unsigned k = (s_ring_head + i) % LOGRING;
        panel_line("%s", s_ring_head > i ? s_ring[k] : "");
    }
}

const char *plat_data_dir(void) { return "sdmc:/3ds/nsmbw/"; }

/* the "full" CIA carries the disc image and REL image in its RomFS; the
 * plain one reads them from the SD card */
static int s_romfs;

const char *plat_asset_dir(void)
{
    if (s_romfs) {
        FILE *f = fopen("romfs:/game.iso", "rb");
        if (f) {
            fclose(f);
            return "romfs:/";
        }
    }
    return plat_data_dir();
}

int plat_mkdir(const char *path) { return mkdir(path, 0777); }

/* save data on the SD card, next to the game files: it survives reinstalling
 * the CIA and is easy to back up */
const char *plat_save_dir(void)
{
    /* the second player's console plays from the first one's save (net.c) */
    return g_net == NET_JOIN ? "sdmc:/3ds/nsmbw/net_save" : "sdmc:/3ds/nsmbw/save";
}

/* Ends the title from here. Returning through exit() would free the heap while
 * the other threads still run on it, and would tell the system too late that
 * the title has closed: on a console both can take the HOME Menu down. */
extern void (*__system_retAddr)(void);
void gx_sync(void);
void gfx_idle(void);                     /* gfx_c3d.c */
static void quit_app(void)
{
    rt_log("quit requested");
    net_shutdown();
    gx_sync();
    gfx_idle();
    gspWaitForVBlank();
    LightLock_Lock(&s_hud_lock);
    gfxExit();
    void (*before)(void) = __system_retAddr;
    aptExit();
    if (__system_retAddr && __system_retAddr != before)
        __system_retAddr();            /* APT_CloseApplication */
    svcExitProcess();
}

static int s_minus;                       /* reads of the pad SELECT still counts for */
static u32 s_keys_off;
static int s_audio_ok = -1;               /* plat_audio_init() */

int plat_frame(void)
{
    /* HOME takes the GPU away until the player comes back: the graphics thread
     * has to be done with it before aptMainLoop hands it over */
    if (aptShouldJumpToHome())
        gx_sync();
    if (!aptMainLoop())
        quit_app();
    hidScanInput();
    if ((hidKeysHeld() & (KEY_START | KEY_SELECT)) == (KEY_START | KEY_SELECT))
        quit_app();
    static const struct { u32 key, menu; } map[] = {
        {KEY_DUP | KEY_CPAD_UP, MENU_UP}, {KEY_DDOWN | KEY_CPAD_DOWN, MENU_DOWN},
        {KEY_DLEFT | KEY_CPAD_LEFT, MENU_LEFT}, {KEY_DRIGHT | KEY_CPAD_RIGHT, MENU_RIGHT},
        {KEY_A, MENU_OK}, {KEY_B, MENU_BACK}, {KEY_L, MENU_PREV}, {KEY_R, MENU_NEXT}, {KEY_SELECT, MENU_SELECT},
    };
    uint32_t down = 0, held = 0;
    for (unsigned i = 0; i < sizeof map / sizeof map[0]; i++) {
        down |= hidKeysDown() & map[i].key ? map[i].menu : 0;
        held |= hidKeysHeld() & map[i].key ? map[i].menu : 0;
    }
    touchPosition t;
    hidTouchRead(&t);
    int touched = (hidKeysHeld() & KEY_TOUCH) != 0;
    if (menu_input(down, held, touched ? t.px : -1, touched ? t.py : -1))
        s_minus = 3;
    /* the keys that closed the menu are not the game's until released */
    if (g_menu_open)
        s_keys_off = ~0u;
    else
        s_keys_off &= hidKeysHeld();
    static int volume = 100;
    if (volume != g_opt_volume && s_audio_ok > 0) {
        volume = g_opt_volume;
        ndspSetMasterVol((float)volume / 100.0f);
    }
    /* mono: the sound chip adds up the two sides, nothing of a song is lost */
    if (s_audio_ok > 0 && (ndspGetOutputMode() == NDSP_OUTPUT_MONO) == g_opt_stereo) {
        ndspSetOutputMode(g_opt_stereo ? NDSP_OUTPUT_STEREO : NDSP_OUTPUT_MONO);
        rt_log("audio: %s", g_opt_stereo ? "stereo" : "mono");
    }
    return 1;
}

/* How far the console is turned like a steering wheel, for PAD_TILT. x points
 * to the left and reads the pull of the ground, so it is more than 0 with the
 * console turned to the left; the sine is the same however far back it is held. Followed as the Wii's library does:
 * the less a reading is one g, the less it counts. */
static int console_tilt(void)
{
    static int on;
    static float sine;
    if (!on) {
        on = R_SUCCEEDED(HIDUSER_EnableAccelerometer()) ? 1 : -1;
        rt_log("accelerometer: %s", on > 0 ? "on" : "not there");
    }
    accelVector v;
    if (on < 0 || g_menu_open)
        return (int)(sine * 16384.0f);
    hidAccelRead(&v);
    float x = v.x / 512.0f, y = v.y / 512.0f, z = v.z / 512.0f, len = sqrtf(x * x + y * y + z * z);
    if (len > 0.1f && len < 2.0f) {
        float w = len > 1.0f ? 2.0f - len : len;
        sine += (-x / len - sine) * w * w * 0.25f;
    }
    return (int)(sine * 16384.0f);
}

uint32_t plat_input(void)
{
    u32 k = g_menu_open ? 0 : hidKeysHeld() & ~s_keys_off;
    uint32_t b = 0;
    if (k & (KEY_DUP | KEY_CPAD_UP)) b |= PAD_UP;
    if (k & (KEY_DDOWN | KEY_CPAD_DOWN)) b |= PAD_DOWN;
    if (k & (KEY_DLEFT | KEY_CPAD_LEFT)) b |= PAD_LEFT;
    if (k & (KEY_DRIGHT | KEY_CPAD_RIGHT)) b |= PAD_RIGHT;
    if (k & (KEY_B | KEY_A)) b |= PAD_JUMP;
    if (k & KEY_Y) b |= PAD_RUN;
    if (k & KEY_X) b |= hud_on_map() ? PAD_A : PAD_RUN;   /* "View Map", as the map says */
    if (k & (KEY_L | KEY_R)) b |= PAD_SHAKE;
    if (k & KEY_START) b |= PAD_PLUS;
    if (s_minus && !g_menu_open) {       /* on release: held, it opens the menu */
        s_minus--;
        b |= PAD_MINUS;
    }
    return b | PAD_TILT(console_tilt());
}

/* ---- audio: ndsp channel 0, 32 kHz stereo PCM16 (needs sdmc:/3ds/dspfirm.cdc)
 *
 * The game mixes 3 ms at a time, in bursts between its other work, so the
 * queue starts playing only once some 60 ms are in it; when it runs dry it
 * fills up to that again, one gap instead of a crackle. */
#define AUDIO_BLOCK 512
#define AUDIO_NBUF 12
#define AUDIO_PRIME 4                 /* blocks queued before playing */
static ndspWaveBuf s_wbuf[AUDIO_NBUF];
static int16_t *s_pcm;
static int s_fill_buf, s_fill_pos, s_held;
static uint32_t s_aud_blocks, s_aud_dry, s_aud_full;
static int s_aud_peak;

int plat_audio_init(void)
{
    if (s_audio_ok >= 0)
        return s_audio_ok;
    s_audio_ok = 0;
    Result r = ndspInit();
    if (R_FAILED(r)) {
        rt_log("audio: ndspInit failed (%08lX): is sdmc:/3ds/dspfirm.cdc there?", (unsigned long)r);
        return 0;
    }
    ndspSetOutputMode(g_opt_stereo ? NDSP_OUTPUT_STEREO : NDSP_OUTPUT_MONO);
    ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
    ndspChnSetRate(0, 32000.0f);
    ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
    s_pcm = linearAlloc(AUDIO_NBUF * AUDIO_BLOCK * 4);
    if (!s_pcm)
        return 0;
    memset(s_wbuf, 0, sizeof s_wbuf);
    for (int i = 0; i < AUDIO_NBUF; i++) {
        s_wbuf[i].data_vaddr = &s_pcm[i * AUDIO_BLOCK * 2];
        s_wbuf[i].nsamples = AUDIO_BLOCK;
        s_wbuf[i].status = NDSP_WBUF_DONE;
    }
    rt_log("audio: on, %s", g_opt_stereo ? "stereo" : "mono");
    return s_audio_ok = 1;
}

static int audio_blocks_queued(void)
{
    int n = 0;
    for (int i = 0; i < AUDIO_NBUF; i++)
        n += s_wbuf[i].status == NDSP_WBUF_QUEUED || s_wbuf[i].status == NDSP_WBUF_PLAYING;
    return n;
}

int plat_audio_queued(void)
{
    return s_audio_ok > 0 ? (audio_blocks_queued() + s_held) * AUDIO_BLOCK + s_fill_pos : 0;
}

static void audio_block_done(void)
{
    static FILE *dump;
    static int dumping = -1;
    if (dumping < 0) {                 /* "audio_dump": the first two minutes, raw */
        dumping = rt_debug_flag("audio_dump");
        if (dumping)
            dump = fopen("sdmc:/3ds/nsmbw/audio.raw", "wb");
    }
    if (dump) {
        fwrite(s_wbuf[s_fill_buf].data_vaddr, AUDIO_BLOCK, 4, dump);
        if (s_aud_blocks > 120 * 32000 / AUDIO_BLOCK) {
            fclose(dump);
            dump = NULL;
        }
    }
    DSP_FlushDataCache(s_wbuf[s_fill_buf].data_vaddr, AUDIO_BLOCK * 4);
    s_held++;
    s_fill_pos = 0;
    s_fill_buf = (s_fill_buf + 1) % AUDIO_NBUF;
    int dry = audio_blocks_queued() == 0;
    if (!dry || s_held >= AUDIO_PRIME) {
        if (dry)
            s_aud_dry++;
        for (; s_held; s_held--)
            ndspChnWaveBufAdd(0, &s_wbuf[(s_fill_buf + AUDIO_NBUF - s_held) % AUDIO_NBUF]);
    }
    if (++s_aud_blocks % 640 == 0) {
        rt_log("[audio] 640 blocks: ran dry %lu times, %lu samples without room, peak %d",
               (unsigned long)s_aud_dry, (unsigned long)s_aud_full, s_aud_peak);
        s_aud_dry = s_aud_full = 0;
        s_aud_peak = 0;
    }
}

/* n big-endian (left, right) pairs */
void plat_audio_submit(const uint8_t *be, uint32_t n)
{
    if (!plat_audio_init())
        return;
    for (uint32_t i = 0; i < n; i++) {
        ndspWaveBuf *w = &s_wbuf[s_fill_buf];
        if (s_fill_pos == 0 && ((w->status != NDSP_WBUF_DONE && w->status != NDSP_WBUF_FREE) || s_held >= AUDIO_NBUF)) {
            s_aud_full += n - i;
            return;
        }
        int16_t *d = &s_pcm[(s_fill_buf * AUDIO_BLOCK + s_fill_pos) * 2];
        d[0] = (int16_t)(be[i * 4] << 8 | be[i * 4 + 1]);
        d[1] = (int16_t)(be[i * 4 + 2] << 8 | be[i * 4 + 3]);
        int a = d[0] < 0 ? -d[0] : d[0];
        if (a > s_aud_peak)
            s_aud_peak = a;
        if (++s_fill_pos == AUDIO_BLOCK)
            audio_block_done();
    }
}

void plat_show_frame(const uint8_t *rgba, int w, int h) { (void)rgba; (void)w; (void)h; }

void rt_main(void);

/* From the first moment; present in gfx_c3d.c goes on with it until the title
 * screen loads. */
static void show_splash(void)
{
    for (int n = 0; n < 2; n++) {
        u8 *fb = gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL);   /* BGR8, columns from the bottom up */
        for (int x = 0; x < 400; x++)
            for (int y = 0; y < 240; y++)
                memset(fb + (x * 240 + 239 - y) * 3, port_splash(x, y), 3);
        gfxFlushBuffers();
        gfxSwapBuffers();
        gspWaitForVBlank();
    }
}

int main(void)
{
    osSetSpeedupEnable(true);
    catch_crashes();
    init_priorities();
    LightLock_Init(&s_hud_lock);
    /* Created before the main thread drops into the guest tier, and at the
     * service priority: a watchdog the guest can starve never reports the
     * hang it exists to report. */
    if (!threadCreate(watchdog, NULL, 16 * 1024, s_base_prio, -2, true))
        rt_log("cannot create the watchdog thread: hangs will go unreported");
    if (rt_debug_flag("gx_profile")) {
        Thread th = threadCreate(profiler, NULL, 32 * 1024, s_base_prio, -2, true);
        rt_log("[guest] sampling profiler thread: %s", th ? "started" : "FAILED");
    }
    if (rt_debug_flag("stack_prof"))
        threadCreate(stack_profiler, NULL, 16 * 1024, s_base_prio, -2, true);
    svcSetThreadPriority(CUR_THREAD_HANDLE, s_guest_prio);
    rt_log("threads: services at priority %ld, guest at %ld", (long)s_base_prio, (long)s_guest_prio);
    gfxInitDefault();
    show_splash();
    consoleInit(GFX_BOTTOM, NULL);
    s_romfs = R_SUCCEEDED(romfsInit());
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/nsmbw", 0777);
    rt_main();
    gfxExit();
    return 0;
}
#endif
