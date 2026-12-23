/* Guest RAM backed on demand; see guest_ram.h. */
#include <stdlib.h>
#include <string.h>
#include "runtime.h"
#include "guest_ram.h"

#ifdef RT_LAZY_RAM
#ifdef __3DS__
#include <3ds.h>
#else
#include <windows.h>
#endif

#define PG 4096u
#define M1 0x01800000u
#define M2 0x03830000u                 /* up to the end of the REL image */
#define SLACK 0x9000u                  /* as in memory.c: stray displacements */
#define SPAN (M1 + M2 + 4 * SLACK)
#define NPG (SPAN / PG)

enum { NONE, LIVE, IDLE };
static uint8_t s_state[NPG];
static uint8_t *s_base;
static uint32_t s_live, s_idle, s_peak, s_failed;
static int s_all;                      /* everything committed for good */

/* The host address range is contiguous per bank, so everything that turns a
 * guest pointer into a host pointer and walks it keeps working. */
#define OFF1 SLACK
#define OFF2 (M1 + 3 * SLACK)

static int host_commit(uint32_t p, uint32_t n)
{
#ifdef __3DS__
    u32 out;
    return R_FAILED(svcControlMemory(&out, (u32)s_base + p * PG, 0, n * PG, MEMOP_ALLOC, MEMPERM_READWRITE));
#else
    static int limit = -1;             /* PROBE: emulate the console's budget */
    if (limit < 0)
        limit = getenv("NSMBW_RAM_LIMIT") ? atoi(getenv("NSMBW_RAM_LIMIT")) * 256 : 1 << 30;
    if ((int)(s_live + s_idle + n) > limit)
        return 1;
    return !VirtualAlloc(s_base + p * PG, n * PG, MEM_COMMIT, PAGE_READWRITE);
#endif
}

static void host_release(uint32_t p, uint32_t n)
{
#ifdef __3DS__
    u32 out;
    svcControlMemory(&out, (u32)s_base + p * PG, 0, n * PG, MEMOP_FREE, 0);
#else
    VirtualFree(s_base + p * PG, n * PG, MEM_DECOMMIT);
#endif
}

/* give every idle page back to the system */
void gx_sync(void);
static uint32_t reclaim(void)
{
    uint32_t got = 0;
    gx_sync();                         /* queued draws may still read freed blocks */
    for (uint32_t p = 0; p < NPG;) {
        uint32_t n = 0;
        while (p + n < NPG && s_state[p + n] == IDLE)
            s_state[p + n++] = NONE;
        if (n)
            host_release(p, n);
        got += n;
        p += n + 1;
    }
    s_idle -= got;
    return got;
}

static int commit_pages(uint32_t p, uint32_t end)
{
    int rc = 0;
    while (p < end) {
        if (s_state[p] == LIVE) { p++; continue; }
        if (s_state[p] == IDLE) { s_state[p++] = LIVE; s_idle--; s_live++; continue; }
        uint32_t n = 1;
        while (p + n < end && s_state[p + n] == NONE)
            n++;
        if (host_commit(p, n)) {
            uint32_t got = reclaim();
            if (!got || host_commit(p, n)) {
                if (!s_failed++)
                    rt_log("[ram] OUT OF MEMORY: %lu KiB wanted, %lu KiB in use", (unsigned long)n * 4,
                           (unsigned long)s_live * 4);
#ifdef __3DS__
                gram_log();
                rt_fatal("not enough memory for this scene");
#endif
                rc = -1;
                p += n;
                continue;
            }
        }
        memset(s_state + p, LIVE, n);
        s_live += n;
        p += n;
    }
    if (s_live > s_peak)
        s_peak = s_live;
    return rc;
}

/* guest address (any view) -> byte offset in the span, or 0 if not RAM */
static uint32_t span_off(uint32_t a)
{
    uint32_t phys = a & 0x3FFFFFFFu;
    if (phys < M1)
        return OFF1 + phys;
    if (phys >= 0x10000000u && phys < 0x10000000u + M2)
        return OFF2 + (phys - 0x10000000u);
    return 0;
}

int gram_commit(uint32_t guest, uint32_t len)
{
    uint32_t o = span_off(guest);
    if (!o || !len)
        return 0;
    if (len > SPAN - o)
        len = SPAN - o;
    return commit_pages(o / PG, (o + len + PG - 1) / PG);
}

