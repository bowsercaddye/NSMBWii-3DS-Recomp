/* Test builds (make GXCAP=1): the graphics thread's work in a file, and played
 * back without the game.
 *
 * "gxcap" in the data folder, holding a course (402 for 4-2, 140 for the map of
 * world 1), writes gxcap.bin 120 pictures into it ("gxcap_after"): the GPU
 * registers, the game's memory, and for each of the next CAP_PICTURES pictures
 * the commands and the memory that changed.
 * With "gxreplay" there the program plays gxcap.bin instead of the game, over
 * and over: two versions of the renderer then do exactly the same work. The
 * number in it: so many pictures more slowly at the start, each written to
 * shot<n>.raw as it is on the screen; 100: none. */
#ifdef RT_GXCAP
#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "runtime.h"
#include "guest_ram.h"
#include "platform.h"
#include "gx_state.h"

#define CAP_PICTURES 8
#define PG 4096u
#define PAGES (GUEST_RAM / PG)

void gx_feed(const uint8_t *data, uint32_t n);
void gx_put_whole(const uint8_t *b, uint32_t n);
void gx_sync(void);
void gfx_copies_io(FILE *f, int save);
extern volatile uint32_t g_gx_xfb_copies;

/* -------------------------------------------------------------- capture */

static FILE *s_f;
static uint32_t s_hash[PAGES];            /* not from the heap: a course leaves nothing of it */
static struct { uint32_t addr, len; } s_wr[4096];
static volatile uint32_t s_nwr;
static int s_on;                          /* 0 off, 1 waiting, 2 recording */
static uint32_t s_want, s_wait, s_left;
#define FIFO_MAX (192u << 10)
static uint8_t s_fifo[FIFO_MAX];
static uint32_t s_nfifo;

static void w32(uint32_t v) { fwrite(&v, 4, 1, s_f); }

void gxcap_written(uint32_t addr, uint32_t len)
{
    if (s_on != 2)
        return;
    uint32_t i = __atomic_fetch_add(&s_nwr, 1, __ATOMIC_SEQ_CST);
    if (i < 4096) {
        s_wr[i].addr = addr;
        s_wr[i].len = len;
    }
}

static uint32_t page_hash(const uint32_t *p, int *zero)
{
    uint32_t h = 1, any = 0;
    for (uint32_t i = 0; i < PG / 4; i++) {
        h = (h ^ p[i]) * 0x9E3779B1u;
        h ^= h >> 15;
        any |= p[i];
    }
    *zero = !any;
    return h;
}

static uint32_t pages_out(int all)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < PAGES; i++) {
        uint32_t a = 0x80000000u + i * PG;
        int zero;
        if (!gram_backed(a) || !gram_backed(a + PG - 1))
            continue;
        uint32_t h = page_hash((const uint32_t *)host_ptr(a), &zero);
        if (all && zero) {
            w32(a | 1);                    /* there, and empty */
        } else if (all || h != s_hash[i]) {
            w32(a);
            fwrite(host_ptr(a), PG, 1, s_f);
            n++;
        }
        s_hash[i] = h;
    }
    w32(~0u);
    return n;
}

static void state_out(void)
{
    fwrite(g_gx.bp, sizeof g_gx.bp, 1, s_f);
    w32(g_gx.cp_matidx_a); w32(g_gx.cp_matidx_b); w32(g_gx.cp_vcd_lo); w32(g_gx.cp_vcd_hi);
    fwrite(g_gx.cp_vat, sizeof g_gx.cp_vat, 1, s_f);
    fwrite(g_gx.cp_array_base, sizeof g_gx.cp_array_base, 1, s_f);
    fwrite(g_gx.cp_array_stride, sizeof g_gx.cp_array_stride, 1, s_f);
    fwrite(g_gx.xf_mem, sizeof g_gx.xf_mem, 1, s_f);
    fwrite(g_gx.xf_regs, sizeof g_gx.xf_regs, 1, s_f);
    fwrite(g_gx.tev_raw, sizeof g_gx.tev_raw, 1, s_f);
    fwrite(g_gx.tmem_tlut, sizeof g_gx.tmem_tlut, 1, s_f);
}

