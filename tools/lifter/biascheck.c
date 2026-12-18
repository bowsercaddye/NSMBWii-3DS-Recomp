/* The biased page table must give the same host address as the old
 * g_memmap[a>>16] + (a & 0xFFFF), for every mapped region and the scratch. */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
static uint8_t *old_map[65536];
static uintptr_t bias[65536];
static void set_page(uint32_t page, uint8_t *host) {
    old_map[page] = host;
    bias[page] = (uintptr_t)host - ((uintptr_t)page << 16);
}
static void map(uint32_t guest, uint8_t *host, uint32_t size) {
    for (uint32_t off = 0; off < size; off += 0x10000)
        set_page((guest + off) >> 16, host + off);
}
int main(void) {
    uint8_t *m1 = malloc(0x01800000 + 16), *m2 = malloc(0x04000000 + 16);
    uint8_t *sc = malloc(0x10000 + 16), *lc = malloc(0x10000 + 16);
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
    }
    printf("OK: %lu addresses across every region agree\n", n);
    return 0;
}
