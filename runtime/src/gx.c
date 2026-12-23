/* GX command processor: parses the command stream the game writes through the
 * write-gather pipe (and the display lists it calls), keeps the CP/XF/BP
 * register state and hands draws to the vertex pipeline (gx_vertex.c). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "runtime.h"
#include "gx_state.h"

void hw_bp_event(uint32_t reg, uint32_t val);     /* hw.c: PE done/token */

GXState g_gx;

typedef struct {
    uint8_t cmd[16];
    uint32_t len;
    uint8_t *payload;        /* collected payload of XF loads and draws */
    uint32_t payload_len, payload_need, payload_cap;
    uint32_t skip;
} Parser;

static Parser s_main;
static uint32_t s_bp_mask = 0xFFFFFF;
static int s_debug = -1;
static int s_depth;

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

/* ------------------------------------------------------------- registers */

extern int g_gx_vtx_dirty;   /* gx_vertex.c: per-draw setup must be recomputed */

uint32_t g_gx_state_gen, g_gx_xfmem_gen;
uint32_t g_gx_vfmt_gen = 1;  /* bumped when VCD or VAT -- the vertex size -- changes */

/* The game rewrites CP registers for every shape it draws, mostly with the
 * values already there, and each write used to mark the per-draw vertex
 * setup dirty: the next primitive reran setup_xf and rebuilt a vertex plan.
 * That includes the primitives thinning then throws away, which only needed
 * the vertex size to be skipped. A write that changes nothing now changes
 * nothing. */
static uint32_t *cp_reg_slot(uint8_t reg)
{
    if (reg == 0x30) return &g_gx.cp_matidx_a;
    if (reg == 0x40) return &g_gx.cp_matidx_b;
    if (reg == 0x50) return &g_gx.cp_vcd_lo;
    if (reg == 0x60) return &g_gx.cp_vcd_hi;
    if (reg >= 0x70 && reg < 0xA0) return &g_gx.cp_vat[(reg - 0x70) >> 4][reg & 7];
    if (reg >= 0xA0 && reg < 0xB0) return &g_gx.cp_array_base[reg & 15];
    if (reg >= 0xB0 && reg < 0xC0) return &g_gx.cp_array_stride[reg & 15];
    return NULL;
}

static void cp_write(uint8_t reg, uint32_t v)
{
    static int always = -1;
    if (always < 0)
        always = rt_debug_flag("gx_cp_always_dirty");
    {
        uint32_t *slot = cp_reg_slot(reg);
        uint32_t stored = reg >= 0xA0 && reg < 0xB0 ? v & 0x3FFFFFFF : reg >= 0xB0 && reg < 0xC0 ? v & 0xFF : v;
        if (slot && *slot == stored && !always)
            return;
        if (reg >= 0x50 && reg < 0xA0)
            g_gx_vfmt_gen++;
    }
    g_gx_vtx_dirty = 1;
    if (reg == 0x30) {
        if (g_gx.cp_matidx_a != v)
            g_gx_state_gen++;
        g_gx.cp_matidx_a = v;
    }
    else if (reg == 0x40) {
        if (g_gx.cp_matidx_b != v)
            g_gx_state_gen++;
        g_gx.cp_matidx_b = v;
    }
    else if (reg == 0x50) g_gx.cp_vcd_lo = v;
    else if (reg == 0x60) g_gx.cp_vcd_hi = v;
    else if (reg >= 0x70 && reg < 0xA0) g_gx.cp_vat[(reg - 0x70) >> 4][reg & 7] = v;
    else if (reg >= 0xA0 && reg < 0xB0) g_gx.cp_array_base[reg & 15] = v & 0x3FFFFFFF;
    else if (reg >= 0xB0 && reg < 0xC0) g_gx.cp_array_stride[reg & 15] = v & 0xFF;
}

/* The generation counters say "the state a draw is built from may have
 * changed". A write that stores the value already there changes nothing, and
 * the game makes plenty of them: bumping anyway sends every following
 * primitive through the full signature comparison in the backend. */