void gram_idle(uint32_t guest, uint32_t len)
{
    uint32_t o = span_off(guest);
    if (s_all || !o || len < PG || len > SPAN - o)
        return;
    uint32_t p = (o + PG - 1) / PG, end = (o + len) / PG;
    for (; p < end; p++)
        if (s_state[p] == LIVE) { s_state[p] = IDLE; s_live--; s_idle++; }
}

/* idle pages inside the range go back to the system now */
void gram_drop(uint32_t guest, uint32_t len)
{
    uint32_t o = span_off(guest);
    if (s_all || !o || len > SPAN - o)
        return;
    for (uint32_t p = (o + PG - 1) / PG, end = (o + len) / PG; p < end; p++)
        if (s_state[p] == IDLE) { s_state[p] = NONE; s_idle--; host_release(p, 1); }
}

int gram_backed(uint32_t guest)
{
    uint32_t o = span_off(guest);
    return !o || s_state[o / PG] != NONE;
}

void gram_zero(uint32_t guest, uint32_t len)
{
    while (len) {
        uint32_t n = PG - (guest & (PG - 1));
        if (n > len)
            n = len;
        if (gram_backed(guest))
            memset(host_ptr(guest), 0, n);
        guest += n;
        len -= n;
    }
}

void gram_log(void)
{
    rt_log("[ram] guest RAM: %lu KiB in use, %lu KiB idle, peak %lu KiB, %lu failures", (unsigned long)s_live * 4,
           (unsigned long)s_idle * 4, (unsigned long)s_peak * 4, (unsigned long)s_failed);
#ifdef __3DS__
    uint32_t runs = 0;                 /* each costs the kernel a memory block record */
    for (uint32_t p = 1; p < NPG; p++)
        runs += s_state[p] != NONE && s_state[p - 1] == NONE;
    rt_log("[ram] %lu KiB of the title's memory still free, guest RAM in %lu pieces",
           (unsigned long)(osGetMemRegionFree(MEMREGION_APPLICATION) >> 10), (unsigned long)runs);
#endif
}

#ifndef __3DS__
/* PC test build: a touch of memory nobody committed is a missing hook. Report
 * it with the guest call chain, back the page, carry on. */
static LONG WINAPI on_fault(EXCEPTION_POINTERS *e)
{
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION)
        return EXCEPTION_CONTINUE_SEARCH;
    uint8_t *a = (uint8_t *)e->ExceptionRecord->ExceptionInformation[1];
    if (a < s_base || a >= s_base + SPAN)
        return EXCEPTION_CONTINUE_SEARCH;
    uint32_t o = (uint32_t)(a - s_base), p = o / PG;
    static int n;
    if (n++ < 60) {
        extern void plat_dump_stack(void);
        rt_log("[ram] MISSED %s at guest %08lX", e->ExceptionRecord->ExceptionInformation[0] ? "write" : "read",
               (unsigned long)(o >= OFF2 ? 0x90000000u + (o - OFF2) : 0x80000000u + (o - OFF1)));
        if (n < 12)
            plat_dump_stack();
    }
    VirtualAlloc(s_base + p * PG, PG, MEM_COMMIT, PAGE_READWRITE);
    if (s_state[p] == NONE) { s_state[p] = LIVE; s_live++; }
    return EXCEPTION_CONTINUE_EXECUTION;
}
#endif

