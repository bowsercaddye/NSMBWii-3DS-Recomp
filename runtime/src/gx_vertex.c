/* GX vertex pipeline on the CPU: vertex loader (VCD/VAT, direct and indexed
 * attributes), transform (XF matrices), lighting (color channels) and texture
 * coordinate generation, then primitive assembly into triangle lists. */
#include <math.h>
#include <stdlib.h>
#include "runtime.h"
#include "gx_state.h"

typedef GXRawVertex RawVertex;

static inline float xf(uint32_t addr) { return g_gx.xf_memf[addr & 0xFFF]; }
static float xfr(uint32_t reg) { return gx_xf_float(g_gx.xf_regs[reg]); }

/* ---------------------------------------------------------------- loader */

static uint32_t comp_size(uint32_t fmt) { return fmt <= 1 ? 1 : fmt <= 3 ? 2 : 4; }

static uint32_t color_size(uint32_t fmt)
{
    static const uint8_t sz[8] = {2, 3, 4, 2, 3, 4, 4, 4};
    return sz[fmt & 7];
}

typedef struct { uint32_t cnt, fmt, frac; } TexFmt;

static TexFmt tex_fmt(int vat, int i)
{
    uint32_t a = g_gx.cp_vat[0][vat], b = g_gx.cp_vat[1][vat], c = g_gx.cp_vat[2][vat];
    switch (i) {
    case 0: return (TexFmt){BITS(a, 21, 1), BITS(a, 22, 3), BITS(a, 25, 5)};
    case 1: return (TexFmt){BITS(b, 0, 1), BITS(b, 1, 3), BITS(b, 4, 5)};
    case 2: return (TexFmt){BITS(b, 9, 1), BITS(b, 10, 3), BITS(b, 13, 5)};
    case 3: return (TexFmt){BITS(b, 18, 1), BITS(b, 19, 3), BITS(b, 22, 5)};
    case 4: return (TexFmt){BITS(b, 27, 1), BITS(b, 28, 3), BITS(c, 0, 5)};
    case 5: return (TexFmt){BITS(c, 5, 1), BITS(c, 6, 3), BITS(c, 9, 5)};
    case 6: return (TexFmt){BITS(c, 14, 1), BITS(c, 15, 3), BITS(c, 18, 5)};
    default: return (TexFmt){BITS(c, 23, 1), BITS(c, 24, 3), BITS(c, 27, 5)};
    }
}

static uint32_t compute_vertex_size(int vat)
{
    uint32_t a = g_gx.cp_vat[0][vat], lo = g_gx.cp_vcd_lo, hi = g_gx.cp_vcd_hi;
    uint32_t size = 0, t;
    for (int i = 0; i < 9; i++)
        size += (lo >> i) & 1;
    t = BITS(lo, 9, 2);
    if (t == 1) size += (BITS(a, 0, 1) ? 3 : 2) * comp_size(BITS(a, 1, 3));
    else if (t) size += t - 1;
    t = BITS(lo, 11, 2);
    if (t == 1) size += (BITS(a, 9, 1) ? 9 : 3) * comp_size(BITS(a, 10, 3));
    else if (t) size += (t - 1) * (BITS(a, 9, 1) && BITS(a, 31, 1) ? 3 : 1);
    for (int i = 0; i < 2; i++) {
        t = BITS(lo, 13 + 2 * i, 2);
        if (t == 1) size += color_size(BITS(a, 14 + 4 * i, 3));
        else if (t) size += t - 1;
    }
    for (int i = 0; i < 8; i++) {
        t = BITS(hi, 2 * i, 2);
        TexFmt f = tex_fmt(vat, i);
        if (t == 1) size += (f.cnt ? 2 : 1) * comp_size(f.fmt);
        else if (t) size += t - 1;
    }
    return size;
}

/* one reader per component format: the format is fixed per vertex layout,
 * so the switch on it is decided once, not for every component */
typedef void (*CompReader)(const uint8_t *p, float scale, int n, float *out);

static void rd_u8(const uint8_t *p, float scale, int n, float *out)
{
    for (int i = 0; i < n; i++)
        out[i] = p[i] * scale;
}

static void rd_s8(const uint8_t *p, float scale, int n, float *out)
{
    for (int i = 0; i < n; i++)
        out[i] = (int8_t)p[i] * scale;
}

/* Big-endian values are swapped with REV/REV16 rather than assembled a byte
 * at a time. Per frame this path runs about 91,000 times for the position
 * (85% of them f32, so twelve byte loads and six shift-or pairs each) and
 * again for the normal and texcoord (96% and 75% s16). memcpy is how you ask
 * GCC for a possibly-unaligned load: on this target it becomes one LDR plus
 * one REV, and where it cannot, it falls back to the byte loads this
 * replaced -- never worse. The arithmetic is unchanged. */
static void rd_u16(const uint8_t *p, float scale, int n, float *out)
{
    for (int i = 0; i < n; i++) {
        uint16_t h;
        memcpy(&h, p + 2 * i, 2);
        out[i] = __builtin_bswap16(h) * scale;
    }
}

static void rd_s16(const uint8_t *p, float scale, int n, float *out)
{
    for (int i = 0; i < n; i++) {
        uint16_t h;
        memcpy(&h, p + 2 * i, 2);
        out[i] = (int16_t)__builtin_bswap16(h) * scale;
    }
}

static void rd_f32(const uint8_t *p, float scale, int n, float *out)
{
    (void)scale;
    for (int i = 0; i < n; i++) {
        uint32_t w;
        memcpy(&w, p + 4 * i, 4);
        out[i] = gx_xf_float(__builtin_bswap32(w));
    }
}

/* The byte-at-a-time originals, kept so a single build can measure both ways
 * on identical content. Comparing two builds could not: a faster one reaches a
 * different part of the self-playing demo, and even aligning on the guest
 * frame counter does not help, because the intro auto-advance keys off
 * presented frames and so takes a different path. Select with the
 * sdmc:/3ds/nsmbw/no_rev_read flag. */
static void rd_u16_bytewise(const uint8_t *p, float scale, int n, float *out)
{
    for (int i = 0; i < n; i++)
        out[i] = (uint16_t)(p[2 * i] << 8 | p[2 * i + 1]) * scale;
}

static void rd_s16_bytewise(const uint8_t *p, float scale, int n, float *out)
{
    for (int i = 0; i < n; i++)
        out[i] = (int16_t)(p[2 * i] << 8 | p[2 * i + 1]) * scale;
}

static void rd_f32_bytewise(const uint8_t *p, float scale, int n, float *out)
{
    (void)scale;
    for (int i = 0; i < n; i++)
        out[i] = gx_xf_float((uint32_t)p[4 * i] << 24 | p[4 * i + 1] << 16 | p[4 * i + 2] << 8 | p[4 * i + 3]);
}

static const CompReader k_readers_rev[8] = {rd_u8, rd_s8, rd_u16, rd_s16, rd_f32, rd_f32, rd_f32, rd_f32};
static const CompReader k_readers_slow[8] = {rd_u8, rd_s8, rd_u16_bytewise, rd_s16_bytewise,
                                             rd_f32_bytewise, rd_f32_bytewise,
                                             rd_f32_bytewise, rd_f32_bytewise};
static const CompReader *k_readers = k_readers_rev;

/* 4/5/6-bit channels to bytes (exact: v * 255 / max, truncated) and bytes to
 * floats: the ARM11 has no integer divide */
static uint8_t s_c4[16], s_c5[32], s_c6[64];
static float s_f255[256];