static void xf_write(uint32_t addr, uint32_t v)
{
    if (addr < 0x1000) {
        if (g_gx.xf_mem[addr] == v)
            return;
        g_gx.xf_mem[addr] = v;
        g_gx.xf_memf[addr] = gx_xf_float(v);
        g_gx.xf_row_gen[addr >> 2]++;
        g_gx_xfmem_gen++;
    }
    else if (addr < 0x1058) {
        if (g_gx.xf_regs[addr - 0x1000] == v)
            return;
        g_gx.xf_regs[addr - 0x1000] = v;
        g_gx_vtx_dirty = 1;
        g_gx_state_gen++;
    }
}

/* indexed XF loads: matrices fetched from the arrays at CP 0xAC-0xAF */
uint32_t g_xf_stats[4];   /* direct loads, indexed loads, indexed into mtx 0, last src */

static void xf_indexed_load(uint8_t op, uint32_t v)
{
    int arr = 12 + ((op - 0x20) >> 3);
    uint32_t index = v >> 16, size = ((v >> 12) & 15) + 1, addr = v & 0xFFF;
    uint32_t src = g_gx.cp_array_base[arr] + index * g_gx.cp_array_stride[arr];
    g_xf_stats[1]++;
    if (addr == 0) {
        g_xf_stats[2]++; g_xf_stats[3] = src;
        extern int g_gx_debug_vertex;
        static int n;
        if (g_gx_debug_vertex && n++ < 6)
            rt_log("  idx load -> 0: index %lu size %lu src %08lX first %08lX %08lX %08lX %08lX",
                   (unsigned long)index, (unsigned long)size, (unsigned long)src,
                   (unsigned long)ld32(src | 0x80000000u), (unsigned long)ld32((src + 4) | 0x80000000u),
                   (unsigned long)ld32((src + 8) | 0x80000000u), (unsigned long)ld32((src + 12) | 0x80000000u));
    }
    for (uint32_t i = 0; i < size; i++)
        xf_write(addr + i, ld32((src + i * 4) | 0x80000000u));
}

static void tlut_load(uint32_t v)
{
    uint32_t src = (g_gx.bp[0x64] & 0xFFFFFF) << 5;
    uint32_t tmem = (v & 0x3FF) << 9;
    uint32_t size = ((v >> 10) & 0x3FF) << 5;
    if (tmem + size > sizeof g_gx.tmem_tlut)
        size = sizeof g_gx.tmem_tlut - tmem;
    guest_read(g_gx.tmem_tlut + tmem, src | 0x80000000u, size);
    gx_texture_invalidate();
}

static void tev_reg_write(uint32_t reg, uint32_t v)
{
    int idx = (reg - 0xE0) / 2, high = (reg - 0xE0) & 1, konst = (v >> 23) & 1;
    float *dst = konst ? g_gx.tev_konst[idx] : g_gx.tev_reg[idx];
    int c0, c1;
    if (konst) {                     /* unsigned 8-bit */
        c0 = v & 255;
        c1 = (v >> 12) & 255;
    } else {                         /* signed 11-bit */
        c0 = (int)(v << 21) >> 21;
        c1 = (int)((v >> 12) << 21) >> 21;
    }
    if (!high) { dst[0] = c0 / 255.0f; dst[3] = c1 / 255.0f; }
    else { dst[2] = c0 / 255.0f; dst[1] = c1 / 255.0f; }
}

volatile uint32_t g_gx_xfb_copies;   /* frames presented, for rt_time_adapt */

