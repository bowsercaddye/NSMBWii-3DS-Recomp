/* 3DS platform layer (libctru). */
#ifdef __3DS__
#include <3ds.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "platform.h"
#include "runtime.h"
#include "guest_ram.h"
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
    __ctru_linear_heap_size = (g_old3ds ? 33 : 80) * 512 * 1024;
    __real___system_allocateHeaps();
}

struct plat_sem { LightSemaphore s; };

plat_sem *plat_sem_create(void)
{
    plat_sem *s = malloc(sizeof *s);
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
}

/* hangs: no presented frame for 30 s writes hang.txt once (graphics stage,
 * guest thread, last guest functions) */
volatile uint32_t g_gfx_stage, g_progress;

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
    for (int rank = 0; rank < 15; rank++) {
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

static void profiler(void *arg)
{
    (void)arg;
#ifdef RT_TRACE_RING
    rt_log("[guest] profiler thread running");
    uint64_t next_report = plat_time_us() + 10000000ull;
    for (;;) {
        svcSleepThread(1000000LL);            /* 1 ms: about 50 samples a frame */
        prof_note(g_trace_ring[(g_trace_pos - 1) & 1023]);
        if (plat_time_us() >= next_report) {
            next_report = plat_time_us() + 10000000ull;
            prof_report();
        }
    }
#endif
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
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    /* same core as the main thread: guest threads never run concurrently */
    Thread t = create_thread(fn, arg, stack_size, prio, -2);
    return t ? 0 : -1;
}

int plat_service_thread_start(void (*fn)(void *), void *arg, uint32_t stack_size)
{
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    Thread t = create_thread(fn, arg, stack_size, prio > 0x19 ? prio - 1 : prio, -2);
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
        if (line[0] != '[' || !strncmp(line, "[gx]", 4) || !strncmp(line, "[debug]", 7))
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
void plat_status(uint32_t prims)
{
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
    panel_line("  mute          no_skip_intro");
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
const char *plat_save_dir(void) { return "sdmc:/3ds/nsmbw/save"; }

/* Ends the title from here. Returning through exit() would free the heap while
 * the other threads still run on it, and would tell the system too late that
 * the title has closed: on a console both can take the HOME Menu down. */
extern void (*__system_retAddr)(void);
void gx_sync(void);
static void quit_app(void)
{
    rt_log("quit requested");
    gx_sync();
    gspWaitForVBlank();
    gfxExit();
    void (*before)(void) = __system_retAddr;
    aptExit();
    if (__system_retAddr && __system_retAddr != before)
        __system_retAddr();            /* APT_CloseApplication */
    svcExitProcess();
}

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
    return 1;
}

uint32_t plat_input(void)
{
    u32 k = hidKeysHeld();
    uint32_t b = 0;
    if (k & (KEY_DUP | KEY_CPAD_UP)) b |= PAD_UP;
    if (k & (KEY_DDOWN | KEY_CPAD_DOWN)) b |= PAD_DOWN;
    if (k & (KEY_DLEFT | KEY_CPAD_LEFT)) b |= PAD_LEFT;
    if (k & (KEY_DRIGHT | KEY_CPAD_RIGHT)) b |= PAD_RIGHT;
    if (k & (KEY_B | KEY_A)) b |= PAD_JUMP;
    if (k & KEY_Y) b |= PAD_RUN;
    if (k & (KEY_X | KEY_L | KEY_R)) b |= PAD_SHAKE;
    if (k & KEY_START) b |= PAD_PLUS;
    if (k & KEY_SELECT) b |= PAD_MINUS;
    return b;
}

/* ---- audio: ndsp channel 0, 32 kHz stereo PCM16 (needs sdmc:/3ds/dspfirm.cdc) */
#define AUDIO_BLOCK 1024
#define AUDIO_NBUF 6
static ndspWaveBuf s_wbuf[AUDIO_NBUF];
static int16_t *s_pcm;
static int s_fill_buf, s_fill_pos, s_audio_ok = -1;

void plat_audio_submit(const uint8_t *be, uint32_t n)
{
    if (s_audio_ok < 0) {
        s_audio_ok = 0;
        if (R_FAILED(ndspInit()))
            return;
        ndspSetOutputMode(NDSP_OUTPUT_STEREO);
        ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
        ndspChnSetRate(0, 32000.0f);
        ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
        s_pcm = linearAlloc(AUDIO_NBUF * AUDIO_BLOCK * 4);
        memset(s_wbuf, 0, sizeof s_wbuf);
        for (int i = 0; i < AUDIO_NBUF; i++) {
            s_wbuf[i].data_vaddr = &s_pcm[i * AUDIO_BLOCK * 2];
            s_wbuf[i].nsamples = AUDIO_BLOCK;
            s_wbuf[i].status = NDSP_WBUF_DONE;
        }
        s_audio_ok = 1;
    }
    if (!s_audio_ok)
        return;
    for (uint32_t i = 0; i < n; i++) {
        ndspWaveBuf *w = &s_wbuf[s_fill_buf];
        if (s_fill_pos == 0 && w->status != NDSP_WBUF_DONE && w->status != NDSP_WBUF_FREE)
            return;
        int16_t *d = &s_pcm[(s_fill_buf * AUDIO_BLOCK + s_fill_pos) * 2];
        d[0] = (int16_t)(be[i * 4] << 8 | be[i * 4 + 1]);
        d[1] = (int16_t)(be[i * 4 + 2] << 8 | be[i * 4 + 3]);
        if (++s_fill_pos == AUDIO_BLOCK) {
            DSP_FlushDataCache(w->data_vaddr, AUDIO_BLOCK * 4);
            ndspChnWaveBufAdd(0, w);
            s_fill_pos = 0;
            s_fill_buf = (s_fill_buf + 1) % AUDIO_NBUF;
        }
    }
}

void plat_show_frame(const uint8_t *rgba, int w, int h) { (void)rgba; (void)w; (void)h; }

void rt_main(void);

int main(void)
{
    osSetSpeedupEnable(true);
    catch_crashes();
    threadCreate(watchdog, NULL, 16 * 1024, 0x18, -2, true);
    if (rt_debug_flag("gx_profile")) {
        Thread th = threadCreate(profiler, NULL, 32 * 1024, 0x18, -2, true);
        rt_log("[guest] sampling profiler thread: %s", th ? "started" : "FAILED");
    }
    gfxInitDefault();
    consoleInit(GFX_BOTTOM, NULL);
    s_romfs = R_SUCCEEDED(romfsInit());
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/nsmbw", 0777);
    rt_main();
    gfxExit();
    return 0;
}
#endif