static void color_tables(void)
{
    for (int i = 0; i < 16; i++) s_c4[i] = (uint8_t)(i * 17);
    for (int i = 0; i < 32; i++) s_c5[i] = (uint8_t)(i * 255 / 31);
    for (int i = 0; i < 64; i++) s_c6[i] = (uint8_t)(i * 255 / 63);
    for (int i = 0; i < 256; i++) s_f255[i] = i / 255.0f;
}

static void read_color(const uint8_t *p, uint32_t fmt, uint8_t *c, float *out)
{
    switch (fmt) {
    case 0: { uint32_t v = p[0] << 8 | p[1];
              c[0] = s_c5[v >> 11]; c[1] = s_c6[(v >> 5) & 63]; c[2] = s_c5[v & 31]; c[3] = 255; break; }
    case 1: case 2: c[0] = p[0]; c[1] = p[1]; c[2] = p[2]; c[3] = 255; break;
    case 3: { uint32_t v = p[0] << 8 | p[1];
              c[0] = s_c4[v >> 12]; c[1] = s_c4[(v >> 8) & 15]; c[2] = s_c4[(v >> 4) & 15]; c[3] = s_c4[v & 15]; break; }
    case 4: { uint32_t v = (uint32_t)p[0] << 16 | p[1] << 8 | p[2];
              c[0] = s_c6[v >> 18]; c[1] = s_c6[(v >> 12) & 63]; c[2] = s_c6[(v >> 6) & 63]; c[3] = s_c6[v & 63]; break; }
    default: c[0] = p[0]; c[1] = p[1]; c[2] = p[2]; c[3] = p[3]; break;
    }
    out[0] = s_f255[c[0]]; out[1] = s_f255[c[1]]; out[2] = s_f255[c[2]]; out[3] = s_f255[c[3]];
}


/* --------------------------------------------------------- per-draw setup
 * Vertex layout (CP) and transform state (XF regs) only change on register
 * writes, which set g_gx_vtx_dirty; everything derived from them is decoded
 * once here instead of for every vertex. */

typedef struct {
    uint8_t type, fmt, n, array;     /* type: 0 none, 1 direct, 2 index8, 3 index16 */
    uint32_t size;
    float scale;
    CompReader rd;
} Attr;

typedef struct {
    int valid, nrm_idx3;
    uint32_t pnmtx_direct, texmtx_direct;   /* bit i: texmtx index i in the stream */
    Attr pos, nrm, col[2], tex[8];
    uint32_t ntex;                          /* last tex attribute present + 1 */
    uint32_t vsize;                         /* bytes per vertex in the stream */
    /* Host base and stride of each CP vertex array. An indexed attribute used
     * to pay a page-table lookup per attribute per vertex; MEM1 and MEM2 are
     * each contiguous on the host (attr_ptr already relies on that to read in
     * place), so one lookup per array per draw is enough. Safe to cache here
     * because cp_write sets g_gx_vtx_dirty on every CP write, array base and
     * stride included, which invalidates every plan. */
    const uint8_t *abase[16];
    uint32_t astride[16];
} VtxPlan;

static VtxPlan s_vplan[8];

static int s_vtx_stats;   /* declared here: attr_ptr below gates a counter on it */

/* pointer to attribute data: direct (in the stream) or indexed (array) */
static const uint8_t *attr_ptr(const VtxPlan *pl, uint32_t type, const uint8_t **cur,
                               int array, uint32_t size)
{
    if (type == 1) {
        const uint8_t *p = *cur;
        *cur += size;
        return p;
    }
    uint32_t index;
    if (type == 2) {
        index = **cur;
        *cur += 1;
    } else {
        index = (*cur)[0] << 8 | (*cur)[1];
        *cur += 2;
    }
    /* Feeds g_vtx_stats[23] (how often the attributes of one vertex share an
     * index) and nothing else, so it is worth nothing unless vtx_stats asked
     * for it -- and this is the hottest line in the renderer: three or four
     * indexed attributes for each of 25,788 vertices is about 90,000 stores to
     * a global every frame. */
    if (s_vtx_stats > 0)
        g_last_index[array & 15] = index;
    /* MEM1/MEM2 are contiguous on the host: read the attribute in place, off
     * the base this draw resolved once (see VtxPlan::abase). */
    return pl->abase[array] + index * pl->astride[array];
}
int g_gx_vtx_dirty = 1;

static struct {
    float P[6];
    int persp, nchan, ngen, dual, need_normal;
    uint32_t cc[2][2];                      /* [channel][color, alpha] control */
    float mat[2][4], amb[2][4];
    uint32_t gen[8], post[8];
    uint32_t pnmtx, texmtx[8];              /* defaults from CP matidx */
    uint32_t src_tex;                       /* bit i: raw tex coord i is read */
    uint32_t src_col;                       /* bit i: colour slot i is read */
    int src_nrm;                            /* any of nrm[0..2] is read */
    int narrow;                             /* skip loading what nothing reads */
} s_xp;

/* What the per-vertex work actually consists of, to aim optimisation at the
 * real distribution instead of a guess. [0] vertices, [1] texgens, [2] colour
 * channels, [3] texcoord attributes, [4] present pos/nrm/col attributes,
 * [5] vertices with a normal, [6] vertices with a direct texmtx, [7] with an
 * index16 position. [8..12] position component format (u8, s8, u16, s16,
 * f32), [13..17] the same for the normal, [18..22] for texcoord 0.
 * vertex in the [vtx] log line. Only counted with sdmc:/3ds/nsmbw/vtx_stats. */
uint32_t g_vtx_stats[24];
/* The index each CP array was read with for the current vertex. GX indexes
 * every attribute separately; the PICA fetches them all with one shared
 * index. Where the game happens to use the same index for position, normal
 * and texcoord, the GPU could read its arrays directly and the per-vertex
 * rebuild on the CPU would be unnecessary -- so measure how often it does. */
uint32_t g_last_index[16];

static void unpack_rgba(uint32_t c, float *out);

static void set_attr(Attr *at, uint32_t type, uint32_t fmt, int n, float scale, int array)
{
    at->type = (uint8_t)type;
    at->fmt = (uint8_t)fmt;
    at->n = (uint8_t)n;
    at->array = (uint8_t)array;
    at->scale = scale;
    at->size = n * comp_size(fmt);
    at->rd = k_readers[fmt & 7];
}

static void build_vplan(int vat)
{
    if (!s_c4[1])
        color_tables();
    VtxPlan *pl = &s_vplan[vat];
    uint32_t a = g_gx.cp_vat[0][vat], lo = g_gx.cp_vcd_lo, hi = g_gx.cp_vcd_hi;
    memset(pl, 0, sizeof *pl);
    for (int i = 0; i < 16; i++) {
        pl->abase[i] = (const uint8_t *)host_ptr(g_gx.cp_array_base[i] | 0x80000000u);
        pl->astride[i] = g_gx.cp_array_stride[i];
    }
    pl->pnmtx_direct = lo & 1;
    pl->texmtx_direct = (lo >> 1) & 0xFF;
    set_attr(&pl->pos, BITS(lo, 9, 2), BITS(a, 1, 3), BITS(a, 0, 1) ? 3 : 2,
             1.0f / (1 << BITS(a, 4, 5)), 0);
    {
        uint32_t t = BITS(lo, 11, 2), fmt = BITS(a, 10, 3);
        int nbt = BITS(a, 9, 1);
        float scale = fmt <= 1 ? 1.0f / 64 : fmt <= 3 ? 1.0f / 16384 : 1.0f;
        pl->nrm_idx3 = nbt && BITS(a, 31, 1) && t != 1;
        set_attr(&pl->nrm, t, fmt, pl->nrm_idx3 ? 3 : nbt ? 9 : 3, scale, 1);
    }
    for (int i = 0; i < 2; i++) {
        Attr *at = &pl->col[i];
        at->type = (uint8_t)BITS(lo, 13 + 2 * i, 2);
        at->fmt = (uint8_t)BITS(a, 14 + 4 * i, 3);
        at->array = (uint8_t)(2 + i);
        at->size = color_size(at->fmt);
    }
    for (int i = 0; i < 8; i++) {
        TexFmt f = tex_fmt(vat, i);
        set_attr(&pl->tex[i], BITS(hi, 2 * i, 2), f.fmt, f.cnt ? 2 : 1, 1.0f / (1 << f.frac), 4 + i);
        if (pl->tex[i].type)
            pl->ntex = i + 1;
    }
    pl->vsize = compute_vertex_size(vat);
    pl->valid = 1;
}

