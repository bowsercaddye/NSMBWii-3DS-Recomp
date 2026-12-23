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

#ifdef __3DS__
/* ------------------------------------------------- retained display lists
 * The game's models are display lists that never change: on the world map 122
 * lists hold all 10,800 primitives, and list bytes and vertex arrays alike are
 * identical from frame to frame. (An earlier measurement put it at 54% of
 * primitives and closed this idea; it was wrong.) Decoding them again every
 * frame was most of the renderer's time, and thinning the map to a fraction
 * of its triangles was how the frame rate survived it.
 *
 * So a list of draws seen twice with the same bytes is decoded once into GPU
 * vertices and kept. The vertices are in model space and the matrices are
 * uniforms, so a moving object or camera changes nothing in them. After that
 * the list costs one state setup and one draw call, whatever its size.
 *
 * Kept lists may hold draws and indexed XF loads (skinned models load their
 * matrices between draws); anything else sends a list down the parser. What a
 * vertex was made from is the list, the arrays it indexes and the state in
 * RLFormat. State is compared exactly. Memory is checked by sample once a
 * frame and in full every sixteenth, staggered, as textures are: the CPU
 * animating a mesh rewrites all of it, which no sample misses. A list that
 * fails is dropped and left to the parser for a while, longer each time.
 *
 * "no_rlist" turns the whole thing off; "no_rl_cull" draws kept lists that lie
 * outside the view too. */
#define RL_SETS 256
#define RL_WAYS 4
#define RL_ARRAYS 13
enum { RL_FREE, RL_SEEN, RL_READY, RL_BAD };

typedef struct {
    uint8_t state, strikes;
    uint32_t addr, size, cpkey;
    uint32_t hash, sample;       /* of the bytes behind it, in full and sampled */
    uint32_t used, checked;      /* frames */
    uint32_t retry;              /* BAD: frame to try again */
    struct { uint32_t addr, len; } mem[RL_ARRAYS];
    uint32_t nmem;
    RLMesh mesh;
} RList;

static RList *s_rl;
static int s_rl_on = -1, s_rl_cull = 1;
static uint32_t s_rl_built_frame, s_rl_built_prims;
/* drawn, prims drawn, culled, prims culled, built, changed, refused, no room */
static uint32_t s_rl_stat[8];

static int rl_mem_ok(uint32_t addr, uint32_t len)
{
    addr &= 0x3FFFFFFF;
    return len <= 0x800000 && ((addr < 0x01800000 && addr + len <= 0x01800000) ||
                               (addr >= 0x10000000 && addr + len <= 0x14000000));
}

static uint32_t rl_hash(uint32_t h, const uint8_t *p, uint32_t n)
{
    uint32_t w;
    for (; n >= 4; n -= 4, p += 4) {
        memcpy(&w, p, 4);
        h = (h ^ w) * 16777619u;
        h ^= h >> 17;
    }
    while (n--)
        h = (h ^ *p++) * 16777619u;
    return h;
}

/* eight 32-byte slices, first and last bytes included */
static uint32_t rl_sample(uint32_t h, const uint8_t *p, uint32_t n)
{
    if (n <= 512)
        return rl_hash(h, p, n);
    uint32_t step = ((n - 32) / 7) & ~3u;
    for (int i = 0; i < 7; i++)
        h = rl_hash(h, p + step * (uint32_t)i, 32);
    return rl_hash(h, p + n - 32, 32);
}

static uint32_t rl_mem_hash(const RList *e, int full)
{
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < e->nmem; i++) {
        const uint8_t *p = (const uint8_t *)host_ptr(e->mem[i].addr | 0x80000000u);
        h = full ? rl_hash(h, p, e->mem[i].len) : rl_sample(h, p, e->mem[i].len);
    }
    return h;
}

