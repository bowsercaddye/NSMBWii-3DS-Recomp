/* Guest physical memory (MEM1 24 MiB + MEM2 64 MiB) and the address map. */
#include <stdlib.h>
#include <string.h>
#include "runtime.h"
#include "guest_ram.h"
#ifdef __3DS__
#include <3ds.h>
#endif

uintptr_t g_membias[65536];
uint8_t *g_mem1, *g_mem2;
static uint8_t *s_scratch;     /* 64 KiB (+ slack for accesses straddling the end) */
static uint8_t *s_locked_cache;

#define MEM1_SIZE 0x01800000u
#define MEM2_SIZE 0x04000000u
#ifdef RT_LAZY_RAM
#define MEM2_MAPPED 0x03830000u        /* nothing lives above the REL image */
#else
#define MEM2_MAPPED MEM2_SIZE
#endif

/* Slack at both ends of every allocation.  A D-form access derives its page
 * from the base register alone (see host_ptr_o in ppc_context.h), so a
 * displacement may reach outside the page the base is in -- and for a base near
 * the edge of a region, outside the region.  A displacement is at most 32 KiB
 * either way and the widest access reaches 8 bytes past it, so this much slack
 * keeps every such address inside the allocation.  Guest code never does this;
 * the slack is what stops a wild pointer from corrupting the host heap. */
#define MEM_SLACK 0x9000u

static void set_page(uint32_t page, uint8_t *host)
{
    g_membias[page] = (uintptr_t)host - ((uintptr_t)page << 16);
}

static void map(uint32_t guest, uint8_t *host, uint32_t size)
{
    for (uint32_t off = 0; off < size; off += 0x10000)
        set_page((guest + off) >> 16, host + off);
}

int mem_init(void)
{
#ifdef RT_LAZY_RAM
    if (gram_init(&g_mem1, &g_mem2)) {
        rt_log("mem_init: out of host memory");
        return -1;
    }
#else
    g_mem1 = calloc(1, MEM1_SIZE + 2 * MEM_SLACK);
    g_mem2 = calloc(1, MEM2_SIZE + 2 * MEM_SLACK);
#endif
    s_scratch = calloc(1, 0x10000 + 2 * MEM_SLACK);
    s_locked_cache = calloc(1, 0x10000 + 2 * MEM_SLACK);
    if (!g_mem1 || !g_mem2 || !s_scratch || !s_locked_cache) {
        rt_log("mem_init: out of host memory");
        return -1;
    }
#ifndef RT_LAZY_RAM
    g_mem1 += MEM_SLACK;
    g_mem2 += MEM_SLACK;
#endif
    s_scratch += MEM_SLACK;
    s_locked_cache += MEM_SLACK;
    for (uint32_t i = 0; i < 65536; i++)
        set_page(i, s_scratch);
    /* physical, cached (0x8/0x9) and uncached (0xC/0xD) views */
    map(0x00000000, g_mem1, MEM1_SIZE);
    map(0x80000000, g_mem1, MEM1_SIZE);
    map(0xC0000000, g_mem1, MEM1_SIZE);
    map(0x10000000, g_mem2, MEM2_MAPPED);
    map(0x90000000, g_mem2, MEM2_MAPPED);
    map(0xD0000000, g_mem2, MEM2_MAPPED);
#ifdef RT_LAZY_RAM
    /* pages with nothing but PowerPC code: it runs recompiled, nobody reads it */
    static const uint32_t code[][2] = {{0x80010000u, 0x802D0000u}, {0x93410000u, 0x935C0000u},
                                       {0x93640000u, 0x93760000u}, {0x937C0000u, 0x93800000u}};
    for (int k = 0; k < 4; k++)
        for (uint32_t a = code[k][0]; a < code[k][1]; a += 0x10000u) {
            set_page((a & 0x3FFFFFFFu) >> 16, s_scratch);
            set_page(a >> 16, s_scratch);
            set_page((a | 0x40000000u) >> 16, s_scratch);
        }
#endif
    /* locked L1 cache (16 KiB at 0xE0000000) */
    map(0xE0000000, s_locked_cache, 0x10000);
    return 0;
}

void *guest_ptr(uint32_t addr) { return host_ptr(addr); }

void guest_write(uint32_t addr, const void *src, uint32_t len)
{
    uint32_t start = addr, total = len;
    /* chunked: MEM1/MEM2 are contiguous on the host, but be safe at region ends */
    const uint8_t *s = src;
    while (len) {
        uint32_t n = 0x10000 - (addr & 0xFFFF);
        if (n > len)
            n = len;
        memcpy(host_ptr(addr), s, n);
        addr += n;
        s += n;
        len -= n;
    }
    gx_mem_written(start, total);      /* once it is there */
}

void guest_read(void *dst, uint32_t addr, uint32_t len)
{
    uint8_t *d = dst;
    while (len) {
        uint32_t n = 0x10000 - (addr & 0xFFFF);
        if (n > len)
            n = len;
        memcpy(d, host_ptr(addr), n);
        addr += n;
        d += n;
        len -= n;
    }
}

void lowmem_init(const uint8_t *disc_header)
{
    guest_write(0x80000000, disc_header, 0x20);
    st32(0x80000020, 0x0D15EA5E);        /* boot magic */
    st32(0x80000024, 1);
    st32(0x80000028, MEM1_SIZE);
    st32(0x8000002C, 0x00000023);        /* console type: retail Wii */
    st32(0x80000030, 0);                 /* arena lo: let OSInit compute it */
    st32(0x80000034, 0x817FEC60);        /* arena hi */
    st32(0x800000F0, MEM1_SIZE);
    st32(0x800000F8, 243000000);         /* bus clock */
    st32(0x800000FC, 729000000);         /* CPU clock */
    st32(0x800030D8, 0);                 /* system time base */
    st32(0x80003100, MEM1_SIZE);
    st32(0x80003104, MEM1_SIZE);
    st32(0x8000310C, 0);                 /* MEM1 arena lo: 0 = use the linker's __ArenaLo */
    st32(0x80003110, 0x8179D500);        /* MEM1 arena hi (system menu value) */
    st32(0x80003118, MEM2_SIZE);
    st32(0x8000311C, MEM2_SIZE);
    st32(0x80003120, REL_BASE);          /* end of MEM2 visible to the game */
    st32(0x80003124, 0x90000800);        /* usable MEM2 start */
    st32(0x80003128, RT_SCRATCH_BASE);   /* usable MEM2 end: runtime + RELs above */
    st32(0x80003130, RT_SCRATCH_BASE);   /* IOS heap */
    st32(0x80003134, REL_BASE);
    st32(0x80003138, 0x00000011);        /* Hollywood revision */
    st32(0x80003140, 0x00380000);        /* IOS56 */
    st32(0x80003144, 0x00030310);        /* IOS build date */
    st32(0x80003158, 0x0000FF16);        /* GDDR vendor code */
    st32(0x80003188, 0x00380000);
}