#ifdef __3DS__
static int narrow_load(void)
{
    static int v = -1;
    if (v < 0)
        v = !rt_debug_flag("no_narrow_load");
    return v;
}
#endif

static void setup_xf(void)
{
    static int nolight = -1;
    if (nolight < 0)
        nolight = getenv("NSMBW_NOLIGHT") != NULL;
    for (int i = 0; i < 6; i++)
        s_xp.P[i] = xfr(XF_PROJECTION + i);
    s_xp.persp = g_gx.xf_regs[XF_PROJECTION + 6] == 0;
    s_xp.nchan = g_gx.xf_regs[XF_NUM_COLORS] & 3;
    if (s_xp.nchan > 2)
        s_xp.nchan = 2;
    s_xp.need_normal = 0;
    for (int ch = 0; ch < 2; ch++) {
        s_xp.cc[ch][0] = g_gx.xf_regs[XF_COLOR0_CNTRL + ch];
        s_xp.cc[ch][1] = g_gx.xf_regs[XF_ALPHA0_CNTRL + ch];
        if (nolight) {
            s_xp.cc[ch][0] &= ~2u;
            s_xp.cc[ch][1] &= ~2u;
        }
        unpack_rgba(g_gx.xf_regs[XF_MATERIAL0 + ch], s_xp.mat[ch]);
        unpack_rgba(g_gx.xf_regs[XF_AMBIENT0 + ch], s_xp.amb[ch]);
        if (ch < s_xp.nchan && ((s_xp.cc[ch][0] | s_xp.cc[ch][1]) & 2))
            s_xp.need_normal = 1;
    }
    s_xp.ngen = g_gx.xf_regs[XF_NUM_TEXGENS] & 15;
    if (s_xp.ngen > 8)
        s_xp.ngen = 8;
    s_xp.dual = g_gx.xf_regs[XF_DUALTEX] & 1;
    for (int i = 0; i < 8; i++) {
        s_xp.gen[i] = g_gx.xf_regs[XF_TEXGEN0 + i];
        s_xp.post[i] = g_gx.xf_regs[XF_POSTMTX0 + i];
    }
    s_xp.pnmtx = BITS(g_gx.cp_matidx_a, 0, 6);
    for (int i = 0; i < 4; i++)
        s_xp.texmtx[i] = BITS(g_gx.cp_matidx_a, 6 + 6 * i, 6);
    for (int i = 0; i < 4; i++)
        s_xp.texmtx[4 + i] = BITS(g_gx.cp_matidx_b, 6 * i, 6);

    /* What a backend will actually read of a loaded vertex. Only a regular
     * texgen reads a raw source; emboss and color texgens read outputs that
     * transform() (CPU) or the vertex shader (GPU) computes. Clearing the tex
     * slots and the normal that nothing reads is most of load_vertex''+chr(39)+''s cost, so
     * skip it.
     *
     * This mask covers both consumers of a raw vertex:
     *   - transform(), for the CPU path;
     *   - tl_write_verts() in gfx_c3d.c, for the GPU path, which reads
     *     texmtx[unit_coord[u]] only where mode[u] == 1 (and gfx_draw_raw
     *     takes that branch only for unit_coord[u] < ngen), nrm[] only for
     *     texgen source rows 1/3/4 or a lit channel (need_normal), and
     *     tex[row-5] only for rows 5..12 of a texgen below ngen -- gfx_draw_raw
     *     sends every other case to the CPU path, indirect texgens with
     *     icoord >= ngen included. */
    s_xp.src_tex = 0;
    s_xp.src_nrm = s_xp.need_normal;
    /* Only the rasterised channels are read back (the backend takes col8 of
     * one channel, and lighting takes col of one), so a vertex with one
     * channel need not have slot 1 filled in with defaults at all. */
    s_xp.src_col = (1u << s_xp.nchan) - 1u;
    for (int i = 0; i < s_xp.ngen; i++) {
        uint32_t type = BITS(s_xp.gen[i], 4, 3);
        if (type >= 1 && type <= 3)
            continue;
        uint32_t row = BITS(s_xp.gen[i], 7, 5);
        if (row >= 5 && row <= 12)
            s_xp.src_tex |= 1u << (row - 5);
        else if (row == 1 || row == 3 || row == 4)
            s_xp.src_nrm = 1;
        else if (row == 2)
            s_xp.src_col |= 1u;      /* texgen row 2 reads col[0] as a coord */
    }
#ifdef __3DS__
    s_xp.narrow = narrow_load();
    if (!s_vtx_stats) {
        s_vtx_stats = rt_debug_flag("vtx_stats") ? 1 : -1;
        if (rt_debug_flag("no_rev_read")) {
            k_readers = k_readers_slow;
            rt_log("[vtx] using the byte-at-a-time component readers");
        }
    }
#endif
}

static const VtxPlan *draw_setup(int vat)
{
    if (g_gx_vtx_dirty) {
        for (int i = 0; i < 8; i++)
            s_vplan[i].valid = 0;
        setup_xf();
        g_gx_vtx_dirty = 0;
    }
    if (!s_vplan[vat].valid)
        build_vplan(vat);
    return &s_vplan[vat];
}

/* The size alone, for primitives the parser skips: it depends only on VCD
 * and VAT, so it is cached against their own generation and never pays for
 * the full draw_setup a drawn primitive needs. */
uint32_t gx_vertex_size(int vat)
{
    extern uint32_t g_gx_vfmt_gen;
    static uint32_t size[8], gen[8];
    if (gen[vat] != g_gx_vfmt_gen) {
        gen[vat] = g_gx_vfmt_gen;
        size[vat] = compute_vertex_size(vat);
    }
    return size[vat];
}