static void picture_end(void)
{
    char path[128];
    if (s_on == 1) {
        static uint32_t in;
        uint32_t scene = ld16(0x80428732u), at = (ld8(0x80315B9Cu) + 1) * 100 + ld8(0x80315B9Du) + 1;
        /* 1-40 is the title's course as well as what the map leaves there */
        in = scene == (s_want % 100 == 40 ? 3 : 5) && at == s_want ? in + 1 : 0;
        if (in < s_wait)
            return;
        snprintf(path, sizeof path, "%sgxcap.bin", plat_data_dir());
        s_f = fopen(path, "wb");
        if (!s_f) {
            rt_log("[gxcap] no file");
            s_on = 0;
            return;
        }
        w32(CAP_PICTURES);
        state_out();
        uint32_t n = pages_out(1);
        gfx_copies_io(s_f, 1);
        rt_log("[gxcap] %lu pages of memory", (unsigned long)n);
        s_left = CAP_PICTURES;
        s_nfifo = 0;
        s_nwr = 0;
        s_on = 2;
        return;
    }
    uint32_t nw = s_nwr < 4096 ? s_nwr : 4096, n = pages_out(0);
    w32(nw);
    fwrite(s_wr, 8, nw, s_f);
    s_nwr = 0;
    w32(s_nfifo);
    fwrite(s_fifo, 1, s_nfifo, s_f);
    rt_log("[gxcap] picture: %lu bytes, %lu pages changed, %lu writes", (unsigned long)s_nfifo, (unsigned long)n, (unsigned long)nw);
    s_nfifo = 0;
    if (!--s_left) {
        fclose(s_f);
        s_on = 0;
        rt_log("[gxcap] done");
    }
}

/* what the graphics thread gets */
void gxcap_feed(const uint8_t *p, uint32_t n)
{
    static int init;
    if (!init) {
        init = 1;
        s_want = (uint32_t)rt_debug_num("gxcap", 0);
        s_wait = (uint32_t)rt_debug_num("gxcap_after", 120);
        s_on = s_want != 0;
    }
    if (s_on == 2) {
        if (s_nfifo + n > FIFO_MAX)
            rt_fatal("[gxcap] a picture of more than %u bytes", FIFO_MAX);
        memcpy(s_fifo + s_nfifo, p, n);
        s_nfifo += n;
    }
    gx_feed(p, n);
}

/* The game has finished a step, and the graphics thread is done with all of it. */
void gxcap_picture(void)
{
    static uint32_t copies;
    if (!s_on || copies == g_gx_xfb_copies)
        return;
    copies = g_gx_xfb_copies;
    picture_end();
}

/* --------------------------------------------------------------- replay */

static uint8_t *s_out;
static uint32_t s_nout;
static void put(const void *b, uint32_t n) { memcpy(s_out + s_nout, b, n); s_nout += n; }

