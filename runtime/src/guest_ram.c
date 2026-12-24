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
#define SLACK 0x9000u                  /* as in memory.c: stray displacements */
#define SPAN (GUEST_RAM + 2 * SLACK)
#define NPG (SPAN / PG)

enum { NONE, LIVE, IDLE };
static uint8_t s_state[NPG];
static uint8_t *s_base;
static uint32_t s_live, s_idle, s_peak, s_failed;
static int s_all;                      /* everything committed for good */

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
    return phys < GUEST_RAM ? SLACK + phys : 0;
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
#ifdef RT_CHECK_MAP
    reclaim();                         /* at once: whoever still uses them shows up in on_fault() */
#endif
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
               (unsigned long)(0x80000000u + (o - SLACK)));
        if (n < 12)
            plat_dump_stack();
    }
    VirtualAlloc(s_base + p * PG, PG, MEM_COMMIT, PAGE_READWRITE);
    if (s_state[p] == NONE) { s_state[p] = LIVE; s_live++; }
    return EXCEPTION_CONTINUE_EXECUTION;
}
#endif

int gram_init(uint8_t **mem)
{
#ifdef __3DS__
    /* the heap address range is 96 MiB; libctru's own heap is at the bottom of
     * it (__ctru_heap_size) */
    s_base = (uint8_t *)(RT_MEM1_HOST - SLACK);
    _Static_assert(RT_MEM1_HOST - SLACK + SPAN <= 0x0E000000u, "guest RAM ends above the heap's addresses");
#else
    s_base = VirtualAlloc(NULL, SPAN, MEM_RESERVE, PAGE_READWRITE);
    AddVectoredExceptionHandler(1, on_fault);
#endif
    if (!s_base)
        return -1;
    *mem = s_base + SLACK;
#ifdef __3DS__
    rt_log("memory mode: %s 3DS", g_old3ds ? "Old" : "New");
    if (!g_old3ds) {
        s_all = 1;
        return commit_pages(0, NPG);
    }
#endif
    /* the slack at both ends catches stray displacements */
    int rc = commit_pages(0, SLACK / PG);
    rc |= commit_pages((SLACK + GUEST_RAM) / PG, NPG);
    /* MEM1 outside the game's root heap, whose interior is released when the
     * heap is created, and without the PowerPC code; the start of MEM2; the
     * runtime's own area, the RELs' data and the locked cache. */
    rc |= gram_commit(0x80000000u, DOL_CODE - 0x80000000u);
    rc |= gram_commit(0x802D0000u, 0x806E1000u - 0x802D0000u);
    rc |= gram_commit(0x81792000u, 0x81800000u - 0x81792000u);
    rc |= gram_commit(MEM2_BASE, 0x1000u);
    rc |= gram_commit(RT_SCRATCH_BASE, RT_HIGH_END - RT_SCRATCH_BASE);
    /* OSInit copies its exception handlers from here, for nobody */
    rc |= gram_commit(0x801AA000u, 0x2000u);
    rc |= gram_commit(0x801B4000u, 0x1000u);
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
#define CHILD_HEAD 0x200u

/* Both this and ram_NoTouch hold for what the calling guest thread allocates,
 * and only that: the loader's thread may run in between, and a file it reads
 * into a block without pages is lost (the game then waited forever on a menu
 * layout that was empty). */
#define MARKS 8
typedef struct { uint32_t thread[MARKS]; } Marks;
static Marks s_child, s_notouch;           /* threads inside ram_ChildHeap, ram_NoTouch */

static uint32_t this_thread(void) { return ld32(0x800000E4u); }

static void mark(Marks *m)
{
    for (int i = 0; i < MARKS; i++)
        if (!m->thread[i]) {
            m->thread[i] = this_thread();
            return;
        }
}

static int marked(const Marks *m)
{
    for (int i = 0; i < MARKS; i++)
        if (m->thread[i] && m->thread[i] == this_thread())
            return 1;
    return 0;
}

static int unmark(Marks *m)
{
    for (int i = 0; i < MARKS; i++)
        if (m->thread[i] && m->thread[i] == this_thread()) {
            m->thread[i] = 0;
            return 1;
        }
    return 0;
}

int samples_block(uint32_t size);          /* sound_3ds.c */

static uint32_t block_len(uint32_t len)
{
    if ((len >= 0x4000u && marked(&s_notouch)) || samples_block(len))
        return 0x20u;
    if (!unmark(&s_child))
        return len;
    return len < CHILD_HEAD ? len : CHILD_HEAD;
}

/* Three kinds of block get address space only:
 *  - scene reservations (0x800E5200): the game plugs every free hole of a heap
 *    to keep one contiguous area for later, and never writes the plugs;
 *  - the external framebuffers and the EFB copy buffer: those pixels live on
 *    the host GPU and are never copied back to guest RAM. */
void ram_NoTouch(PPCContext *c, orig_t orig)
{
    mark(&s_notouch);
    orig(c);
    unmark(&s_notouch);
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
    mark(&s_child);
    orig(c);
    unmark(&s_child);
}

/* A new block: whatever was read from there before (a texture, a model) is not
 * there any more, and what is written now may not be announced. Small ones are
 * left out, they come and go all the time. */
static void renewed(uint32_t mem, uint32_t size)
{
    if (size >= 0x2000u)
        gx_mem_written(mem, size);
}

/* AllocUsedBlockFromFreeBlock(heap lists, free block, memory, size, dir): it
 * writes the block header in front and a free block header right behind */
void ram_ExpAllocUsed(PPCContext *c, orig_t orig)
{
    uint32_t mem = c->r[5], size = c->r[6];
    renewed(mem, size);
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
        if (at + size <= tail) {
            gram_commit(head, at - head + block_len(size));
            renewed(at, size);
        }
    } else if (tail - head >= size) {
        uint32_t at = (tail - size) & ~((uint32_t)-align - 1u);
        if (at >= head) {
            gram_commit(at, block_len(tail - at));
            renewed(at, tail - at);
        }
    }
    unmark(&s_child);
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