static const uint8_t *load_vertex(const VtxPlan *pl, const uint8_t *p, RawVertex *v)
{
    v->pnmtx = s_xp.pnmtx;
    /* texgen i reads texmtx[i] only for i < ngen, and so does every backend.
     * Copied by hand rather than with memcpy: the length is a variable, so the
     * compiler cannot expand it and emitted a real call to memcpy for every
     * vertex -- 91,000 calls a frame to move about eight bytes. */
    {
        int ncopy = s_xp.narrow ? s_xp.ngen : 8;
        for (int i = 0; i < ncopy; i++)
            v->texmtx[i] = s_xp.texmtx[i];
    }
    if (s_vtx_stats > 0) {
        g_vtx_stats[0]++;
        g_vtx_stats[1] += (uint32_t)s_xp.ngen;
        g_vtx_stats[2] += (uint32_t)s_xp.nchan;
        g_vtx_stats[3] += pl->ntex;
        g_vtx_stats[4] += (pl->pos.type != 0) + (pl->nrm.type != 0)
                        + (pl->col[0].type != 0) + (pl->col[1].type != 0);
        g_vtx_stats[5] += (pl->nrm.type != 0);
        g_vtx_stats[6] += (pl->texmtx_direct != 0);
        g_vtx_stats[7] += (pl->pos.type == 3);
        if (pl->pos.type >= 2) {
            uint32_t pi = g_last_index[pl->pos.array & 15];
            int same = 1;
            if (pl->nrm.type >= 2 && g_last_index[pl->nrm.array & 15] != pi) same = 0;
            if (pl->tex[0].type >= 2 && g_last_index[pl->tex[0].array & 15] != pi) same = 0;
            g_vtx_stats[23] += (uint32_t)same;
        }
        g_vtx_stats[8 + (pl->pos.fmt > 4 ? 4 : pl->pos.fmt)]++;
        if (pl->nrm.type) g_vtx_stats[13 + (pl->nrm.fmt > 4 ? 4 : pl->nrm.fmt)]++;
        if (pl->tex[0].type) g_vtx_stats[18 + (pl->tex[0].fmt > 4 ? 4 : pl->tex[0].fmt)]++;
    }
    if (pl->pnmtx_direct)
        v->pnmtx = *p++ & 63;
    if (pl->texmtx_direct)
        for (int i = 0; i < 8; i++)
            if ((pl->texmtx_direct >> i) & 1)
                v->texmtx[i] = *p++ & 63;

    v->pos[2] = 0;
    if (pl->pos.type)
        pl->pos.rd(attr_ptr(pl, pl->pos.type, &p, 0, pl->pos.size), pl->pos.scale, pl->pos.n, v->pos);
    if (pl->nrm.type) {
        /* src_nrm says whether anything downstream reads the normal: a lit
         * channel, or a texgen sourcing rows 1, 3 or 4. The narrow path above
         * already honours it when the attribute is absent, but when it is
         * present the decode used to run anyway. In this scene 94% of vertices
         * carry a normal and 5% of the primitives are lit, so nearly all of
         * that work fed nothing.
         *
         * The stream pointer must still advance past the attribute either way,
         * and for an indexed normal that is only the index -- attr_ptr does
         * exactly that, and the array read and float conversion are what we
         * skip. v->nrm is left stale, which is what the absent-attribute path
         * above already does. */
        int want = !s_xp.narrow || s_xp.src_nrm;
        if (pl->nrm_idx3) {
            for (int k = 0; k < 3; k++) {
                const uint8_t *a = attr_ptr(pl, pl->nrm.type, &p, 1, pl->nrm.size);
                if (want)
                    pl->nrm.rd(a, pl->nrm.scale, 3, v->nrm[k]);
            }
        } else {
            const uint8_t *a = attr_ptr(pl, pl->nrm.type, &p, 1, pl->nrm.size);
            if (want) {
                pl->nrm.rd(a, pl->nrm.scale, pl->nrm.n, v->nrm[0]);
                if (pl->nrm.n == 3)
                    memset(v->nrm[1], 0, sizeof v->nrm[1] * 2);
            }
        }
    } else if (!s_xp.narrow || s_xp.src_nrm) {
        memset(v->nrm, 0, sizeof v->nrm);
    }
    for (int i = 0; i < 2; i++) {
        const Attr *at = &pl->col[i];
        if (at->type)
            read_color(attr_ptr(pl, at->type, &p, at->array, at->size), at->fmt, v->col8[i], v->col[i]);
        else if (!s_xp.narrow || ((s_xp.src_col >> i) & 1)) {
            v->col[i][0] = v->col[i][1] = v->col[i][2] = v->col[i][3] = 1.0f;
            memset(v->col8[i], 255, 4);
        }
    }
    /* a present attribute is read whether or not anything consumes it: the
     * stream pointer has to advance past it either way */
    const uint32_t stex = s_xp.narrow ? s_xp.src_tex : 0xFFu;
    for (uint32_t i = 0; i < pl->ntex; i++) {
        const Attr *at = &pl->tex[i];
        if (at->type) {
            v->tex[i][1] = 0;
            at->rd(attr_ptr(pl, at->type, &p, at->array, at->size), at->scale, at->n, v->tex[i]);
        } else if ((stex >> i) & 1) {
            v->tex[i][0] = v->tex[i][1] = 0;
        }
    }
    for (uint32_t i = pl->ntex; i < 8; i++)
        if ((stex >> i) & 1)
            v->tex[i][0] = v->tex[i][1] = 0;
    return p;
}

/* ------------------------------------------------------------- transform */

static void mul34(uint32_t base, const float *in, float *out)   /* 3x4 matrix rows at xf base */
{
    /* one bounds mask and one base address for the whole matrix: the rows are
     * contiguous, and every caller passes a base well inside XF memory */
    const float *m = &g_gx.xf_memf[base & 0xFFF];
    for (int r = 0; r < 3; r++, m += 4)
        out[r] = m[0] * in[0] + m[1] * in[1] + m[2] * in[2] + m[3] * in[3];
}

/* eye space normal: the 3x3 normal matrix of a position matrix index */
static void mul33n(uint32_t pnmtx, const float *in, float *out)
{
    const float *m = &g_gx.xf_memf[(0x400 + pnmtx * 3) & 0xFFF];
    for (int r = 0; r < 3; r++, m += 3)
        out[r] = m[0] * in[0] + m[1] * in[1] + m[2] * in[2];
}

static void normalize3(float *v)
{
    float l = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
    if (l > 0) {
        float r = 1.0f / sqrtf(l);
        v[0] *= r; v[1] *= r; v[2] *= r;
    }
}

static void unpack_rgba(uint32_t c, float *out)
{
    out[0] = (c >> 24) / 255.0f;
    out[1] = ((c >> 16) & 255) / 255.0f;
    out[2] = ((c >> 8) & 255) / 255.0f;
    out[3] = (c & 255) / 255.0f;
}

static float clamp01(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }

/* Lights live in XF memory, which changes without a register write: the
 * ones a channel uses are unpacked once per draw, not for every vertex. */
typedef struct {
    float col[4], pos[3], dir[3], spec[3], a[3], k[3];
} PLight;

typedef struct {
    int lit, n, diffuse, attnfn;
    const float *mat, *amb;    /* NULL: from the vertex color */
    uint8_t idx[8];
} ChanComp;

static PLight s_light[8];
static ChanComp s_comp[2][2];   /* channel, rgb/alpha */
static int s_comp_alike[2];     /* the channel's two components light the same way */
static int comp_alike(const ChanComp *a, const ChanComp *b);

static void prep_lights(void)
{
    uint32_t used = 0;
    for (int ch = 0; ch < 2; ch++)
        for (int al = 0; al < 2; al++) {
            uint32_t cntrl = s_xp.cc[ch][al];
            ChanComp *c = &s_comp[ch][al];
            c->mat = cntrl & 1 ? NULL : s_xp.mat[ch];
            c->amb = cntrl & 0x40 ? NULL : s_xp.amb[ch];
            c->lit = ch < s_xp.nchan && (cntrl & 2);
            c->diffuse = (int)BITS(cntrl, 7, 2);
            c->attnfn = (int)BITS(cntrl, 9, 2);
            c->n = 0;
            if (!c->lit)
                continue;
            uint32_t mask = BITS(cntrl, 2, 4) | BITS(cntrl, 11, 4) << 4;
            for (int i = 0; i < 8; i++)
                if (mask & (1u << i))
                    c->idx[c->n++] = (uint8_t)i;
            used |= mask;
        }
    for (int ch = 0; ch < 2; ch++)
        s_comp_alike[ch] = comp_alike(&s_comp[ch][0], &s_comp[ch][1]);
    for (int i = 0; i < 8; i++) {
        if (!(used & (1u << i)))
            continue;
        uint32_t L = 0x600 + i * 0x10;
        PLight *l = &s_light[i];
        unpack_rgba(g_gx.xf_mem[L + 3], l->col);
        for (int k = 0; k < 3; k++) {
            l->a[k] = xf(L + 4 + k);
            l->k[k] = xf(L + 7 + k);
            l->pos[k] = xf(L + 10 + k);
            l->dir[k] = xf(L + 13 + k);
            l->spec[k] = l->pos[k];
        }
        normalize3(l->spec);
    }
}