static void bp_write(uint32_t reg, uint32_t v)
{
    if (reg == 0xFE) {                       /* mask for the next write */
        s_bp_mask = v & 0xFFFFFF;
        return;
    }
    uint32_t prev = g_gx.bp[reg];
    g_gx.bp[reg] = (prev & ~s_bp_mask) | (v & s_bp_mask);
    s_bp_mask = 0xFFFFFF;
    /* tokens and EFB copy setup are not draw state; neither is a rewrite of
     * the value already there (the side effects below still run) */
    if ((reg < 0x45 || reg > 0x53) && g_gx.bp[reg] != prev)
        g_gx_state_gen++;
    v = g_gx.bp[reg];
    switch (reg) {
    case 0x45: case 0x47: case 0x48:
        hw_bp_event(reg, v);
        break;
    case BP_COPY_TRIGGER:
        if (v & (1u << 14))
            g_gx_xfb_copies++;
        gfx_efb_copy(v);
        break;
    case 0x65:
        tlut_load(v);
        break;
    default:
        if (reg >= 0xE0 && reg <= 0xE7)
            tev_reg_write(reg, v);
    }
}

/* -------------------------------------------------------------- parsing */

static void parse_bytes(Parser *p, const uint8_t *data, uint32_t n);

/* Display-list volume per frame: [0] calls, [1] bytes. It also used to track
 * how many lists repeated the previous frame's (addr, size), to price a
 * cross-frame vertex cache. That question is settled -- 92% of lists repeat
 * their address but the game rewrites their contents, so only 54% of
 * primitives carry a payload seen before, too few to pay -- and the tracking
 * cost two 32 KiB tables and a 32 KiB memcpy every frame. Removed; the
 * counters stay because they identify the scene in a log. */
uint32_t g_dl_stats[3];

/* Does a display list hold the same bytes as it did last frame? A static
 * scene like the world map should rebuild identical commands every frame, in
 * which case the vertices built from them could be cached instead of
 * reprocessed. Measuring before building any of that: [2] counts bytes whose
 * list was byte-identical to the previous frame. Behind gx_dl_hash, because
 * hashing every command byte is not free. */
static int s_dlhash = -1;
#define DLH_SLOTS 2048
static struct { uint32_t addr, hash; } s_dlh[DLH_SLOTS];

static void dlp_note(uint32_t addr, uint32_t size)
{
    g_dl_stats[0]++;
    g_dl_stats[1] += size;
    if (s_dlhash < 0)
        s_dlhash = rt_debug_flag("gx_dl_hash");
    if (s_dlhash <= 0)
        return;
    const uint8_t *p = (const uint8_t *)host_ptr(addr | 0x80000000u);
    uint32_t h = 2166136261u, n = size;
    if (((addr & 0xFFFFu) + size) > 0x10000u)
        return;                       /* spans a page: skip, it is rare */
    for (uint32_t i = 0; i < n; i += 4) {
        uint32_t w;
        memcpy(&w, p + i, 4);
        h = (h ^ w) * 16777619u;
    }
    uint32_t k = (addr * 2654435761u) >> 20 & (DLH_SLOTS - 1);
    if (s_dlh[k].addr == addr && s_dlh[k].hash == h)
        g_dl_stats[2] += size;        /* unchanged since last frame */
    s_dlh[k].addr = addr;
    s_dlh[k].hash = h;
}

/* One parser and one staging buffer per nesting depth, kept between calls.
 * A heavy frame makes 641 of these calls, and the old code did a malloc and a
 * free of the list for each one, plus -- because the parser was a fresh
 * {0} -- a realloc of the payload buffer for every draw command inside it.
 * Reusing them keeps the payload capacity already grown and leaves the
 * allocator out of the frame entirely. */
static Parser s_dl_parser[6];
static uint8_t *s_dl_buf[6];
static uint32_t s_dl_cap[6];