int gram_init(uint8_t **mem1, uint8_t **mem2)
{
#ifdef __3DS__
    /* the top of the 96 MiB the heap address range holds; libctru's own heap
     * is at the bottom (__ctru_heap_size) */
    s_base = (uint8_t *)(0x0E000000u - NPG * PG);
    _Static_assert(0x0E000000u - NPG * PG + OFF1 == RT_MEM1_HOST, "RT_MEM1_HOST in ppc_context.h");
#else
    s_base = VirtualAlloc(NULL, SPAN, MEM_RESERVE, PAGE_READWRITE);
    AddVectoredExceptionHandler(1, on_fault);
#endif
    if (!s_base)
        return -1;
    *mem1 = s_base + OFF1;
    *mem2 = s_base + OFF2;
#ifdef __3DS__
    rt_log("memory mode: %s 3DS", g_old3ds ? "Old" : "New");
    if (!g_old3ds) {
        s_all = 1;
        return commit_pages(0, NPG);
    }
#endif
    /* the slack around both banks catches stray displacements */
    int rc = commit_pages(0, OFF1 / PG);
    rc |= commit_pages((OFF1 + M1) / PG, OFF2 / PG);
    rc |= commit_pages((OFF2 + M2) / PG, NPG);
    /* MEM1 outside the game's root heap, whose interior is released when the
     * heap is created; the start of MEM2; the runtime's own area and the RELs.
     * mem_init() points the pages that hold only PowerPC code elsewhere. */
    rc |= gram_commit(0x80000000u, 0x10000u);
    rc |= gram_commit(0x802D0000u, 0x806E1000u - 0x802D0000u);
    rc |= gram_commit(0x81792000u, 0x81800000u - 0x81792000u);
    rc |= gram_commit(0x90000000u, 0x1000u);
    rc |= gram_commit(RT_SCRATCH_BASE, 0x30000u);
    rc |= gram_commit(0x935C0000u, 0x80000u);
    rc |= gram_commit(0x93760000u, 0x60000u);
    rc |= gram_commit(0x93800000u, 0x30000u);
    return rc;
}
#endif

/* ---------------------------------------------------------------- hooks
 * "wrap:" entries of config/hle.txt. Each gets the recompiled original. In
 * builds without RT_LAZY_RAM they only call it. */
typedef void (*orig_t)(PPCContext *c);

#ifndef RT_LAZY_RAM
#define PLAIN(name) void name(PPCContext *c, orig_t orig) { orig(c); }
PLAIN(ram_ChildHeap) PLAIN(ram_ExpAllocUsed) PLAIN(ram_ExpRecycle) PLAIN(ram_ExpResize) PLAIN(ram_ExpCreate)
PLAIN(ram_FrmCreate) PLAIN(ram_FrmAlloc) PLAIN(ram_FrmRecord) PLAIN(ram_FrmFree) PLAIN(ram_FrmResize)
PLAIN(ram_memset) PLAIN(ram_NoTouch)
#else

int dsp_audio_off(void);                   /* dsp.c */

/* a block that will hold a child heap: back its header only, the child's own
 * allocations back the rest */
static int s_child;
#define CHILD_HEAD 0x200u

/* allocations the CPU never writes: see ram_NoTouch */
static int s_notouch;

int samples_block(uint32_t size);          /* sound_3ds.c */

static uint32_t block_len(uint32_t len)
{
    if ((s_notouch && len >= 0x4000u) || samples_block(len))
        return 0x20u;
    if (!s_child)
        return len;
    s_child = 0;
    return len < CHILD_HEAD ? len : CHILD_HEAD;
}

/* Three kinds of block get address space only:
 *  - scene reservations (0x800E5200): the game plugs every free hole of a heap
 *    to keep one contiguous area for later, and never writes the plugs;
 *  - the external framebuffers and the EFB copy buffer: those pixels live on
 *    the host GPU and are never copied back to guest RAM. */
void ram_NoTouch(PPCContext *c, orig_t orig)
{
    s_notouch++;
    orig(c);
    s_notouch--;
}

/* EGG / game "create heap (size, parent)" */
void ram_ChildHeap(PPCContext *c, orig_t orig)
{
    /* dAudio::init asks for 13 MiB of sound data. Muted on an Old 3DS, a small
     * heap will do: the sound archive cannot load its banks, and the player
     * treats every sound as unavailable. r31 is the caller's copy of the size,
     * handed to the sound player right after. */
    if (g_old3ds && dsp_audio_off() && c->lr == 0x80069758u && c->r[31] == 0x00D00000u) {
        c->r[31] = 0x00180000u;
        c->r[3] = 0x00181000u;
    }
    s_child = 1;
    orig(c);
    s_child = 0;
}

/* AllocUsedBlockFromFreeBlock(heap lists, free block, memory, size, dir): it
 * writes the block header in front and a free block header right behind */
void ram_ExpAllocUsed(PPCContext *c, orig_t orig)
{
    uint32_t mem = c->r[5], size = c->r[6];
    gram_commit(mem - 0x10u, 0x10u + block_len(size));
    gram_commit(mem + size, 0x14u);
    orig(c);
}