/* The per-light factor: attenuation and the diffuse term, which is all that
 * depends on the light and the vertex. Shared by the two routines below so the
 * attenuation cases live in one place. */
static float light_factor(const ChanComp *c, const PLight *l, const float *pos, const float *nrm)
{
    float ldir[3], attn = 1.0f;
    if (c->attnfn == 1) {                      /* specular */
        ldir[0] = l->spec[0]; ldir[1] = l->spec[1]; ldir[2] = l->spec[2];
        float nd = nrm[0] * ldir[0] + nrm[1] * ldir[1] + nrm[2] * ldir[2];
        float h = nd >= 0 ? nrm[0] * l->dir[0] + nrm[1] * l->dir[1] + nrm[2] * l->dir[2] : 0;
        if (h < 0) h = 0;
        float ca = l->a[0] + l->a[1] * h + l->a[2] * h * h;
        float da = l->k[0] + l->k[1] * h + l->k[2] * h * h;
        attn = (ca < 0 ? 0 : ca) / (da != 0 ? da : 1);
    } else if (c->attnfn == 3) {               /* spotlight with distance attenuation */
        ldir[0] = l->pos[0] - pos[0]; ldir[1] = l->pos[1] - pos[1]; ldir[2] = l->pos[2] - pos[2];
        float d2 = ldir[0] * ldir[0] + ldir[1] * ldir[1] + ldir[2] * ldir[2], d = sqrtf(d2);
        if (d > 0) { float r = 1.0f / d; ldir[0] *= r; ldir[1] *= r; ldir[2] *= r; }
        float cs = ldir[0] * l->dir[0] + ldir[1] * l->dir[1] + ldir[2] * l->dir[2];
        if (cs < 0) cs = 0;
        float ca = l->a[0] + l->a[1] * cs + l->a[2] * cs * cs;
        float da = l->k[0] + l->k[1] * d + l->k[2] * d2;
        attn = (ca < 0 ? 0 : ca) / (da != 0 ? da : 1);
    } else {                                   /* none / directional */
        ldir[0] = l->pos[0] - pos[0]; ldir[1] = l->pos[1] - pos[1]; ldir[2] = l->pos[2] - pos[2];
        normalize3(ldir);
    }
    float k = attn;
    if (c->diffuse) {
        float nd = nrm[0] * ldir[0] + nrm[1] * ldir[1] + nrm[2] * ldir[2];
        if (c->diffuse == 2 && nd < 0) nd = 0;
        k *= nd;
    }
    return k;
}

/* lighting for one channel component set (rgb or alpha) */
static void light_channel(const ChanComp *c, const float *vcol, const float *pos, const float *nrm, int alpha, float *out)
{
    const float *mat = c->mat ? c->mat : vcol;
    if (!c->lit) {
        if (alpha) out[3] = mat[3];
        else memcpy(out, mat, 3 * sizeof(float));
        return;
    }
    const float *amb = c->amb ? c->amb : vcol;
    float acc[4] = {amb[0], amb[1], amb[2], amb[3]};
    for (int j = 0; j < c->n; j++) {
        const PLight *l = &s_light[c->idx[j]];
        float k = light_factor(c, l, pos, nrm);
        acc[0] += k * l->col[0];
        acc[1] += k * l->col[1];
        acc[2] += k * l->col[2];
        acc[3] += k * l->col[3];
    }
    if (alpha) out[3] = mat[3] * clamp01(acc[3]);
    else for (int i = 0; i < 3; i++) out[i] = mat[i] * clamp01(acc[i]);
}

/* Both components of a channel in one pass over its lights. The colour and
 * alpha components of a channel are usually given the same lights and the same
 * diffuse and attenuation functions, and then the per-light factor is the same
 * for both: computing it once halves the lighting work, which is the largest
 * per-vertex cost there is (one light already doubles the cost of a vertex).
 * Only the material and ambient colours still differ between the two. */
static void light_channel_both(const ChanComp *rgb, const ChanComp *alpha, const float *vcol,
                               const float *pos, const float *nrm, float *out)
{
    const float *mrgb = rgb->mat ? rgb->mat : vcol;
    const float *malpha = alpha->mat ? alpha->mat : vcol;
    const float *argb = rgb->amb ? rgb->amb : vcol;
    const float *aalpha = alpha->amb ? alpha->amb : vcol;
    float acc[4] = {argb[0], argb[1], argb[2], aalpha[3]};
    for (int j = 0; j < rgb->n; j++) {
        const PLight *l = &s_light[rgb->idx[j]];
        float k = light_factor(rgb, l, pos, nrm);
        acc[0] += k * l->col[0];
        acc[1] += k * l->col[1];
        acc[2] += k * l->col[2];
        acc[3] += k * l->col[3];
    }
    out[0] = mrgb[0] * clamp01(acc[0]);
    out[1] = mrgb[1] * clamp01(acc[1]);
    out[2] = mrgb[2] * clamp01(acc[2]);
    out[3] = malpha[3] * clamp01(acc[3]);
}

/* do the two components of a channel light identically? */
static int comp_alike(const ChanComp *a, const ChanComp *b)
{
    if (a->lit != b->lit || a->n != b->n || a->diffuse != b->diffuse || a->attnfn != b->attnfn)
        return 0;
    for (int i = 0; i < a->n; i++)
        if (a->idx[i] != b->idx[i])
            return 0;
    return 1;
}

/* regular texgen: a texture matrix times a position, normal, color or
 * texture coordinate source, then the dual texgen post matrix */
static void texgen_regular(const RawVertex *in, int i, uint32_t info, float *o)
{
    uint32_t proj = BITS(info, 1, 1), form = BITS(info, 2, 1), row = BITS(info, 7, 5);
    float src[4] = {0, 0, 1, 1};
    switch (row) {
    case 0: memcpy(src, in->pos, 3 * sizeof(float)); break;
    case 1: memcpy(src, in->nrm[0], 3 * sizeof(float)); break;
    case 2: src[0] = in->col[0][0]; src[1] = in->col[0][1]; src[2] = in->col[0][2]; break;
    case 3: memcpy(src, in->nrm[1], 3 * sizeof(float)); break;
    case 4: memcpy(src, in->nrm[2], 3 * sizeof(float)); break;
    default:
        if (row >= 5 && row <= 12) {
            src[0] = in->tex[row - 5][0];
            src[1] = in->tex[row - 5][1];
        }
    }
    if (!form)
        src[2] = 1.0f;
    const float *m = &g_gx.xf_memf[(in->texmtx[i] * 4) & 0xFFF];
    float r[3];
    r[0] = m[0] * src[0] + m[1] * src[1] + m[2] * src[2] + m[3] * src[3];
    r[1] = m[4] * src[0] + m[5] * src[1] + m[6] * src[2] + m[7] * src[3];
    r[2] = proj ? m[8] * src[0] + m[9] * src[1] + m[10] * src[2] + m[11] * src[3] : 1.0f;
    if (s_xp.dual) {
        uint32_t post = s_xp.post[i];
        if (BITS(post, 8, 1))
            normalize3(r);
        float s4[4] = {r[0], r[1], r[2], 1.0f};
        mul34(0x500 + BITS(post, 0, 6) * 4, s4, r);
    }
    o[0] = r[0]; o[1] = r[1]; o[2] = r[2];
}

