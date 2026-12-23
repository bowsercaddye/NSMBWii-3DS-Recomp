/* Runs one lifted function on a deterministic pseudo-random context and prints
 * the whole observable guest state afterwards.  Two lifter versions must print
 * byte-identical output for every seed. */
#include "ppc_context.h"
#include <stdio.h>
#include <stdlib.h>

uintptr_t g_membias[65536];

/* The real memory map in miniature: one contiguous 2 MiB region at guest
 * 0x80000000, and a shared scratch page everywhere else, both with the slack
 * memory.c gives them. A D-form access takes its page from the base register
 * alone, so a displacement can reach past the page the base is in; the slack is
 * what keeps that inside the allocation. Generated programs anchor every base
 * into the low 1 MiB of the region, so every access they make is well inside
 * it and both lifter versions must agree exactly. */
#define SLACK   0x9000u
#define REGION  0x200000u
static uint8_t region_alloc[REGION + 2 * SLACK];
static uint8_t scratch_alloc[0x10000 + 2 * SLACK];
#define REGION_BASE 0x80000000u

static void map_all(void)
{
    uint8_t *scratch = scratch_alloc + SLACK, *region = region_alloc + SLACK;
    for (uint32_t i = 0; i < 65536; i++)
        g_membias[i] = (uintptr_t)scratch - ((uintptr_t)i << 16);
    for (uint32_t off = 0; off < REGION; off += 0x10000) {
        uint32_t pg = (REGION_BASE + off) >> 16;
        g_membias[pg] = (uintptr_t)(region + off) - ((uintptr_t)pg << 16);
    }
}

uint32_t mmio_ld8(uint32_t a)  { return a & 0xFF; }
uint32_t mmio_ld16(uint32_t a) { return a & 0xFFFF; }
uint32_t mmio_ld32(uint32_t a) { return a; }
uint64_t mmio_ld64(uint32_t a) { return a; }
void mmio_st8(uint32_t a, uint8_t v)   { (void)a; (void)v; }
void mmio_st16(uint32_t a, uint16_t v) { (void)a; (void)v; }
void mmio_st32(uint32_t a, uint32_t v) { (void)a; (void)v; }
void mmio_st64(uint32_t a, uint64_t v) { (void)a; (void)v; }

void ppc_call_indirect(PPCContext *c, uint32_t t) { c->r[0] ^= t; }

/* Always pending, so every rt_poll in the generated code really runs: an
 * interrupt handler reads and writes the whole context, which is exactly the
 * boundary a CR held in a local has to be flushed across. */
volatile uint32_t g_rt_pending = 1;
void rt_poll_slow(PPCContext *c)
{
    uint32_t m = ppc_get_cr(c);
    ppc_set_cr(c, ~m, 0xFF);
    c->r[11] += m;
    c->so ^= 1;
}
jmp_buf *rt_save_context(PPCContext *c) { static jmp_buf j; (void)c; return &j; }
void rt_fatal(const char *f, ...) { (void)f; abort(); }
void rt_log(const char *f, ...) { (void)f; }

/* A stand-in for a real callee: clobbers the volatile registers, reads the
 * condition register and writes it, exactly the places a flush must cover. */
void CALLEE_SYM(PPCContext *c)
{
    uint32_t m = ppc_get_cr(c);
    for (int i = 3; i <= 12; i++)
        c->r[i] = c->r[i] * 1664525u + 1013904223u + m;
    c->r[0] ^= m;
    ppc_set_cr(c, m * 2654435761u, 0xFF);
    c->lr ^= 0x1234;
}

#include GEN_FILE
void ENTRY_SYM(PPCContext *c);

static uint32_t rnd(uint32_t *s) { *s = *s * 1103515245u + 12345u; return *s >> 8; }

int main(int argc, char **argv)
{
    uint32_t seed = argc > 1 ? (uint32_t)strtoul(argv[1], 0, 0) : 1;
    map_all();
    for (unsigned i = 0; i < sizeof region_alloc; i++) region_alloc[i] = (uint8_t)rnd(&seed);
    for (unsigned i = 0; i < sizeof scratch_alloc; i++) scratch_alloc[i] = (uint8_t)rnd(&seed);
    PPCContext c;
    memset(&c, 0, sizeof c);
    for (int i = 0; i < 32; i++) c.r[i] = rnd(&seed);
    for (int i = 0; i < 8; i++) {
        c.cr[i].lt = rnd(&seed) & 1; c.cr[i].gt = rnd(&seed) & 1;
        c.cr[i].eq = rnd(&seed) & 1; c.cr[i].so = rnd(&seed) & 1;
    }
    c.so = rnd(&seed) & 1;
    c.ctr = rnd(&seed); c.lr = rnd(&seed);
    c.ca = rnd(&seed) & 1; c.ov = rnd(&seed) & 1; c.fpscr = rnd(&seed);
    for (int i = 0; i < 8; i++) c.gqr[i] = rnd(&seed);
    for (int i = 0; i < 32; i++) { c.f[i].u = ((uint64_t)rnd(&seed) << 32) | rnd(&seed); c.ps1[i] = (double)(int32_t)rnd(&seed); }

    ENTRY_SYM(&c);

    /* observable state: registers, condition register, the special registers
     * and the one memory page */
    for (int i = 0; i < 32; i++) printf("r%d=%08x\n", i, c.r[i]);
    for (int i = 0; i < 8; i++)
        printf("cr%d=%d%d%d%d\n", i, c.cr[i].lt, c.cr[i].gt, c.cr[i].eq, c.cr[i].so);
    printf("lr=%08x ctr=%08x ca=%u so=%u ov=%u fpscr=%08x\n", c.lr, c.ctr, c.ca, c.so, c.ov, c.fpscr);
    for (int i = 0; i < 32; i++) printf("f%d=%016llx/%a\n", i, (unsigned long long)c.f[i].u, c.ps1[i]);
    uint32_t h = 2166136261u;
    for (unsigned i = 0; i < sizeof region_alloc; i++) { h ^= region_alloc[i]; h *= 16777619u; }
    for (unsigned i = 0; i < sizeof scratch_alloc; i++) { h ^= scratch_alloc[i]; h *= 16777619u; }
    printf("mem=%08x\n", h);
    return 0;
}