static void put_bp(uint32_t reg, uint32_t v)
{
    uint8_t b[5] = {0x61, (uint8_t)reg, (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
    put(b, 5);
}

static void put_cp(uint32_t reg, uint32_t v)
{
    uint8_t b[6] = {0x08, (uint8_t)reg, (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
    put(b, 6);
}

static void put_xf(uint32_t addr, const uint32_t *w, uint32_t n)
{
    uint8_t b[5 + 64] = {0x10, 0, (uint8_t)(n - 1), (uint8_t)(addr >> 8), (uint8_t)addr};
    for (uint32_t i = 0; i < n; i++) {
        uint32_t v = bswap32(w[i]);
        memcpy(b + 5 + i * 4, &v, 4);
    }
    put(b, 5 + n * 4);
}

static uint32_t r32(void)
{
    uint32_t v = 0;
    if (fread(&v, 4, 1, s_f) != 1)
        rt_fatal("gxcap.bin is too short");
    return v;
}

static void state_in(void)
{
    static uint32_t bp[256], cp[4], vat[24], arr[32], xf[0x1000], regs[0x58], tev[16];
    fread(bp, sizeof bp, 1, s_f);
    fread(cp, sizeof cp, 1, s_f);
    fread(vat, sizeof vat, 1, s_f);
    fread(arr, sizeof arr, 1, s_f);
    fread(xf, sizeof xf, 1, s_f);
    fread(regs, sizeof regs, 1, s_f);
    fread(tev, sizeof tev, 1, s_f);
    fread(g_gx.tmem_tlut, sizeof g_gx.tmem_tlut, 1, s_f);
    for (uint32_t r = 0; r < 256; r++)
        if (r != 0x45 && r != 0x47 && r != 0x48 && r != BP_COPY_TRIGGER && r != 0x65 && r != 0xFE && (r & 0xF8) != 0xE0)
            put_bp(r, bp[r]);
    for (uint32_t i = 0; i < 16; i++)
        put_bp(0xE0 + (i & 7), tev[i]);
    for (uint32_t i = 0; i < 4; i++)
        put_cp(0x30 + i * 16, cp[i]);
    for (uint32_t i = 0; i < 24; i++)
        put_cp(0x70 + i / 8 * 16 + i % 8, vat[i]);
    for (uint32_t i = 0; i < 32; i++)
        put_cp(0xA0 + i, arr[i]);
    for (uint32_t i = 0; i < 0x1000; i += 16)
        put_xf(i, xf + i, 16);
    for (uint32_t i = 0; i < 0x58; i++)
        put_xf(0x1000 + i, regs + i, 1);
}

static uint32_t pages_in(void)
{
    uint32_t a, n = 0;
    for (; (a = r32()) != ~0u; n++) {
        gram_commit(a & ~1u, PG);
        if (a & 1)
            continue;
        if (fread(host_ptr(a), PG, 1, s_f) != 1)
            rt_fatal("gxcap.bin is too short");
    }
    return n;
}

/* the picture on the screen, once the GPU is done and the buffers are swapped */
static void shot(int i)
{
    char path[128];
    u16 w = 0, h = 0;
    svcSleepThread(200000000);
    gfxScreenSwapBuffers(GFX_TOP, false);  /* libctru hands out the one not shown */
    u8 *fb = gfxGetFramebuffer(GFX_TOP, GFX_LEFT, &w, &h);
    GSPGPU_InvalidateDataCache(fb, (u32)w * h * 3);
    snprintf(path, sizeof path, "%sshot%02d.raw", plat_data_dir(), i);
    FILE *f = fopen(path, "wb");
    if (f) {
        fwrite(fb, (size_t)w * h * 3, 1, f);
        fclose(f);
    }
    gfxScreenSwapBuffers(GFX_TOP, false);
    rt_log("[gxreplay] shot %d (%ux%u)", i, w, h);
}

int gx_replay(void)
{
    char path[128];
    if (!rt_debug_flag("gxreplay"))
        return 0;
    int shots = rt_debug_num("gxreplay", 0);
    snprintf(path, sizeof path, "%sgxcap.bin", plat_data_dir());
    s_f = fopen(path, "rb");
    if (!s_f)
        rt_fatal("no gxcap.bin");
    static char buf[32768];
    setvbuf(s_f, buf, _IOFBF, sizeof buf);
    uint32_t npic = r32();
    s_out = malloc(65536);
    if (!s_out)
        rt_fatal("no memory for the replay");
    state_in();
    uint32_t n = pages_in();
    gx_put_whole(s_out, s_nout);
    gfx_copies_io(s_f, 0);
    long first = ftell(s_f);
    rt_log("[gxreplay] %lu pictures, %lu pages of memory", (unsigned long)npic, (unsigned long)n);
    uint64_t t0 = plat_time_us(), wait0 = g_prof_us[PROF_GPUWAIT];
    for (uint32_t k = 0, done = 0;; k++) {
        if (k % npic == 0)
            fseek(s_f, first, SEEK_SET);
        pages_in();
        uint32_t nw = r32();
        for (uint32_t i = 0; i < nw; i++) {
            uint32_t a = r32(), len = r32();
            gx_mem_written(a, len);
        }
        uint32_t nf = r32();
        if (nf > FIFO_MAX || fread(s_fifo, 1, nf, s_f) != nf)
            rt_fatal("gxcap.bin is too short");
        gx_put_whole(s_fifo, nf);
        if (shots && k >= npic * 2 && k < npic * 2 + (uint32_t)shots)
            shot((int)(k - npic * 2));
        if (++done == 64) {
            uint64_t t = plat_time_us();
            rt_log("[gxreplay] %lu pictures: %.2f ms each, %.2f of them waiting for the GPU", (unsigned long)(k + 1), (t - t0) / 64000.0,
                   (g_prof_us[PROF_GPUWAIT] - wait0) / 64000.0);
            t0 = t;
            wait0 = g_prof_us[PROF_GPUWAIT];
            done = 0;
        }
        if (!aptMainLoop())
            break;
    }
    return 1;
}
#endif