void gx_texgen(const GXRawVertex *in, int i, float out[3])
{
    texgen_regular(in, i, s_xp.gen[i], out);
}

static void prep_lights_cached(void);
void gx_prep_lights(void) { prep_lights_cached(); }

/* lit color of channel ch (rgb and alpha), needs gx_prep_lights() */
void gx_light_color(const GXRawVertex *in, int ch, float out[4])
{
    float p4[4] = {in->pos[0], in->pos[1], in->pos[2], 1.0f}, view[3], n[3] = {0, 0, 0};
    mul34(in->pnmtx * 4, p4, view);
    if (s_xp.need_normal) {
        mul33n(in->pnmtx, in->nrm[0], n);
        normalize3(n);
    }
    if (s_comp_alike[ch])
        light_channel_both(&s_comp[ch][0], &s_comp[ch][1], in->col[ch], view, n, out);
    else {
        light_channel(&s_comp[ch][0], in->col[ch], view, n, 0, out);
        light_channel(&s_comp[ch][1], in->col[ch], view, n, 1, out);
    }
}

/* Color channel ch exactly as transform() computes out->color[ch], for callers
 * that need one channel and not a whole vertex. The GPU transform path uses it
 * for color texgens, whose coordinate is the channel's rgb (see texgen type 2
 * and 3 below); the position transform then stays on the GPU. Unlike
 * transform() this ignores s_need_chan, which only the CPU path maintains. */
void gx_chan_color(const GXRawVertex *in, int ch, float out[4])
{
    if (ch < 0 || ch >= s_xp.nchan) {
        out[0] = out[1] = out[2] = out[3] = 0;
        return;
    }
    const ChanComp *rgb = &s_comp[ch][0], *alpha = &s_comp[ch][1];
    if (!rgb->lit && !alpha->lit) {          /* same shortcut transform() takes */
        const float *crgb = rgb->mat ? rgb->mat : in->col[ch];
        const float *ca = alpha->mat ? alpha->mat : in->col[ch];
        out[0] = crgb[0];
        out[1] = crgb[1];
        out[2] = crgb[2];
        out[3] = ca[3];
        return;
    }
    gx_light_color(in, ch, out);
}

int g_gx_debug_vertex;
#ifdef __3DS__
uint32_t g_gx_tl_stats[3];
#endif

/* Outputs the render backend will read of each transformed vertex. GX computes
 * 8 texgens and 2 color channels; a backend usually samples far fewer, and a
 * texgen is a matrix multiply per vertex. Backends that read everything leave
 * these at "all". */
static uint32_t s_need_tex = 0xFF, s_need_chan = 3;

/* A needed texgen can depend on another output: emboss reads the texgen it is
 * based on, a color texgen reads a lit color channel. */
static void set_need(uint32_t tex, uint32_t chan)
{
    uint32_t ngen = (uint32_t)s_xp.ngen;
    tex &= 0xFF;
    for (int pass = 0; pass < 8; pass++) {
        uint32_t add = 0;
        for (uint32_t i = 0; i < ngen; i++) {
            if (!((tex >> i) & 1))
                continue;
            uint32_t type = BITS(s_xp.gen[i], 4, 3);
            if (type == 1)
                add |= 1u << BITS(s_xp.gen[i], 12, 3);
            else if (type == 2 || type == 3)
                chan |= 1u << (type - 2);
        }
        add &= 0xFF;
        if (!(add & ~tex))
            break;
        tex |= add;
    }
    s_need_tex = tex;
    s_need_chan = chan & 3;
}

/* lights and channel components only change with the transform state */
static void prep_lights_cached(void)
{
    static uint32_t gen = ~0u, xgen = ~0u;
    if (gen == g_gx_state_gen && xgen == g_gx_xfmem_gen)
        return;
    prep_lights();
    gen = g_gx_state_gen;
    xgen = g_gx_xfmem_gen;
}

static void transform(const RawVertex *in, GXVertex *out)
{
    float p4[4] = {in->pos[0], in->pos[1], in->pos[2], 1.0f}, view[3];
    mul34(in->pnmtx * 4, p4, view);

    /* projection */
    const float *P = s_xp.P;
    if (s_xp.persp) {
        out->pos[0] = P[0] * view[0] + P[1] * view[2];
        out->pos[1] = P[2] * view[1] + P[3] * view[2];
        out->pos[2] = P[4] * view[2] + P[5];
        out->pos[3] = -view[2];
    } else {
        out->pos[0] = P[0] * view[0] + P[1];
        out->pos[1] = P[2] * view[1] + P[3];
        out->pos[2] = P[4] * view[2] + P[5];
        out->pos[3] = 1.0f;
    }

    /* normal (eye space) */
    float n[3] = {0, 0, 0};
    if (s_xp.need_normal) {
        mul33n(in->pnmtx, in->nrm[0], n);
        normalize3(n);
    }

    /* color channels. An unlit channel is just the material colour, from the
     * register or from the vertex: taking that here saves two calls per vertex
     * on the draws that are not lit, which is most of them. */
    for (int ch = 0; ch < 2; ch++) {
        float *o = out->color[ch];
        if (ch >= s_xp.nchan || !((s_need_chan >> ch) & 1)) {
            o[0] = o[1] = o[2] = o[3] = 0;
            continue;
        }
        const ChanComp *rgb = &s_comp[ch][0], *alpha = &s_comp[ch][1];
        if (!rgb->lit && !alpha->lit) {
            const float *crgb = rgb->mat ? rgb->mat : in->col[ch];
            const float *ca = alpha->mat ? alpha->mat : in->col[ch];
            o[0] = crgb[0];
            o[1] = crgb[1];
            o[2] = crgb[2];
            o[3] = ca[3];
            continue;
        }
        if (s_comp_alike[ch])
            light_channel_both(rgb, alpha, in->col[ch], view, n, o);
        else {
            light_channel(rgb, in->col[ch], view, n, 0, o);
            light_channel(alpha, in->col[ch], view, n, 1, o);
        }
    }

    /* texture coordinate generation */
    int ngen = s_xp.ngen;
    for (int i = 0; i < 8; i++) {
        if (i < ngen && ((s_need_tex >> i) & 1))
            continue;
        float *o = out->tex[i];
        o[0] = o[1] = 0;
        o[2] = 1;
    }
    for (int i = 0; i < ngen; i++) {
        if (!((s_need_tex >> i) & 1))
            continue;
        float *o = out->tex[i];
        uint32_t info = s_xp.gen[i];
        uint32_t type = BITS(info, 4, 3);
        if (type == 2 || type == 3) {              /* color texgen */
            o[0] = out->color[type - 2][0];
            o[1] = out->color[type - 2][1];
            o[2] = 1;
            continue;
        }
        if (type == 1) {                           /* emboss: reuse the source texgen */
            uint32_t s = BITS(info, 12, 3);
            if ((int)s < i) {
                o[0] = out->tex[s][0]; o[1] = out->tex[s][1]; o[2] = out->tex[s][2];
            } else {
                o[0] = o[1] = 0; o[2] = 1;
            }
            continue;
        }
        texgen_regular(in, i, info, o);
    }
}

/* -------------------------------------------------------------- assembly */

static GXVertex *s_verts, *s_tris;
static RawVertex *s_raw;
static uint32_t s_cap, s_tri_cap;
static uint32_t *s_idx;
static uint32_t s_idx_cap;