/* RecycleRegion(heap lists, {start, end}): the region becomes free */
void ram_ExpRecycle(PPCContext *c, orig_t orig)
{
    uint32_t lists = c->r[3], start = ld32(c->r[4]), end = ld32(c->r[4] + 4);
    gram_commit(start, 0x14u);
    orig(c);
    if (!c->r[3])
        return;
    for (uint32_t b = ld32(lists); b && b <= start; b = ld32(b + 12)) {
        uint32_t bend = b + 0x10u + ld32(b + 4);
        if (start >= b && start < bend) {
            /* the header of the next free block is absorbed: its page goes too */
            uint32_t from = start - b > 0x1010u ? start - 0x1000u : b + 0x10u;
            uint32_t to = bend - end > 0x1010u ? end + 0x1010u : bend;
            gram_idle(from, to - from);
            break;
        }
    }
}

/* MEMResizeForMBlockExpHeap(heap, memory, size) */
void ram_ExpResize(PPCContext *c, orig_t orig)
{
    uint32_t mem = c->r[4], size = (c->r[5] + 3u) & ~3u, old = ld32(mem - 12u);
    if (size > old)
        gram_commit(mem + old, size - old + 0x14u);
    orig(c);
}

static void created(uint32_t start, uint32_t size)
{
    if (size > 2 * CHILD_HEAD)
        gram_idle(start + CHILD_HEAD, size - CHILD_HEAD);
}

/* MEMCreateExpHeapEx / MEMCreateFrmHeapEx (start, size, options) */
void ram_ExpCreate(PPCContext *c, orig_t orig)
{
    uint32_t start = c->r[3], size = c->r[4];
    gram_commit(start, size < CHILD_HEAD ? size : CHILD_HEAD);
    orig(c);
    if (c->r[3])
        created(start, size);
}

void ram_FrmCreate(PPCContext *c, orig_t orig) { ram_ExpCreate(c, orig); }

/* frame heap: +60 head (next free), +64 tail (end of free) */
void ram_FrmAlloc(PPCContext *c, orig_t orig)
{
    /* before the original: with the heap's zero-fill option it clears the block */
    uint32_t head = ld32(c->r[3] + 60), tail = ld32(c->r[3] + 64);
    uint32_t size = ((c->r[4] ? c->r[4] : 1u) + 3u) & ~3u;
    int32_t align = (int32_t)c->r[5];
    if (align >= 0) {
        uint32_t at = (head + (uint32_t)align - 1u) & ~((uint32_t)align - 1u);
        if (at + size <= tail)
            gram_commit(head, at - head + block_len(size));
    } else if (tail - head >= size) {
        uint32_t at = (tail - size) & ~((uint32_t)-align - 1u);
        if (at >= head)
            gram_commit(at, block_len(tail - at));
    }
    s_child = 0;
    orig(c);
}

/* MEMRecordStateForFrmHeap stores its record at the head */
void ram_FrmRecord(PPCContext *c, orig_t orig)
{
    gram_commit(ld32(c->r[3] + 60), 0x20u);
    orig(c);
}

/* MEMFreeToFrmHeap / MEMFreeByStateToFrmHeap */
void ram_FrmFree(PPCContext *c, orig_t orig)
{
    uint32_t h = c->r[3];
    orig(c);
    uint32_t head = ld32(h + 60), tail = ld32(h + 64);
    if (tail > head)
        gram_idle(head, tail - head);
}

/* MEMResizeForMBlockFrmHeap(heap, memory, size) */
void ram_FrmResize(PPCContext *c, orig_t orig)
{
    uint32_t h = c->r[3], mem = c->r[4], size = c->r[5] + 4u;
    orig(c);
    if (!c->r[3])
        return;
    gram_commit(mem, size);
    uint32_t head = ld32(h + 60), tail = ld32(h + 64);
    if (tail > head)
        gram_idle(head, tail - head);
}

/* clearing memory that has no pages yet is a no-op: they arrive zeroed */
void ram_memset(PPCContext *c, orig_t orig)
{
    if ((c->r[4] & 0xFFu) == 0 && c->r[5] > CHILD_HEAD)
        gram_zero(c->r[3], c->r[5]);
    else
        orig(c);
}
#endif