/* the vertex format, and the base and stride of each array it indexes */
static uint32_t rl_cpkey(void)
{
    static uint32_t gen, fmt;
    if (gen != g_gx_vfmt_gen) {
        gen = g_gx_vfmt_gen;
        fmt = rl_hash(2166136261u, (const uint8_t *)g_gx.cp_vat, sizeof g_gx.cp_vat);
        fmt = (fmt ^ g_gx.cp_vcd_lo) * 16777619u;
        fmt = (fmt ^ g_gx.cp_vcd_hi) * 16777619u;
    }
    uint32_t h = fmt;
    for (int a = 0; a < 12; a++) {
        uint32_t t = a < 4 ? BITS(g_gx.cp_vcd_lo, 9 + 2 * a, 2) : BITS(g_gx.cp_vcd_hi, 2 * (a - 4), 2);
        if (t >= 2) {
            h = (h ^ g_gx.cp_array_base[a]) * 16777619u;
            h = (h ^ g_gx.cp_array_stride[a] ^ (uint32_t)a << 8) * 16777619u;
        }
    }
    return h;
}

static void rl_fail(RList *e)
{
    gfx_rl_free(&e->mesh);
    if (e->strikes < 6)
        e->strikes++;
    e->state = RL_BAD;
    e->retry = g_progress + (16u << e->strikes);
}

/* Decode a list into e->mesh. The state gfx_rl_setup read is current.
 * 1 built, 0 cannot be kept, -1 no memory now. */
static int rl_build(RList *e, const uint8_t *src, const RLFormat *f)
{
    uint32_t lo[16], hi[16], pos = 0, run = 0;
    int in_run = 1;
    for (int a = 0; a < 16; a++) { lo[a] = ~0u; hi[a] = 0; }
    gfx_rl_build_begin();
    while (pos < e->size) {
        uint8_t op = src[pos];
        if (op == 0) { pos++; continue; }
        if (op >= 0x20 && op < 0x40 && !(op & 7)) {
            if (pos + 5 > e->size)
                return 0;
            if (!in_run) { run = pos; in_run = 1; }
            pos += 5;
            continue;
        }
        if (op < 0x80 || op >= 0xC0 || pos + 3 > e->size)
            return 0;
        uint32_t count = (uint32_t)src[pos + 1] << 8 | src[pos + 2];
        uint32_t n = count * gx_vertex_size(op & 7);
        if (pos + 3 + n > e->size)
            return 0;
        if (in_run) {
            gfx_rl_build_part(run, pos - run);
            in_run = 0;
        }
        const GXRawVertex *v;
        const uint32_t *idx;
        uint32_t nidx;
        int per;
        if (n && gx_decode_primitive(op, src + pos + 3, count, &v, &idx, &nidx, &per)) {
            if (!gfx_rl_build_prim(v, count, idx, nidx, per))
                return 0;
            gx_array_ranges(op & 7, src + pos + 3, count, lo, hi);
        }
        pos += 3 + n;
    }
    if (in_run && run)                       /* loads after the last draw */
        gfx_rl_build_part(run, pos - run);
    e->mem[0].addr = e->addr;
    e->mem[0].len = e->size;
    e->nmem = 1;
    for (int a = 0; a < 12; a++) {
        if (hi[a] <= lo[a])
            continue;
        uint32_t base = g_gx.cp_array_base[a] + lo[a];
        if (!rl_mem_ok(base, hi[a] - lo[a]))
            return 0;
        e->mem[e->nmem].addr = base;
        e->mem[e->nmem++].len = hi[a] - lo[a];
    }
    int r = gfx_rl_build_end(&e->mesh, f);
    if (r <= 0)
        return r;
    e->hash = rl_mem_hash(e, 1);
    e->sample = rl_mem_hash(e, 0);
    e->checked = g_progress;
    e->state = RL_READY;
    s_rl_built_prims += e->mesh.nprims;
    s_rl_stat[4]++;
    return 1;
}

/* the indexed XF loads in a stretch of a list; 1 if a post matrix was loaded */
static int rl_run_loads(const uint8_t *p, uint32_t n)
{
    int post = 0;
    while (n) {
        if (n < 5 || p[0] == 0) { p++; n--; continue; }
        uint32_t v = be32(p + 1);
        xf_indexed_load(p[0] & 0xF8, v);
        post |= (v & 0xFFF) + ((v >> 12) & 15) >= 0x500;
        p += 5;
        n -= 5;
    }
    return post;
}

