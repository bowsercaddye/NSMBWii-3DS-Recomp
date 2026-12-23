/* The biased page table must give the same host address as the old
 * g_memmap[a>>16] + (a & 0xFFFF), for every mapped region and the scratch. */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define MEM_SLACK 0x9000u
static uint8_t *old_map[65536];
/* every allocation, as [start, end), to check that a displacement off any base
 * stays inside one of them */
static struct { uint8_t *lo, *hi; } alloc[8];
static int nalloc;
static int inside(uint8_t *p) {
    for (int i = 0; i < nalloc; i++)
        if (p >= alloc[i].lo && p < alloc[i].hi) return 1;
    return 0;
}
static uintptr_t bias[65536];
static void set_page(uint32_t page, uint8_t *host) {
    old_map[page] = host;
    bias[page] = (uintptr_t)host - ((uintptr_t)page << 16);
}
static void map(uint32_t guest, uint8_t *host, uint32_t size) {
    for (uint32_t off = 0; off < size; off += 0x10000)
        set_page((guest + off) >> 16, host + off);
}
static uint8_t *host_ptr_o(uint32_t b, int32_t o) {
    return (uint8_t *)(bias[b >> 16] + b + (uintptr_t)(intptr_t)o);
}

int main(void) {
    uint8_t *m1 = malloc(0x01800000 + 2 * MEM_SLACK), *m2 = malloc(0x04000000 + 2 * MEM_SLACK);
    uint8_t *sc = malloc(0x10000 + 2 * MEM_SLACK), *lc = malloc(0x10000 + 2 * MEM_SLACK);
    struct { uint8_t **p; uint32_t size; } regions[] = {
        {&m1, 0x01800000}, {&m2, 0x04000000}, {&sc, 0x10000}, {&lc, 0x10000},
    };
    for (unsigned i = 0; i < 4; i++) {
        alloc[nalloc].lo = *regions[i].p;
        alloc[nalloc++].hi = *regions[i].p + regions[i].size + 2 * MEM_SLACK;
        *regions[i].p += MEM_SLACK;      /* as mem_init does */
    }
    for (uint32_t i = 0; i < 65536; i++) set_page(i, sc);
    map(0x00000000, m1, 0x01800000); map(0x80000000, m1, 0x01800000);
    map(0xC0000000, m1, 0x01800000); map(0x10000000, m2, 0x04000000);
    map(0x90000000, m2, 0x04000000); map(0xD0000000, m2, 0x04000000);
    map(0xE0000000, lc, 0x10000);
    unsigned long n = 0;
    uint32_t s = 12345;
    for (long k = 0; k < 20000000; k++) {
        s = s * 1103515245u + 12345u;
        uint32_t a = (k & 7) == 0 ? s                       /* anywhere */
                   : (k & 7) < 4 ? 0x80000000u + (s % 0x01800010u)
                                 : 0x90000000u + (s % 0x04000010u);
        uint8_t *o = old_map[a >> 16] + (a & 0xFFFF);
        uint8_t *b = (uint8_t *)(bias[a >> 16] + a);
        if (o != b) { printf("FAIL at %08x: %p vs %p\n", a, (void*)o, (void*)b); return 1; }
        n++;
        /* and the D-form form, which takes the page from the base alone, must
         * land inside some allocation for any displacement a D-form access can
         * carry -- that is what MEM_SLACK is for */
        for (int k = 0; k < 4; k++) {
            static const int32_t offs[] = {-32768, -4, 0, 32760};
            uint8_t *q = host_ptr_o(a, offs[k]);
            if (!inside(q) || !inside(q + 8)) {
                printf("FAIL: base %08x displacement %d escapes every allocation\n",
                       a, offs[k]);
                return 1;
            }
        }
    }
    printf("OK: %lu addresses across every region agree, and every\n"
           "    displacement off each of them stays inside an allocation\n", n);
    return 0;
}