void gx_expand_indexed(const GXVertex *v, const uint32_t *idx, uint32_t nidx,
                       void (*draw)(const GXVertex *, uint32_t))
{
    if (nidx > s_tri_cap) {
        s_tri_cap = nidx + 256;
        s_tris = realloc(s_tris, s_tri_cap * sizeof *s_tris);
    }
    for (uint32_t i = 0; i < nidx; i++)
        s_tris[i] = v[idx[i]];
    draw(s_tris, nidx);
}

#ifdef __3DS__
/* Performance experiments. Each is off unless a file of that name exists in
 * sdmc:/3ds/nsmbw/, so one build can be A/B tested on the device; the ones
 * taking a number read it from the file. They drop geometry on purpose -- the
 * point is to find which part of the per-vertex path the frame time is in, so
 * the picture is wrong while one is on.
 *
 *   gx_skip_all     draw nothing             the floor: guest + FIFO parse only
 *   gx_no_submit    load vertices, then stop  the floor plus load_vertex
 *   gx_prim_budget  N primitives a frame, then stop
 *   gx_min_verts    drop primitives with fewer than N vertices
 *   gx_max_verts    drop primitives with more than N vertices
 *   gx_keep_nth     keep one primitive in N, drop the rest
 *
 * gx_keep_nth is the knob for trading geometry against frame rate: unlike
 * gx_prim_budget, which stops once a frame has drawn N primitives and so
 * deletes whatever is submitted last (foreground and HUD), it thins evenly
 * across the whole scene. The counter restarts every frame, so the same
 * primitives are dropped each time and the image holds still instead of
 * strobing as the draw order shifts under a running total.
 *
 * The parser collects each primitive's payload itself (finish_payload in
 * gx.c passes a complete one), so returning early never desynchronises it. */
static struct {
    int init, skip_all, no_submit, budget, min_verts, max_verts, keep_nth;
    uint32_t frame, used, nth;
} s_exp;

static int exp_drop(uint32_t count)
{
    if (!s_exp.init) {
        s_exp.init = 1;
        s_exp.skip_all  = rt_debug_flag("gx_skip_all");
        s_exp.no_submit = rt_debug_flag("gx_no_submit");
        s_exp.budget    = rt_debug_num("gx_prim_budget", 0);
        s_exp.min_verts = rt_debug_num("gx_min_verts", 0);
        s_exp.max_verts = rt_debug_num("gx_max_verts", 0);
        s_exp.keep_nth  = rt_debug_num("gx_keep_nth", 0);
    }
    if (s_exp.skip_all)
        return 1;
    g_gfx_prims_slow++;
    g_gfx_prims_seen++;          /* counted before any dropping, for the controller */
    if (g_gfx_skip_frame)        /* this frame is not being drawn at all */
        return 1;
    /* Thin the 3D scene only. The HUD, the score, the world name and every
     * other piece of text are flat quads drawn under an orthographic
     * projection, and dropping one in N of those deletes whole letters --
     * "World" came back as "W r d". Geometry the player reads stays whole. */
    if (g_gfx_keep < 16 && g_gx.xf_regs[XF_PROJECTION + 6] == 0) {
        /* Keep g_gfx_keep primitives out of every 16. Sixteenths rather than
         * one in N: with whole steps the only rungs near the 50 ms retrace
         * are a third of the scene (just over the edge) and a quarter (well
         * under it, and needlessly bare), so the map juddered between 20 and
         * 15 fps. The accumulator spreads the kept ones evenly. */
        if (s_exp.frame != g_progress) { s_exp.frame = g_progress; s_exp.nth = 0; }
        s_exp.nth += (uint32_t)g_gfx_keep;
        if (s_exp.nth < 16)
            return 1;
        s_exp.nth -= 16;
    }
    if (s_exp.min_verts && count < (uint32_t)s_exp.min_verts)
        return 1;
    if (s_exp.max_verts && count > (uint32_t)s_exp.max_verts)
        return 1;
    if (s_exp.budget) {
        if (s_exp.frame != g_progress) {
            s_exp.frame = g_progress;
            s_exp.used = 0;
        }
        if (++s_exp.used > (uint32_t)s_exp.budget)
            return 1;
    }
    if (s_exp.keep_nth > 1) {
        if (s_exp.frame != g_progress) {
            s_exp.frame = g_progress;
            s_exp.nth = 0;
        }
        if (s_exp.nth++ % (uint32_t)s_exp.keep_nth)
            return 1;
    }
    return 0;
}
#endif

/* A cross-frame vertex cache was measured here and abandoned. 92% of display
 * lists repeat their address and size, but the game rebuilds their contents
 * every frame, so only 54% of primitives carry a payload seen before -- and
 * hashing the payload to find out cost 5% of the frame by itself. At 54% it
 * could remove about 33 ms of a 119 ms frame, short of the 69 ms that 20 fps
 * in this scene needs. See the decomposition in the session notes. */

/* triangles in a draw command; -1: lines and points, not drawn yet */
static int prim_triangles(int prim, uint32_t count)
{
    switch (prim) {
    case 0: case 1: return (int)(count / 4 * 2);
    case 2: return (int)(count / 3);
    case 3: case 4: return count >= 3 ? (int)count - 2 : 0;
    default: return -1;
    }
}

/* Vertices of one draw command into s_raw and its triangle list into s_idx;
 * returns the plan and, in *nidx, the number of indices. */
static const VtxPlan *decode_prim(int vat, int prim, const uint8_t *data, uint32_t count,
                                  uint32_t ntri, uint32_t *nidx)
{
    if (count > s_cap) {
        s_cap = count + 256;
        s_verts = realloc(s_verts, s_cap * sizeof *s_verts);
        s_raw = realloc(s_raw, s_cap * sizeof *s_raw);
    }
    const VtxPlan *pl = draw_setup(vat);
    for (uint32_t i = 0; i < count; i++)
        data = load_vertex(pl, data, &s_raw[i]);
    if (ntri * 3 > s_idx_cap) {
        s_idx_cap = ntri * 3 + 256;
        s_idx = realloc(s_idx, s_idx_cap * sizeof *s_idx);
    }
    uint32_t *o = s_idx;
    switch (prim) {
    case 0: case 1:
        for (uint32_t q = 0; q + 3 < count; q += 4) {
            *o++ = q; *o++ = q + 1; *o++ = q + 2;
            *o++ = q; *o++ = q + 2; *o++ = q + 3;
        }
        break;
    case 2:
        for (uint32_t i = 0; i < ntri * 3; i++)
            *o++ = i;
        break;
    case 3:
        for (uint32_t i = 0; i + 2 < count; i++) {
            if (i & 1) { *o++ = i + 1; *o++ = i; }
            else { *o++ = i; *o++ = i + 1; }
            *o++ = i + 2;
        }
        break;
    case 4:
        for (uint32_t i = 1; i + 1 < count; i++) {
            *o++ = 0; *o++ = i; *o++ = i + 1;
        }
        break;
    }
    *nidx = (uint32_t)(o - s_idx);
    return pl;
}

#ifdef __3DS__
int gx_decode_primitive(uint8_t op, const uint8_t *data, uint32_t count, const GXRawVertex **v,
                        const uint32_t **idx, uint32_t *nidx, int *mtx_per_vertex)
{
    int prim = (op >> 3) & 7, ntri = prim_triangles(prim, count);
    if (ntri <= 0)
        return 0;
    const VtxPlan *pl = decode_prim(op & 7, prim, data, count, (uint32_t)ntri, nidx);
    *v = s_raw;
    *idx = s_idx;
    *mtx_per_vertex = (pl->pnmtx_direct | pl->texmtx_direct) != 0;
    return 1;
}