/* the mesh nothing has drawn for longest, if that is half a second or so */
static void rl_evict_one(void)
{
    RList *old = NULL;
    for (int i = 0; i < RL_SETS * RL_WAYS; i++)
        if (s_rl[i].state == RL_READY && g_progress - s_rl[i].used > 10 && (!old || s_rl[i].used < old->used))
            old = &s_rl[i];
    if (old) {
        gfx_rl_free(&old->mesh);
        old->state = RL_FREE;
    }
}

static int rlist_try(uint32_t addr, uint32_t size);

/* Draws a READY entry's mesh, or its twin for the material now set. */
static int rl_draw(RList *set, RList *e, const uint8_t *src)
{
    RLFormat f;
    if (!gfx_rl_setup(&f)) {
        s_rl_stat[6]++;
        rl_fail(e);
        return 0;
    }
    if (memcmp(&f, &e->mesh.fmt, sizeof f)) {
        /* the same shape under another material: keep one mesh for each */
        RList *m = NULL, *w = NULL;
        for (int i = 0; i < RL_WAYS; i++) {
            RList *c = &set[i];
            if (c->state == RL_READY && c->addr == e->addr && c->size == e->size && c->cpkey == e->cpkey &&
                !memcmp(&f, &c->mesh.fmt, sizeof f)) { m = c; break; }
            if (c->state == RL_FREE || g_progress - c->used > 30)
                w = c;
        }
        if (!m) {
            if (!w) {
                s_rl_stat[6]++;
                return 0;
            }
            gfx_rl_free(&w->mesh);
            memset(w, 0, sizeof *w);
            w->addr = e->addr;
            w->size = e->size;
            w->cpkey = e->cpkey;
            if (rl_build(w, src, &f) <= 0) {
                memset(w, 0, sizeof *w);
                s_rl_stat[6]++;
                return 0;
            }
            m = w;
        } else if (m->checked != g_progress) {
            m->checked = g_progress;
            if (rl_mem_hash(m, 0) != m->sample) {
                s_rl_stat[5]++;
                rl_fail(m);
                return 0;
            }
        }
        e = m;
        e->used = g_progress;
    }
    gfx_rl_uniforms();
    for (uint32_t i = 0; i < e->mesh.nparts; i++) {
        const RLPart *p = &e->mesh.parts[i];
        if (p->cmd_len && rl_run_loads(src + p->cmd_off, p->cmd_len))
            gfx_rl_uniforms();
        gfx_rl_draw_part(&e->mesh, p);
    }
    gfx_rl_done(&e->mesh);
    g_gfx_prims_seen += e->mesh.nprims;
    s_rl_stat[0]++;
    s_rl_stat[1] += e->mesh.nprims;
    return 1;
}

