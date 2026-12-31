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

/* ------------------------------------------------------------- registers */

/* What the last command to a register held, in the stream's own byte order. The
 * game sets everything a material uses, every time, and three quarters of those
 * commands only repeat what is there: they are over after one compare
 * (parse_whole). A register whose writes do something has a value in here that
 * no command to it can have: 0, where the low byte would be the register. */
static uint32_t s_bp_seen[256], s_cp_seen[256];

uint32_t g_gx_state_gen, g_gx_xfmem_gen;
uint32_t g_gx_dirty[(GXR_COUNT + 31) / 32];

static void reg_changed(uint32_t r)
{
    g_gx_dirty[r >> 5] |= 1u << (r & 31);
    g_gx_state_gen++;
}

static void cp_write(uint32_t reg, uint32_t raw)
{
    uint32_t v = bswap32(raw), i = reg & 15;
    s_cp_seen[reg] = raw;
    switch (reg >> 4) {
    case 3: case 4:                          /* matrix indices */
        if (!i && *(reg == 0x30 ? &g_gx.cp_matidx_a : &g_gx.cp_matidx_b) != v) {
            *(reg == 0x30 ? &g_gx.cp_matidx_a : &g_gx.cp_matidx_b) = v;
            reg_changed(reg == 0x30 ? GXR_MTX : GXR_MTX + 1);
            g_gx_vtx_dirty |= VD_MTX;
        }
        break;
    case 5: case 6:                          /* what a vertex consists of */
        if (!i && *(reg == 0x50 ? &g_gx.cp_vcd_lo : &g_gx.cp_vcd_hi) != v) {
            *(reg == 0x50 ? &g_gx.cp_vcd_lo : &g_gx.cp_vcd_hi) = v;
            g_gx_vtx_dirty |= VD_FORMAT;
        }
        break;
    case 7: case 8: case 9:                  /* and its formats */
        if (g_gx.cp_vat[(reg - 0x70) >> 4][i & 7] != v) {
            g_gx.cp_vat[(reg - 0x70) >> 4][i & 7] = v;
            g_gx_vtx_dirty |= VD_FORMAT;
        }
        break;
    case 10: case 11: {                      /* arrays: the last four hold matrices */
        uint32_t *at = reg < 0xB0 ? &g_gx.cp_array_base[i] : &g_gx.cp_array_stride[i];
        v &= reg < 0xB0 ? 0x3FFFFFFF : 0xFF;
        if (*at != v) {
            *at = v;
            if (i < 12)
                g_gx_vtx_dirty |= VD_ARRAYS;
        }
        break; }
    }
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
        g_gx.xf_row_gen[addr >> 2]++;
        g_gx_xfmem_gen++;
    }
    else if (addr < 0x1058) {
        uint32_t r = addr - 0x1000;
        if (g_gx.xf_regs[r] == v)
            return;
        g_gx.xf_regs[r] = v;
        /* the viewport is all of them that the vertices' setup does not read */
        g_gx_vtx_dirty |= r < XF_DUALTEX ? VD_CHAN : r >= XF_NUM_TEXGENS || r == XF_DUALTEX ? VD_TEXGEN :
                          r >= XF_PROJECTION ? VD_PROJ : 0;
        reg_changed(GXR_XF + r);
    }
}

/* n words in a row, from a command or from an array of the game's */
static void xf_load(uint32_t addr, const uint8_t *src, uint32_t n)
{
    if (addr + n > 0x1000 || ((uintptr_t)src & 0xFFF) + n * 4 > 0x1000) {
        for (uint32_t i = 0; i < n; i++)
            xf_write(addr + i, gx_be32(src + i * 4));
        return;
    }
    uint32_t *d = &g_gx.xf_mem[addr], *end = d + n, changed = 0;
    for (; d != end; d++, src += 4) {
        uint32_t v = bswap32(RD(uint32_t, src));
        if (*d == v)
            continue;
        *d = v;
        g_gx.xf_row_gen[(uint32_t)(d - g_gx.xf_mem) >> 2]++;
        changed = 1;
    }
    g_gx_xfmem_gen += changed;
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
    xf_load(addr, (const uint8_t *)host_ptr(src | 0x80000000u), size);
}

void gx_indexed_load(uint8_t op, uint32_t v) { xf_indexed_load(op, v); }

static void tlut_load(uint32_t v)
{
    uint32_t src = (g_gx.bp[0x64] & 0xFFFFFF) << 5;
    uint32_t tmem = (v & 0x3FF) << 9;
    uint32_t size = ((v >> 10) & 0x3FF) << 5;
    if (tmem + size > sizeof g_gx.tmem_tlut)
        size = sizeof g_gx.tmem_tlut - tmem;
    guest_read(g_gx.tmem_tlut + tmem, src | 0x80000000u, size);
    gx_texture_invalidate();
    g_gx_state_gen++;
}