static void call_display_list(uint32_t addr, uint32_t size)
{
    dlp_note(addr, size);
    /* Measurement only: how much of a frame is spent walking display-list
     * commands at all? Skipping the parse loses the draws inside the list but
     * cannot desynchronise the FIFO, because the list is a self-contained
     * block the caller already measured. */
    static int skip = -1;
    if (skip < 0)
        skip = rt_debug_flag("gx_skip_dl");
    if (skip)
        return;
    if (s_depth > 4 || size > 0x400000) {
        rt_log("GX: display list %08lX size %lX ignored", (unsigned long)addr, (unsigned long)size);
        return;
    }
    int d = s_depth;
    const uint8_t *src;
    if (((addr & 0xFFFFu) + size) <= 0x10000u) {
        /* Wholly inside one 64 KiB page, so the host bytes are contiguous and
         * the parser can read them where they lie: no copy at all. Most lists
         * take this path -- they average about a kilobyte. */
        src = (const uint8_t *)host_ptr(addr | 0x80000000u);
    } else {
        if (size > s_dl_cap[d]) {              /* spans pages: stage a copy */
            uint8_t *n = realloc(s_dl_buf[d], size);
            if (!n)
                return;
            s_dl_buf[d] = n;
            s_dl_cap[d] = size;
        }
        guest_read(s_dl_buf[d], addr | 0x80000000u, size);
        src = s_dl_buf[d];
    }
    Parser *dl = &s_dl_parser[d];
    dl->len = 0;                 /* reset the stream state, keep the payload buffer */
    dl->payload_len = 0;
    dl->payload_need = 0;
    dl->skip = 0;
    s_depth++;
    parse_bytes(dl, src, size);
    s_depth--;
}

static uint32_t cmd_length(uint8_t op)
{
    if (op >= 0x80) return 3;                   /* draw: op count(2), then vertices */
    switch (op & 0xF8) {
    case 0x08: return 6;                        /* CP: reg(1) val(4) */
    case 0x10: return 5;                        /* XF: count-1(2) addr(2), then data */
    case 0x20: case 0x28: case 0x30: case 0x38: return 5;   /* indexed XF loads */
    case 0x40: return 9;                        /* call DL: addr(4) size(4) */
    case 0x60: return 5;                        /* BP: reg(1) val(3) */
    default: return 1;                          /* NOP, invalidate vertex cache */
    }
}

static void need_payload(Parser *p, uint32_t n)
{
    if (n > p->payload_cap) {
        p->payload_cap = n + 4096;
        p->payload = realloc(p->payload, p->payload_cap);
    }
    p->payload_len = 0;
    p->payload_need = n;
}

/* a command whose payload has been collected */
static void finish_payload(Parser *p)
{
    const uint8_t *c = p->cmd;
    uint8_t op = c[0];
    if (op >= 0x80) {
        gx_draw_primitive(op, p->payload, (uint32_t)c[1] << 8 | c[2]);
    } else {                                    /* XF load */
        uint32_t addr = (uint32_t)c[3] << 8 | c[4];
        if (addr < 0x400) g_xf_stats[0]++;
        for (uint32_t i = 0; i < p->payload_need / 4; i++)
            xf_write(addr + i, be32(p->payload + i * 4));
    }
    p->payload_need = 0;
}

static void execute(Parser *p)
{
    const uint8_t *c = p->cmd;
    uint8_t op = c[0];
    if (s_debug > 0) {
        int valid = op == 0x00 || op == 0x08 || op == 0x10 || op == 0x20 || op == 0x28 || op == 0x30 ||
                    op == 0x38 || op == 0x40 || op == 0x48 || op == 0x61 || (op >= 0x80 && op < 0xC0);
        static int bad;
        if (!valid && bad++ < 3)
            rt_log("GX: unknown opcode %02X (depth %d): stream out of sync", op, s_depth);
    }
    if (op >= 0x80) {
        uint32_t count = (uint32_t)c[1] << 8 | c[2];
        uint32_t n = count * gx_vertex_size(op & 7);
        if (op >= 0xC0 || !n) {
            p->skip = n;
            return;
        }
        need_payload(p, n);
        return;
    }
    switch (op & 0xF8) {
    case 0x08: cp_write(c[1], be32(c + 2)); break;
    case 0x10: need_payload(p, (((uint32_t)c[1] << 8 | c[2]) + 1) * 4); break;
    case 0x20: case 0x28: case 0x30: case 0x38: xf_indexed_load(op & 0xF8, be32(c + 1)); break;
    case 0x40: call_display_list(be32(c + 1), be32(c + 5)); break;
    case 0x60: bp_write(c[1], be32(c + 1) & 0xFFFFFF); break;
    }
}