/* 1: the list has been dealt with, 0: parse it */
static int rlist_try(uint32_t addr, uint32_t size)
{
    if (s_rl_on < 0) {
        s_rl_on = !rt_debug_flag("no_rlist") && !rt_debug_flag("gx_skip_all") && !rt_debug_flag("gx_no_submit");
        s_rl_cull = !rt_debug_flag("no_rl_cull");
        s_rl = calloc(RL_SETS * RL_WAYS, sizeof *s_rl);
        if (!s_rl)
            s_rl_on = 0;
        rt_log("GX: retained display lists %s", s_rl_on ? "on" : "off");
    }
    if (!s_rl_on || size < 8 || !rl_mem_ok(addr, size))
        return 0;
    const uint8_t *src = (const uint8_t *)host_ptr(addr | 0x80000000u);
    if (!((src[0] >= 0x80 && src[0] < 0xC0) || (src[0] >= 0x20 && src[0] < 0x40)))
        return 0;                            /* material lists set registers */
    if (g_gfx_keep == 0 && g_gx.xf_regs[XF_PROJECTION + 6] == 0)
        return 0;                            /* map_2d: dropped by the parser */
    uint32_t key = rl_cpkey();
    uint32_t h = (addr >> 5) * 2654435761u ^ key;
    RList *set = &s_rl[((h ^ h >> 15) % RL_SETS) * RL_WAYS], *e = NULL, *seen = NULL;
    for (int i = 0; i < RL_WAYS; i++) {
        RList *c = &set[i];
        if (c->state == RL_FREE || c->addr != addr || c->size != size || c->cpkey != key)
            continue;
        if (c->state == RL_READY) { e = c; break; }
        seen = c;
    }
    if (!e && !seen) {
        /* new here: takes the oldest way nothing drew lately, or is not kept */
        RList *w = NULL;
        for (int i = 0; i < RL_WAYS; i++) {
            if (set[i].state == RL_FREE) { w = &set[i]; break; }
            if (g_progress - set[i].used > 30 && (!w || set[i].used < w->used))
                w = &set[i];
        }
        if (!w)
            return 0;
        gfx_rl_free(&w->mesh);
        memset(w, 0, sizeof *w);
        w->state = RL_SEEN;
        w->addr = addr;
        w->size = size;
        w->cpkey = key;
        w->used = g_progress;
        w->hash = rl_hash(2166136261u, src, size);
        return 0;
    }
    if (!e) {
        e = seen;
        if (e->used == g_progress || g_gfx_skip_frame)
            return 0;
        e->used = g_progress;
        if (e->state == RL_BAD) {
            if ((int32_t)(g_progress - e->retry) < 0)
                return 0;
            e->state = RL_SEEN;
            e->hash = rl_hash(2166136261u, src, size);
            return 0;
        }
        /* a scene's lists are spread over a few frames, not built in one */
        if (s_rl_built_frame != g_progress) {
            s_rl_built_frame = g_progress;
            s_rl_built_prims = 0;
        }
        if (s_rl_built_prims >= 800)
            return 0;
        uint32_t now = rl_hash(2166136261u, src, size);
        if (now != e->hash) {
            e->hash = now;
            return 0;
        }
        RLFormat f;
        int r = gfx_rl_setup(&f) ? rl_build(e, src, &f) : 0;
        if (r < 0) {
            s_rl_stat[7]++;
            rl_evict_one();
            return 0;
        }
        if (!r) {
            s_rl_stat[6]++;
            rl_fail(e);
            return 0;
        }
    }
    /* still what the guest has in memory? */
    if (e->checked != g_progress) {
        e->checked = g_progress;
        int full = ((g_progress + (uint32_t)(e - s_rl)) & 15) == 0;
        if (full ? rl_mem_hash(e, 1) != e->hash : rl_mem_hash(e, 0) != e->sample) {
            s_rl_stat[5]++;
            rl_fail(e);
            return 0;
        }
    }
    e->used = g_progress;
    if (g_gfx_skip_frame) {                  /* not drawn, but its matrices are loaded */
        g_gfx_prims_seen += e->mesh.nprims;
        for (uint32_t i = 0; i < e->mesh.nparts; i++)
            rl_run_loads(src + e->mesh.parts[i].cmd_off, e->mesh.parts[i].cmd_len);
        return 1;
    }
    if (s_rl_cull && gfx_rl_outside(&e->mesh)) {
        g_gfx_prims_seen += e->mesh.nprims;
        s_rl_stat[2]++;
        s_rl_stat[3] += e->mesh.nprims;
        return 1;
    }
    return rl_draw(set, e, src);
}

void gx_rlist_report(uint32_t nf)
{
    extern uint32_t g_rl_bytes;
    if (s_rl_on <= 0)
        return;
    rt_log("[rl] per frame: %lu lists retained (%lu primitives), %lu outside the view (%lu primitives); "
           "in all %lu built, %lu changed, %lu refused, %lu without room; %lu KiB",
           (unsigned long)(s_rl_stat[0] / nf), (unsigned long)(s_rl_stat[1] / nf),
           (unsigned long)(s_rl_stat[2] / nf), (unsigned long)(s_rl_stat[3] / nf),
           (unsigned long)s_rl_stat[4], (unsigned long)s_rl_stat[5], (unsigned long)s_rl_stat[6],
           (unsigned long)s_rl_stat[7], (unsigned long)(g_rl_bytes >> 10));
    memset(s_rl_stat, 0, sizeof s_rl_stat);
}
#endif

static void call_display_list(uint32_t addr, uint32_t size)
{
    dlp_note(addr, size);
#ifdef __3DS__
    if (rlist_try(addr, size))
        return;
#endif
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
