/* Guest physical memory (MEM1 24 MiB + MEM2 64 MiB) and the address map. */
#include <stdlib.h>
#include <string.h>
#include "runtime.h"
#include "guest_ram.h"
#ifdef __3DS__
#include <3ds.h>
#endif

static uint8_t *s_mem;
#define MEM2_SIZE 0x04000000u          /* what the console says it has */

/* Slack at both ends of every allocation.  A D-form access derives its page
 * from the base register alone (see host_ptr_o in ppc_context.h), so a
 * displacement may reach outside the page the base is in -- and for a base near
 * the edge of a region, outside the region.  A displacement is at most 32 KiB
 * either way and the widest access reaches 8 bytes past it, so this much slack
 * keeps every such address inside the allocation.  Guest code never does this;
 * the slack is what stops a wild pointer from corrupting the host heap. */
#define MEM_SLACK 0x9000u

#ifndef RT_MEM1_HOST                   /* host_ptr() by table: not on a 3DS */
uintptr_t g_membias[65536];
static uint8_t *s_scratch;     /* 64 KiB (+ slack for accesses straddling the end) */

static void set_page(uint32_t page, uint8_t *host)
{
    g_membias[page] = (uintptr_t)host - ((uintptr_t)page << 16);
}

static void map(uint32_t guest, uint8_t *host, uint32_t size)
{
    for (uint32_t off = 0; off < size; off += 0x10000)
        set_page((guest + off) >> 16, host + off);
}

#ifdef RT_CHECK_MAP
/* Test build: recompiled code used an address that a 3DS, where host_ptr() is an
 * addition, would not find. Each place once, with the guest call chain. */
void plat_dump_stack(void);
void rt_check_map(uint32_t a)
{
    static uint32_t seen[256], n;
    if (a - 0x80000000u < GUEST_RAM && !(a >= DOL_CODE && a < DOL_CODE_END && a - 0x801AA000u >= 0x2000u && a - 0x801B4000u >= 0x1000u))
        return;
    for (uint32_t i = 0; i < n; i++)
        if (seen[i] == a >> 8)
            return;
    if (n == 256)
        return;
    seen[n++] = a >> 8;
    rt_log("[map] guest code uses address %08lX", (unsigned long)a);
    plat_dump_stack();
}
#endif
#endif

int mem_init(void)
{
#ifdef RT_LAZY_RAM
    if (gram_init(&s_mem)) {
        rt_log("mem_init: out of host memory");
        return -1;
    }
#else
    s_mem = calloc(1, GUEST_RAM + 2 * MEM_SLACK);
    if (!s_mem) {
        rt_log("mem_init: out of host memory");
        return -1;
    }
    s_mem += MEM_SLACK;
#endif
#ifndef RT_MEM1_HOST
    s_scratch = calloc(1, 0x10000 + 2 * MEM_SLACK);
    if (!s_scratch) {
        rt_log("mem_init: out of host memory");
        return -1;
    }
    s_scratch += MEM_SLACK;
    for (uint32_t i = 0; i < 65536; i++)
        set_page(i, s_scratch);
    /* physical, cached and uncached views */
    map(0x00000000, s_mem, GUEST_RAM);
    map(0x80000000, s_mem, GUEST_RAM);
    map(0xC0000000, s_mem, GUEST_RAM);
#endif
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
    st32(0x80003120, MEM2_END);          /* end of MEM2 visible to the game */
    st32(0x80003124, MEM2_BASE + 0x800); /* usable MEM2 start */
    st32(0x80003128, RT_SCRATCH_BASE);   /* usable MEM2 end */
    st32(0x80003130, RT_SCRATCH_BASE);   /* IOS heap */
    st32(0x80003134, MEM2_END);
    st32(0x80003138, 0x00000011);        /* Hollywood revision */
    st32(0x80003140, 0x00380000);        /* IOS56 */
    st32(0x80003144, 0x00030310);        /* IOS build date */
    st32(0x80003158, 0x0000FF16);        /* GDDR vendor code */
    st32(0x80003188, 0x00380000);
}