/* Whole commands read where they lie. The byte loop in parse_bytes below is
 * correct for any split of the stream, but it is what the slow cases need,
 * not what the stream mostly is: it assembled every command a byte at a time,
 * asking cmd_length about each byte -- five times over for a BP write -- and
 * it copied every draw's vertices and every XF load's words into p->payload
 * before acting on them. Display lists are already parsed in place (they
 * average about a kilobyte and nearly all sit inside one 64 KiB page), so for
 * them that copy was the only one, and it was made for every primitive
 * including those exp_drop discards on arrival -- fifteen in sixteen of the
 * map's at its thinnest.
 *
 * When the whole command, payload and all, is inside the bytes at hand, this
 * acts on it there. When it is not -- a command split across two pieces of
 * the ring -- it returns 0 and the byte loop takes over, unchanged.
 *
 * gx_draw_primitive is safe to hand a pointer into the list: it decodes every
 * vertex into s_raw before it returns and keeps nothing, and its readers go
 * through memcpy or single bytes, so an unaligned start costs nothing. The
 * lifetime is no shorter than p->payload's was, which the next draw
 * overwrote. "gx_parse_slow" restores the byte loop for every command. */
static int s_parse_slow = -1;

static uint32_t parse_whole(Parser *p, const uint8_t *data, uint32_t n)
{
    uint8_t op = data[0];
    uint32_t cl = cmd_length(op);
    if (n < cl)
        return 0;
    if (op >= 0x80) {
        uint32_t count = (uint32_t)data[1] << 8 | data[2];
        uint32_t vn = count * gx_vertex_size(op & 7);
        if (op >= 0xC0 || !vn) {               /* as execute(): nothing to draw, step over it */
            p->skip = vn;
            return cl;
        }
        if (n - cl < vn)
            return 0;
        gx_draw_primitive(op, data + cl, count);
        return cl + vn;
    }
    if ((op & 0xF8) == 0x10) {                 /* XF load: count-1(2) addr(2), then words */
        uint32_t words = ((uint32_t)data[1] << 8 | data[2]) + 1;
        if (n - cl < words * 4)
            return 0;
        uint32_t addr = (uint32_t)data[3] << 8 | data[4];
        if (addr < 0x400) g_xf_stats[0]++;
        const uint8_t *w = data + cl;
        for (uint32_t i = 0; i < words; i++)
            xf_write(addr + i, be32(w + i * 4));
        return cl + words * 4;
    }
    /* Everything else is complete in its header. execute() reads p->cmd,
     * so the header is copied there -- at most nine bytes. */
    memcpy(p->cmd, data, cl);
    execute(p);
    return cl;
}

static void parse_bytes(Parser *p, const uint8_t *data, uint32_t n)
{
    if (s_parse_slow < 0)
        s_parse_slow = rt_debug_flag("gx_parse_slow");
    while (n) {
        if (!p->len && !p->skip && !p->payload_need && !s_parse_slow) {
            uint32_t k = parse_whole(p, data, n);
            if (k) {
                data += k;
                n -= k;
                continue;
            }
        }
        if (p->skip) {
            uint32_t k = p->skip < n ? p->skip : n;
            p->skip -= k;
            data += k;
            n -= k;
            continue;
        }
        if (p->payload_need) {
            uint32_t k = p->payload_need - p->payload_len;
            if (k > n)
                k = n;
            memcpy(p->payload + p->payload_len, data, k);
            p->payload_len += k;
            data += k;
            n -= k;
            if (p->payload_len == p->payload_need)
                finish_payload(p);
            continue;
        }
        p->cmd[p->len++] = *data++;
        n--;
        if (p->len >= cmd_length(p->cmd[0])) {
            execute(p);
            p->len = 0;
        }
    }
}

void gx_feed(const uint8_t *data, uint32_t n)
{
    if (s_debug < 0) {
        s_debug = getenv("NSMBW_DEBUG_GX") != NULL;
        gfx_init();
    }
    parse_bytes(&s_main, data, n);
}