static void tev_reg_write(uint32_t reg, uint32_t v)
{
    int idx = (reg - 0xE0) / 2, high = (reg - 0xE0) & 1, konst = (v >> 23) & 1;
    float *dst = konst ? g_gx.tev_konst[idx] : g_gx.tev_reg[idx];
    uint32_t raw = (uint32_t)konst << 3 | (reg & 7);
    int c0, c1;
    if (g_gx.tev_raw[raw] == v)
        return;
    g_gx.tev_raw[raw] = v;
    reg_changed(GXR_TEV + raw);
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

static void bp_write(uint32_t raw)
{
    uint32_t v = bswap32(raw), reg = v >> 24;
    v &= 0xFFFFFF;
    if (reg == 0xFE) {                       /* mask for the next write */
        s_bp_mask = v;
        return;
    }
    uint32_t prev = g_gx.bp[reg];
    if (s_bp_mask != 0xFFFFFF) {
        v = (prev & ~s_bp_mask) | (v & s_bp_mask);
        s_bp_mask = 0xFFFFFF;
    }
    g_gx.bp[reg] = v;
    switch (reg) {
    case 0x45: case 0x47: case 0x48:
        hw_bp_event(reg, v);
        return;
    case BP_COPY_TRIGGER:
        if (v & (1u << 14))
            g_gx_xfb_copies++;
        gfx_efb_copy(v);
        return;
    case 0x65:
        if (v != prev)
            reg_changed(reg);
        tlut_load(v);
        return;
    case 0xE0: case 0xE1: case 0xE2: case 0xE3: case 0xE4: case 0xE5: case 0xE6: case 0xE7:
        tev_reg_write(reg, v);
        return;
    }
    s_bp_seen[reg] = bswap32(reg << 24 | v);
    /* tokens and EFB copy setup are not draw state; neither is a rewrite of
     * the value already there */
    if (v != prev && (reg < 0x45 || reg > 0x53))
        reg_changed(reg);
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

/* One parser per nesting depth, kept between calls. A heavy frame makes 641 of
 * these calls, and with a fresh one each every draw command inside grew the
 * payload buffer again. */
static Parser s_dl_parser[6];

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
    /* Pages of guest memory are not next to each other in the host's. A list
     * over several is read a page at a time, and the parser puts together the
     * command split between two. It used to be copied to the heap first, and
     * dropped if there was no room: on an Old 3DS, whose heap soon has no
     * 31 KiB in one piece, that was the grass of the world 1 map. */
    uint32_t n = 0x10000 - (addr & 0xFFFF);
    if (n > size)
        n = size;
    const uint8_t *src = (const uint8_t *)host_ptr(addr | 0x80000000u);
#ifdef __3DS__
    if (gfx_draw_list(addr, src, size, n))
        return;
#endif
    Parser *dl = &s_dl_parser[s_depth];
    dl->len = 0;                 /* reset the stream state, keep the payload buffer */
    dl->payload_len = 0;
    dl->payload_need = 0;
    dl->skip = 0;
    s_depth++;
    for (;;) {
        parse_bytes(dl, src, n);
        addr += n;
        size -= n;
        if (!size)
            break;
        n = size < 0x10000 ? size : 0x10000;
        src = (const uint8_t *)host_ptr(addr | 0x80000000u);
    }
    s_depth--;
}

/* a command without its payload */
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
#define LONGEST 9

static void check_opcode(uint8_t op)
{
    int valid = op == 0x00 || op == 0x08 || op == 0x10 || op == 0x20 || op == 0x28 || op == 0x30 ||
                op == 0x38 || op == 0x40 || op == 0x48 || op == 0x61 || (op >= 0x80 && op < 0xC0);
    static int bad;
    if (!valid && bad++ < 3)
        rt_log("GX: unknown opcode %02X (depth %d): stream out of sync", op, s_depth);
}

/* the payload of a draw or an XF load: how many bytes */
static uint32_t payload_size(const uint8_t *c)
{
    return c[0] >= 0x80 ? gx_be16(c + 1) * gx_vertex_size(c[0] & 7) : (gx_be16(c + 1) + 1) * 4;
}

static void with_payload(const uint8_t *c, const uint8_t *payload, uint32_t n)
{
    if (c[0] >= 0x80) {
        if (c[0] < 0xC0 && n)
            gx_draw_primitive(c[0], payload, gx_be16(c + 1));
    } else {
        uint32_t addr = gx_be16(c + 3);
        if (addr < 0x400) g_xf_stats[0]++;
        xf_load(addr, payload, n / 4);
    }
}

/* The command at c, read a byte at a time, with `have` bytes of the stream from
 * there on. Its length; 0: the rest of it is still to come. */
static uint32_t execute(const uint8_t *c, uint32_t have)
{
    uint8_t op = c[0];
    uint32_t k = cmd_length(op), n;
    if (have < k)
        return 0;
    if (op >= 0x80 || (op & 0xF8) == 0x10) {
        n = payload_size(c);
        if (have - k < n)
            return 0;
        with_payload(c, c + k, n);
        k += n;
    }
    if (s_debug > 0)
        check_opcode(op);
    switch (op < 0x80 ? op & 0xF8 : 0) {
    case 0x08: cp_write(c[1], bswap32(gx_be32(c + 2))); break;
    case 0x20: case 0x28: case 0x30: case 0x38: xf_indexed_load(op & 0xF8, gx_be32(c + 1)); break;
    case 0x40: call_display_list(gx_be32(c + 1), gx_be32(c + 5)); break;
    case 0x60: bp_write(bswap32(gx_be32(c + 1))); break;
    }
    return k;
}

/* All commands that are whole, in place. A picture is some five thousand of
 * them, most of them repeating the state that is there, and as many zero bytes
 * at the ends of the lists. Where the first one begins that is not whole. */
static const uint8_t *parse_whole(const uint8_t *p, const uint8_t *end)
{
    while (p != end) {
        /* nothing here is read across the end of a page of the host's: gx_be32 */
        const uint8_t *lim = (const uint8_t *)(((uintptr_t)p | 0xFFF) + 1);
        if (lim > end)
            lim = end;
        while (lim - p >= LONGEST && s_bp_mask == 0xFFFFFF) {
            uint32_t op = *p, w;
            while (op == 0x61) {
                w = RD(uint32_t, p + 1);
                p += 5;
                if (s_bp_seen[w & 0xFF] != w) {
                    bp_write(w);
                    break;
                }
                if (lim - p < LONGEST)
                    break;
                op = *p;
            }
            if (op == 0x61)
                continue;
            if (op >= 0x80) {
                uint32_t count = bswap32(RD(uint32_t, p)) >> 8 & 0xFFFF;
                uint32_t n = count * gx_vertex_size(op & 7);
                if ((uint32_t)(end - p) - 3 < n)
                    return p;
                if (op < 0xC0 && n)
                    gx_draw_primitive((uint8_t)op, p + 3, count);
                p += 3 + n;
            } else if (op == 0x10) {
                w = bswap32(RD(uint32_t, p + 1));
                uint32_t n = (w >> 16) + 1, addr = w & 0xFFFF;
                if ((uint32_t)(end - p) - 5 < n * 4)
                    return p;
                if (addr < 0x400) g_xf_stats[0]++;
                xf_load(addr, p + 5, n);
                p += 5 + n * 4;
            } else if (op == 0x08) {
                w = RD(uint32_t, p + 2);
                if (s_cp_seen[p[1]] != w)
                    cp_write(p[1], w);
                p += 6;
            } else if (!op) {
                p++;
                if (!((uintptr_t)p & 3))
                    while (lim - p >= 4 && !RD(uint32_t, p))
                        p += 4;
            } else {
                uint32_t k = execute(p, (uint32_t)(end - p));
                if (!k)
                    return p;
                p += k;
            }
        }
        if (p == end)
            break;
        uint32_t k = execute(p, (uint32_t)(end - p));
        if (!k)
            break;
        p += k;
    }
    return p;
}

/* A command that one piece of the stream ends in and the next goes on with */
static const uint8_t *parse_split(Parser *p, const uint8_t *data, const uint8_t *end)
{
    uint32_t n = (uint32_t)(end - data), k;
    if (p->skip) {
        k = p->skip < n ? p->skip : n;
        p->skip -= k;
        return data + k;
    }
    if (!p->payload_need) {                     /* what comes before a payload */
        if (!p->len)
            p->cmd[p->len++] = *data++;
        uint8_t op = p->cmd[0];
        k = cmd_length(op);
        while (p->len < k && data != end)
            p->cmd[p->len++] = *data++;
        if (p->len < k)
            return data;
        p->len = 0;
        if (op < 0x80 && (op & 0xF8) != 0x10) {
            execute(p->cmd, k);
            return data;
        }
        p->payload_len = 0;
        p->payload_need = payload_size(p->cmd);
        if (op >= 0xC0) {
            p->skip = p->payload_need;
            p->payload_need = 0;
        }
        return data;
    }
    k = p->payload_need - p->payload_len;
    if (k <= n && !p->payload_len) {            /* all there: use it in place */
        p->payload_need = 0;
        with_payload(p->cmd, data, k);
        return data + k;
    }
    if (p->payload_need > p->payload_cap) {
        free(p->payload);                       /* nothing in it yet */
        p->payload_cap = p->payload_need + 4096;
        p->payload = malloc(p->payload_cap);
        if (!p->payload) {
            static int told;
            if (!told++)
                rt_log("GX: no memory for %lu bytes of a command, skipped", (unsigned long)p->payload_need);
            p->payload_cap = 0;
            p->skip = p->payload_need;
            p->payload_need = 0;
            return data;
        }
    }
    if (k > n)
        k = n;
    memcpy(p->payload + p->payload_len, data, k);
    p->payload_len += k;
    if (p->payload_len == p->payload_need) {
        n = p->payload_need;
        p->payload_need = 0;
        with_payload(p->cmd, p->payload, n);
    }
    return data + k;
}

static void parse_bytes(Parser *p, const uint8_t *data, uint32_t n)
{
    const uint8_t *end = data + n;
    for (;;) {
        if (!(p->len | p->payload_need | p->skip))
            data = parse_whole(data, end);
        if (data == end)
            return;
        data = parse_split(p, data, end);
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