void gx_array_ranges(int vat, const uint8_t *data, uint32_t count, uint32_t *lo, uint32_t *hi)
{
    const VtxPlan *pl = draw_setup(vat);
    struct { uint32_t off, wide, array, size; } at[16];
    uint32_t n = 0, off = pl->pnmtx_direct + (uint32_t)__builtin_popcount(pl->texmtx_direct);
    const Attr *all[12] = {&pl->pos, &pl->nrm, &pl->col[0], &pl->col[1]};
    for (int i = 0; i < 8; i++)
        all[4 + i] = &pl->tex[i];
    for (int i = 0; i < 12; i++) {
        const Attr *a = all[i];
        if (a->type == 1)
            off += a->size;
        if (a->type < 2)
            continue;
        int nbt = i == 1 && pl->nrm_idx3;
        for (int k = 0; k < (nbt ? 3 : 1); k++) {
            at[n].off = off;
            at[n].wide = a->type == 3;
            at[n].array = a->array;
            at[n].size = nbt ? a->size * 3 : a->size;
            off += a->type - 1u;
            n++;
        }
    }
    for (uint32_t k = 0; k < n; k++) {
        const uint8_t *p = data + at[k].off;
        uint32_t mn = 0xFFFF, mx = 0;
        for (uint32_t i = 0; i < count; i++, p += pl->vsize) {
            uint32_t x = at[k].wide ? (uint32_t)p[0] << 8 | p[1] : p[0];
            if (x < mn) mn = x;
            if (x > mx) mx = x;
        }
        uint32_t st = pl->astride[at[k].array];
        uint32_t a = mn * st, b = mx * st + at[k].size;
        if (a < lo[at[k].array]) lo[at[k].array] = a;
        if (b > hi[at[k].array]) hi[at[k].array] = b;
    }
}
#endif

#ifdef __3DS__
/* Does a stage of this draw take its whole coordinate from an indirect lookup?
 * Same terms as setup_indirect in gfx_c3d.c. */
static int reads_indirect(void)
{
    uint32_t gen = g_gx.bp[BP_GENMODE], nind = BITS(gen, 16, 3);
    if (!nind)
        return 0;
    for (uint32_t s = 0; s <= BITS(gen, 10, 4); s++) {
        uint32_t ic = g_gx.bp[0x10 + s];
        if (BITS(ic, 0, 2) < nind && !BITS(ic, 2, 2) && BITS(ic, 9, 4) >= 1 && BITS(ic, 9, 4) <= 3 &&
            BITS(ic, 13, 3) >= 6 && BITS(ic, 16, 3) >= 6 && !BITS(ic, 20, 1))
            return 1;
    }
    return 0;
}

/* The PICA has no lookup this general, so indirect coordinates are worked out
 * per vertex. The game's light maps are one quad with a normal map as the
 * indirect texture: four samples, all from the empty corners of the sphere, so
 * no light ever reached them and every character came out black. A grid of
 * TESS x TESS cells instead; the coordinate is interpolated across a cell and
 * the falloff table is still read per pixel. */
#define TESS 10
static uint32_t tessellate(int prim, uint32_t *count)
{
    static GXRawVertex in[4];
    memcpy(in, s_raw, sizeof in);
    if (prim == 3) {                   /* strip order to going round */
        in[2] = s_raw[3];
        in[3] = s_raw[2];
    }
    uint32_t nv = (TESS + 1) * (TESS + 1), ni = TESS * TESS * 6;
    if (nv > s_cap) {
        s_cap = nv + 256;
        s_verts = realloc(s_verts, s_cap * sizeof *s_verts);
        s_raw = realloc(s_raw, s_cap * sizeof *s_raw);
    }
    if (ni > s_idx_cap) {
        s_idx_cap = ni + 256;
        s_idx = realloc(s_idx, s_idx_cap * sizeof *s_idx);
    }
    GXRawVertex *o = s_raw;
    for (int y = 0; y <= TESS; y++) {
        for (int x = 0; x <= TESS; x++, o++) {
            float u = x / (float)TESS, v = y / (float)TESS;
            float w[4] = {(1 - u) * (1 - v), u * (1 - v), u * v, (1 - u) * v};
            *o = in[0];
#define MIX(f) (in[0].f * w[0] + in[1].f * w[1] + in[2].f * w[2] + in[3].f * w[3])
            for (int k = 0; k < 3; k++) {
                o->pos[k] = MIX(pos[k]);
                o->nrm[0][k] = MIX(nrm[0][k]);
            }
            for (int k = 0; k < 8; k++) {
                o->tex[k][0] = MIX(tex[k][0]);
                o->tex[k][1] = MIX(tex[k][1]);
            }
            for (int k = 0; k < 4; k++) {
                o->col[0][k] = MIX(col[0][k]);
                o->col8[0][k] = (uint8_t)(MIX(col8[0][k]) + 0.5f);
            }
#undef MIX
        }
    }
    uint32_t *i = s_idx;
    for (uint32_t y = 0; y < TESS; y++) {
        for (uint32_t x = 0; x < TESS; x++) {
            uint32_t a = y * (TESS + 1) + x, b = a + 1, c = b + TESS + 1, d = a + TESS + 1;
            *i++ = a; *i++ = b; *i++ = c;
            *i++ = a; *i++ = c; *i++ = d;
        }
    }
    *count = nv;
    return ni;
}
#endif

void gx_draw_primitive(uint8_t op, const uint8_t *data, uint32_t count)
{
    int vat = op & 7, prim = (op >> 3) & 7;    /* 0 quads,2 tris,3 strip,4 fan,5 lines,6 strip,7 points */
    if (!count)
        return;
    int ntri = prim_triangles(prim, count);
    if (ntri < 0)
        return;
#ifdef __3DS__
    if (exp_drop(count))
        return;
#endif
#ifdef __3DS__
    g_prof_tick++;
#endif
    PROF_SBEGIN(tl);
    uint32_t nidx;
    const VtxPlan *pl = decode_prim(vat, prim, data, count, (uint32_t)ntri, &nidx);
    PROF_SEND(tl, PROF_TL);
#ifdef __3DS__
    if (s_exp.no_submit)
        return;
    {
        PROF_SBEGIN(sub);
        if (count == 4 && nidx == 6 && reads_indirect())
            nidx = tessellate(prim, &count);
        int done = gfx_draw_raw(s_raw, count, s_idx, nidx,
                                (pl->pnmtx_direct | pl->texmtx_direct) != 0);
        PROF_SEND(sub, PROF_SUBMIT);
        if (done)
            return;
    }
#endif
    {
        PROF_SBEGIN(tl);
#ifdef __3DS__
        {
            /* only the texgens and the color channel this draw is sampled with;
             * "no_need_mask" computes all of them again, to tell a rendering
             * bug from this optimization */
            static int mask = -1;
            if (mask < 0)
                mask = !rt_debug_flag("no_need_mask");
            if (mask) {
                GXCpuNeed need;
                gfx_cpu_need(&need);
                set_need(need.tex, need.chan);
            } else {
                set_need(0xFF, 3);
            }
            g_gx_tl_stats[0]++;
            g_gx_tl_stats[1] += (uint32_t)s_xp.ngen;
            g_gx_tl_stats[2] += (uint32_t)__builtin_popcount(s_need_tex & ((1u << s_xp.ngen) - 1));
        }
#endif
        prep_lights_cached();
        for (uint32_t i = 0; i < count; i++)
            transform(&s_raw[i], &s_verts[i]);
        PROF_SEND(tl, PROF_TL);
    }
    PROF_SBEGIN(sub);
    gfx_draw_indexed(s_verts, count, s_idx, nidx);
    PROF_SEND(sub, PROF_SUBMIT);
}
