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
        out[i] = bswap16(h) * scale;
    }
}

static void rd_s16(const uint8_t *p, float scale, int n, float *out)
{
    for (int i = 0; i < n; i++) {
        uint16_t h;
        memcpy(&h, p + 2 * i, 2);
        out[i] = (int16_t)bswap16(h) * scale;
    }
}

static void rd_f32(const uint8_t *p, float scale, int n, float *out)
{
    (void)scale;
    for (int i = 0; i < n; i++) {
        uint32_t w;
        memcpy(&w, p + 4 * i, 4);
        out[i] = gx_xf_float(bswap32(w));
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

static inline void read_color8(const uint8_t *p, uint32_t fmt, uint8_t *c)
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
}

static void read_color(const uint8_t *p, uint32_t fmt, uint8_t *c, float *out)
{
    read_color8(p, fmt, c);
    out[0] = s_f255[c[0]]; out[1] = s_f255[c[1]]; out[2] = s_f255[c[2]]; out[3] = s_f255[c[3]];
}


/* --------------------------------------------------------- per-draw setup
 * Vertex layout (CP) and transform state (XF regs) only change on register
 * writes, which say so in g_gx_vtx_dirty; everything derived from them is
 * decoded once here instead of for every vertex. */

typedef struct {
    uint8_t type, fmt, n, array;     /* type: 0 none, 1 direct, 2 index8, 3 index16 */
    uint32_t size;
    float scale;
    CompReader rd;
} Attr;

typedef struct VtxPlan {
    uint32_t id[5];                         /* the format: VCD and VAT as written */
    int valid, nrm_idx3;
    uint32_t pnmtx_direct, texmtx_direct;   /* bit i: texmtx index i in the stream */
    Attr pos, nrm, col[2], tex[8];
    uint32_t ntex;                          /* last tex attribute present + 1 */
    uint32_t vsize;                         /* bytes per vertex in the stream */
    uint8_t off_pos, off_nrm, off_col[2], off_tex[8];    /* where each attribute is in the stream */
    uint32_t arrays;                        /* bit i: array i is read */
    uint32_t format_key;                    /* names the format */
    /* Host base and stride of the arrays that are read, as of arrays_gen. MEM1
     * and MEM2 are each contiguous on the host (attr_ptr relies on that to read
     * in place), so one lookup per array is enough. */
    uint32_t arrays_gen;
    uint32_t key;                           /* names the format and the arrays */
    const uint8_t *abase[12];
    uint32_t astride[12];
} VtxPlan;

/* The game goes round a handful of vertex formats, with other arrays for every
 * model: a format is worked out once and found again by its registers. */
#define VPLANS 32
static VtxPlan s_vplan[VPLANS];
static const VtxPlan *s_vat_plan[8];        /* the one of each VAT; NULL: to be looked up */
static uint32_t s_arrays_gen = 1;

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
        index = gx_be16(*cur);
        *cur += 2;
    }
    g_last_index[array & 15] = index;   /* diagnostic, see g_vtx_stats[23] */
    /* MEM1/MEM2 are contiguous on the host: read the attribute in place, off
     * the base this draw resolved once (see VtxPlan::abase). */
    return pl->abase[array] + index * pl->astride[array];
}
uint32_t g_gx_vtx_dirty = ~0u;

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
static int s_vtx_stats;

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

/* which of the 12 arrays an attribute is in */
static const Attr *array_attr(const VtxPlan *pl, int i)
{
    return i == 0 ? &pl->pos : i == 1 ? &pl->nrm : i < 4 ? &pl->col[i - 2] : &pl->tex[i - 4];
}

static void build_vplan(VtxPlan *pl, int vat)
{
    uint32_t a = g_gx.cp_vat[0][vat], lo = g_gx.cp_vcd_lo, hi = g_gx.cp_vcd_hi;
    memset(pl, 0, sizeof *pl);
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
    {
        uint32_t o = pl->pnmtx_direct + (uint32_t)__builtin_popcount(pl->texmtx_direct);
#define STREAM(at) ((at).type == 1 ? (at).size : (at).type ? (at).type - 1u : 0u)
        pl->off_pos = (uint8_t)o;
        o += STREAM(pl->pos);
        pl->off_nrm = (uint8_t)o;
        o += STREAM(pl->nrm) * (pl->nrm_idx3 ? 3 : 1);
        for (int i = 0; i < 2; i++) {
            pl->off_col[i] = (uint8_t)o;
            o += STREAM(pl->col[i]);
        }
        for (int i = 0; i < 8; i++) {
            pl->off_tex[i] = (uint8_t)o;
            o += STREAM(pl->tex[i]);
        }
#undef STREAM
        uint32_t k = (lo * 0x9E3779B1u ^ hi) * 0x85EBCA77u;
        for (int i = 0; i < 3; i++)
            k = (k ^ g_gx.cp_vat[i][vat]) * 0x9E3779B1u;
        pl->format_key = k;
        for (int i = 0; i < 12; i++)
            if (array_attr(pl, i)->type >= 2)
                pl->arrays |= 1u << i;
    }
    pl->id[0] = lo;
    pl->id[1] = hi;
    for (int i = 0; i < 3; i++)
        pl->id[2 + i] = g_gx.cp_vat[i][vat];
    pl->valid = 1;
}

static const VtxPlan *find_vplan(int vat)
{
    uint32_t lo = g_gx.cp_vcd_lo, hi = g_gx.cp_vcd_hi;
    uint32_t a = g_gx.cp_vat[0][vat], b = g_gx.cp_vat[1][vat], c = g_gx.cp_vat[2][vat];
    uint32_t h = (((lo * 0x9E3779B1u ^ hi) * 0x85EBCA77u ^ a) * 0x9E3779B1u ^ b) * 0x85EBCA77u ^ c * 0x9E3779B1u;
    VtxPlan *pl = &s_vplan[(h >> 16) % VPLANS];
    if (!pl->valid || pl->id[0] != lo || pl->id[1] != hi || pl->id[2] != a || pl->id[3] != b || pl->id[4] != c) {
        for (int i = 0; i < 8; i++)
            if (s_vat_plan[i] == pl)
                s_vat_plan[i] = NULL;
        build_vplan(pl, vat);
    }
    if (pl->arrays_gen != s_arrays_gen) {
        uint32_t k = pl->format_key;
        for (uint32_t i = 0, m = pl->arrays; m; i++, m >>= 1) {
            if (!(m & 1))
                continue;
            pl->abase[i] = (const uint8_t *)host_ptr(g_gx.cp_array_base[i] | 0x80000000u);
            pl->astride[i] = g_gx.cp_array_stride[i];
            k = ((k ^ g_gx.cp_array_base[i]) * 0x85EBCA77u ^ g_gx.cp_array_stride[i] ^ i << 16) * 0x9E3779B1u;
        }
        pl->key = k;
        pl->arrays_gen = s_arrays_gen;
    }
    return s_vat_plan[vat] = pl;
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

#define LIGHT_MASK 0x783Cu              /* the 8 light enables of a channel control */

static int s_nolight = -1;

static void setup_once(void)
{
    color_tables();
    s_nolight = getenv("NSMBW_NOLIGHT") != NULL;
#ifdef __3DS__
    s_xp.narrow = narrow_load();
    s_vtx_stats = rt_debug_flag("vtx_stats") ? 1 : -1;
    if (rt_debug_flag("no_rev_read")) {
        k_readers = k_readers_slow;
        rt_log("[vtx] using the byte-at-a-time component readers");
    }
#endif
}

static void setup_channels(void)
{
    s_xp.nchan = g_gx.xf_regs[XF_NUM_COLORS] & 3;
    if (s_xp.nchan > 2)
        s_xp.nchan = 2;
    s_xp.need_normal = 0;
    for (int ch = 0; ch < 2; ch++) {
        s_xp.cc[ch][0] = g_gx.xf_regs[XF_COLOR0_CNTRL + ch];
        s_xp.cc[ch][1] = g_gx.xf_regs[XF_ALPHA0_CNTRL + ch];
        if (s_nolight) {
            s_xp.cc[ch][0] &= ~2u;
            s_xp.cc[ch][1] &= ~2u;
        }
        unpack_rgba(g_gx.xf_regs[XF_MATERIAL0 + ch], s_xp.mat[ch]);
        unpack_rgba(g_gx.xf_regs[XF_AMBIENT0 + ch], s_xp.amb[ch]);
        /* NSMBW's "lit" channels have no light enabled: ambient times
         * material, which takes no normal */
        for (int al = 0; al < 2; al++)
            if (ch < s_xp.nchan && (s_xp.cc[ch][al] & 2) && (s_xp.cc[ch][al] & LIGHT_MASK))
                s_xp.need_normal = 1;
    }
}

static void setup_texgens(void)
{
    s_xp.ngen = g_gx.xf_regs[XF_NUM_TEXGENS] & 15;
    if (s_xp.ngen > 8)
        s_xp.ngen = 8;
    s_xp.dual = g_gx.xf_regs[XF_DUALTEX] & 1;
    for (int i = 0; i < 8; i++) {
        s_xp.gen[i] = g_gx.xf_regs[XF_TEXGEN0 + i];
        s_xp.post[i] = g_gx.xf_regs[XF_POSTMTX0 + i];
    }
}

/* the parts of the setup that registers written since the last draw go into */
static void setup_again(void)
{
    uint32_t dirty = g_gx_vtx_dirty;
    g_gx_vtx_dirty = 0;
    if (s_nolight < 0)
        setup_once();
    if (dirty & (VD_FORMAT | VD_ARRAYS)) {
        memset(s_vat_plan, 0, sizeof s_vat_plan);
        if (dirty & VD_ARRAYS)
            s_arrays_gen++;
    }
    if (dirty & VD_MTX) {
        uint32_t a = g_gx.cp_matidx_a, b = g_gx.cp_matidx_b;
        s_xp.pnmtx = a & 63;
        for (int i = 0; i < 4; i++)
            s_xp.texmtx[i] = BITS(a, 6 + 6 * i, 6);
        for (int i = 0; i < 4; i++)
            s_xp.texmtx[4 + i] = BITS(b, 6 * i, 6);
    }
    if (dirty & VD_PROJ) {
        for (int i = 0; i < 6; i++)
            s_xp.P[i] = xfr(XF_PROJECTION + i);
        s_xp.persp = g_gx.xf_regs[XF_PROJECTION + 6] == 0;
    }
    if (!(dirty & (VD_CHAN | VD_TEXGEN)))
        return;
    if (dirty & VD_CHAN)
        setup_channels();
    if (dirty & VD_TEXGEN)
        setup_texgens();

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
}

static inline const VtxPlan *draw_setup(int vat)
{
    if (g_gx_vtx_dirty)
        setup_again();
    const VtxPlan *pl = s_vat_plan[vat];
    return pl ? pl : find_vplan(vat);
}

uint32_t gx_vertex_size(int vat) { return draw_setup(vat)->vsize; }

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
        if (pl->nrm_idx3) {
            for (int k = 0; k < 3; k++)
                pl->nrm.rd(attr_ptr(pl, pl->nrm.type, &p, 1, pl->nrm.size), pl->nrm.scale, 3, v->nrm[k]);
        } else {
            pl->nrm.rd(attr_ptr(pl, pl->nrm.type, &p, 1, pl->nrm.size), pl->nrm.scale, pl->nrm.n, v->nrm[0]);
            if (pl->nrm.n == 3)
                memset(v->nrm[1], 0, sizeof v->nrm[1] * 2);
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
    out[0] = s_f255[c >> 24];
    out[1] = s_f255[(c >> 16) & 255];
    out[2] = s_f255[(c >> 8) & 255];
    out[3] = s_f255[c & 255];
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

#ifdef __3DS__
const uint8_t *gx_vertex_texgen(const VtxPlan *pl, const uint8_t *data, int i, float out[3])
{
    static GXRawVertex v;
    data = load_vertex(pl, data, &v);
    texgen_regular(&v, i, s_xp.gen[i], out);
    return data;
}

uint32_t gx_texgen_state(const VtxPlan *pl, int i)
{
    if (i >= s_xp.ngen || BITS(s_xp.gen[i], 4, 3) || (pl->pnmtx_direct | pl->texmtx_direct))
        return 0;
    uint32_t h = s_xp.gen[i] ^ s_xp.dual << 31;
    const uint32_t *m = &g_gx.xf_mem[(s_xp.texmtx[i] * 4) & 0xFFF];
    for (int k = 0; k < 12; k++)
        h = (h ^ m[k]) * 16777619u;
    if (s_xp.dual) {
        h = (h ^ s_xp.post[i]) * 16777619u;
        m = &g_gx.xf_mem[0x500 + BITS(s_xp.post[i], 0, 6) * 4];
        for (int k = 0; k < 12; k++)
            h = (h ^ m[k]) * 16777619u;
    }
    return h | 1;
}
#endif

static void prep_lights_cached(void);
void gx_prep_lights(void) { prep_lights_cached(); }

/* lit color of channel ch (rgb and alpha), needs gx_prep_lights() */
void gx_light_color(const GXRawVertex *in, int ch, float out[4])
{
    float p4[4] = {in->pos[0], in->pos[1], in->pos[2], 1.0f}, view[3], n[3] = {0, 0, 0};
    if (s_comp[ch][0].n | s_comp[ch][1].n)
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
static uint32_t s_cap, s_verts_cap, s_tri_cap;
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

#ifdef __3DS__
/* ---------------------------------------------- arrays -> TLVert directly
 * One attribute at a time over a whole primitive: the format and the kind of
 * index are decided once, and the loop that runs is a few instructions. */

static uint8_t byte_of(float f) { return (uint8_t)(f <= 0 ? 0 : f >= 1 ? 255 : f * 255.0f + 0.5f); }
static inline uint32_t mul8(uint32_t a, uint32_t b) { uint32_t t = a * b + 128; return (t + (t >> 8)) >> 8; }

int gx_tl_color(int ch, TLSpec *sp)
{
    sp->chan = (uint8_t)ch;
    sp->vrgb = sp->va = sp->scale = 0;
    memset(sp->mcol, 0, 4);
    memset(sp->amb, 255, 4);
    if (ch >= s_xp.nchan)
        return 1;
    for (int al = 0; al < 2; al++) {
        uint32_t cc = s_xp.cc[ch][al];
        int from_vertex = cc & 1;
        if ((cc & 2) && (cc & (LIGHT_MASK | 0x40)))
            return 0;                       /* a light, or ambient from the vertex */
        if (al) sp->va = (uint8_t)from_vertex;
        else sp->vrgb = (uint8_t)from_vertex;
        for (int k = al ? 3 : 0; k < (al ? 4 : 3); k++) {
            uint8_t amb = cc & 2 ? byte_of(s_xp.amb[ch][k]) : 255;
            if (from_vertex) {
                sp->amb[k] = amb;
                sp->scale |= amb != 255;
            } else {
                sp->mcol[k] = (uint8_t)mul8(byte_of(s_xp.mat[ch][k]), amb);
            }
        }
    }
    return 1;
}

int gx_tl_can(const VtxPlan *pl, const TLSpec *sp)
{
    if (!pl->pos.type || pl->pos.n < 2)
        return 0;
    for (int u = 0; u < 3; u++) {
        uint32_t row = sp->row[u];
        if (row == 0xFF || row == 0 || row >= 5)
            continue;
        if (row == 2 || !pl->nrm.type || pl->nrm_idx3 || (row > 2 && pl->nrm.n != 9))
            return 0;
    }
    return 1;
}

/* matrix rows the primitive uses; 1: it carries matrix indices itself */
int gx_tl_rows(const VtxPlan *pl, const TLSpec *sp, const uint8_t *data, uint32_t count, uint64_t rows[2])
{
#define ROWS3(b) do { uint32_t b_ = (b); for (uint32_t r_ = b_; r_ < b_ + 3 && r_ < 66; r_++) \
                          rows[r_ >> 6] |= 1ull << (r_ & 63); } while (0)
    rows[0] = rows[1] = 0;
    uint32_t vs = pl->vsize;
    if (pl->pnmtx_direct) {
        uint32_t last = ~0u;
        const uint8_t *s = data;
        for (uint32_t i = 0; i < count; i++, s += vs)
            if (*s != last) {
                last = *s;
                ROWS3(last & 63);
            }
    } else {
        ROWS3(s_xp.pnmtx);
    }
    for (int u = 0; u < 3; u++) {
        if (sp->row[u] == 0xFF)
            continue;
        uint32_t c = sp->coord[u];
        if ((pl->texmtx_direct >> c) & 1) {
            const uint8_t *s = data + pl->pnmtx_direct + __builtin_popcount(pl->texmtx_direct & ((1u << c) - 1));
            uint32_t last = ~0u;
            for (uint32_t i = 0; i < count; i++, s += vs)
                if (*s != last) {
                    last = *s;
                    ROWS3(last & 63);
                }
        } else {
            ROWS3(s_xp.texmtx[c]);
        }
    }
#undef ROWS3
    return (pl->pnmtx_direct | pl->texmtx_direct) != 0;
}

#define INLINE static inline __attribute__((always_inline))

/* runs `body` with p at the attribute of each vertex and d at its place in
 * the output; the next vertex's data is asked for ahead of time */
#define EACH_VERTEX(type, off, array, body) do { \
    const uint8_t *s_ = data + (off), *p; \
    uint32_t n_ = count; \
    if ((type) == 1) { \
        for (; n_; n_--, s_ += vs, d += sizeof(TLVert)) { p = s_; body; } \
    } else { \
        const uint8_t *base_ = pl->abase[array]; \
        const uint32_t st_ = pl->astride[array]; \
        if ((type) == 3) { \
            p = base_ + gx_be16(s_) * st_; \
            for (;; d += sizeof(TLVert)) { \
                const uint8_t *q_ = p; \
                if (n_ > 1) { s_ += vs; q_ = base_ + gx_be16(s_) * st_; __builtin_prefetch(q_ + skip); } \
                body; \
                if (!--n_) break; \
                p = q_; \
            } \
        } else { \
            for (; n_; n_--, s_ += vs, d += sizeof(TLVert)) { p = base_ + s_[0] * st_; body; } \
        } \
    } } while (0)

INLINE uint32_t comp_word(const uint8_t *p, uint32_t fmt, int i, float scale)
{
    union { float f; uint32_t u; } v;
    if (fmt >= 4) {
        memcpy(&v.u, p + 4 * i, 4);
        return __builtin_bswap32(v.u);
    }
    if (fmt >= 2) {
        uint16_t h;
        memcpy(&h, p + 2 * i, 2);
        h = __builtin_bswap16(h);
        v.f = fmt == 3 ? (float)(int16_t)h * scale : (float)h * scale;
    } else {
        v.f = fmt == 1 ? (float)(int8_t)p[i] * scale : (float)p[i] * scale;
    }
    return v.u;
}

/* n components of an attribute, then t1 and t2 for the ones it has not got */
INLINE void fill_n(const VtxPlan *pl, const Attr *at, uint32_t off, uint32_t skip, const uint8_t *data,
                   uint32_t count, uint8_t *d, uint32_t fmt, int n, uint32_t t1, uint32_t t2)
{
    const uint32_t vs = pl->vsize;
    const float scale = at->scale;
    EACH_VERTEX(at->type, off, at->array, {
        uint32_t *w = (uint32_t *)(void *)d;
        w[0] = comp_word(p + skip, fmt, 0, scale);
        w[1] = n > 1 ? comp_word(p + skip, fmt, 1, scale) : t1;
        w[2] = n > 2 ? comp_word(p + skip, fmt, 2, scale) : t2;
    });
}

static void fill(const VtxPlan *pl, const Attr *at, uint32_t off, uint32_t skip, const uint8_t *data,
                 uint32_t count, uint8_t *d, int n, uint32_t t1, uint32_t t2)
{
#define N(f) \
        if (n == 3) fill_n(pl, at, off, skip, data, count, d, f, 3, t1, t2); \
        else if (n == 2) fill_n(pl, at, off, skip, data, count, d, f, 2, t1, t2); \
        else fill_n(pl, at, off, skip, data, count, d, f, 1, t1, t2); \
        return
    switch (at->fmt) {
    case 0: N(0);
    case 1: N(1);
    case 2: N(2);
    case 3: N(3);
    default: N(4);
    }
#undef N
}

#define ONE_F 0x3F800000u

void gx_tl_write(const VtxPlan *pl, const TLSpec *sp, const uint8_t *data, uint32_t count, TLVert *out)
{
    const uint32_t vs = pl->vsize, skip = 0;
    fill(pl, &pl->pos, pl->off_pos, 0, data, count, (uint8_t *)out->pos, pl->pos.n, 0, 0);

    /* color */
    {
        const Attr *at = &pl->col[sp->chan];
        uint8_t *d = out->col;
        if (!(sp->vrgb | sp->va) || !at->type) {
            uint8_t c[4];
            uint32_t w;
            for (int k = 0; k < 4; k++)
                c[k] = (k < 3 ? sp->vrgb : sp->va) ? sp->amb[k] : sp->mcol[k];
            memcpy(&w, c, 4);
            for (uint32_t i = 0; i < count; i++)
                *(uint32_t *)(void *)out[i].col = w;
        } else if (at->fmt >= 5 && sp->vrgb && sp->va && !sp->scale) {
            EACH_VERTEX(at->type, pl->off_col[sp->chan], at->array, memcpy(d, p, 4));
        } else {
            const uint32_t fmt = at->fmt;
            EACH_VERTEX(at->type, pl->off_col[sp->chan], at->array, {
                uint8_t c[4];
                read_color8(p, fmt, c);
                if (sp->vrgb) {
                    d[0] = (uint8_t)mul8(c[0], sp->amb[0]);
                    d[1] = (uint8_t)mul8(c[1], sp->amb[1]);
                    d[2] = (uint8_t)mul8(c[2], sp->amb[2]);
                } else {
                    memcpy(d, sp->mcol, 3);
                }
                d[3] = sp->va ? (uint8_t)mul8(c[3], sp->amb[3]) : sp->mcol[3];
            });
        }
    }

    /* matrix rows */
    {
        uint8_t m[4] = {(uint8_t)s_xp.pnmtx, TL_IDENTITY, TL_IDENTITY, TL_IDENTITY};
        for (int u = 0; u < 3; u++)
            if (sp->row[u] != 0xFF)
                m[1 + u] = (uint8_t)s_xp.texmtx[sp->coord[u]];
        uint32_t w;
        memcpy(&w, m, 4);
        for (uint32_t i = 0; i < count; i++)
            *(uint32_t *)(void *)out[i].mtx = w;
        if (pl->pnmtx_direct)
            for (uint32_t i = 0; i < count; i++)
                out[i].mtx[0] = data[i * vs] & 63;
        if (pl->texmtx_direct)
            for (int u = 0; u < 3; u++) {
                uint32_t c = sp->coord[u];
                if (sp->row[u] == 0xFF || !((pl->texmtx_direct >> c) & 1))
                    continue;
                const uint8_t *s = data + pl->pnmtx_direct + __builtin_popcount(pl->texmtx_direct & ((1u << c) - 1));
                for (uint32_t i = 0; i < count; i++)
                    out[i].mtx[1 + u] = s[i * vs] & 63;
            }
    }

    /* texture coordinate sources */
    for (int u = 0; u < 3; u++) {
        uint32_t row = sp->row[u];
        uint8_t *d = (uint8_t *)out->src[u];
        int n;
        if (row == 0) {
            n = sp->z[u] ? pl->pos.n : 2;
            fill(pl, &pl->pos, pl->off_pos, 0, data, count, d, n, 0, sp->z[u] ? 0 : ONE_F);
        } else if (row < 5) {
            uint32_t k = row == 1 ? 0 : row - 2;
            n = sp->z[u] ? 3 : 2;
            fill(pl, &pl->nrm, pl->off_nrm, k * 3 * comp_size(pl->nrm.fmt), data, count, d, n, 0, ONE_F);
        } else if (row <= 12 && pl->tex[row - 5].type) {
            const Attr *at = &pl->tex[row - 5];
            fill(pl, at, pl->off_tex[row - 5], 0, data, count, d, at->n, 0, ONE_F);
        } else {
            for (uint32_t i = 0; i < count; i++) {
                uint32_t *w = (uint32_t *)(void *)out[i].src[u];
                w[0] = w[1] = 0;
                w[2] = ONE_F;
            }
        }
    }
}

uint32_t gx_tl_mtx(const TLSpec *sp)
{
    uint8_t m[4] = {(uint8_t)s_xp.pnmtx, TL_IDENTITY, TL_IDENTITY, TL_IDENTITY};
    uint32_t w;
    for (int u = 0; u < 3; u++)
        if (sp->row[u] != 0xFF)
            m[1 + u] = (uint8_t)s_xp.texmtx[sp->coord[u]];
    memcpy(&w, m, 4);
    return w;
}

/* ------------------------------------------------- display lists as models */

uint32_t gx_plan_key(int vat, const VtxPlan **pl)
{
    *pl = draw_setup(vat);
    return (*pl)->key;
}

float gx_plan_src_scale(const VtxPlan *pl, int row)
{
    const Attr *at = row == 0 ? &pl->pos : row < 5 ? &pl->nrm : &pl->tex[row - 5];
    return at->type && at->fmt < 4 ? at->scale : 0;
}

int gx_plan_has_color(const VtxPlan *pl, int ch) { return pl->col[ch].type != 0; }
int gx_plan_own_mtx(const VtxPlan *pl) { return (pl->pnmtx_direct | pl->texmtx_direct) != 0; }

#define IS_LOAD(op) ((op) == 0x20 || (op) == 0x28 || (op) == 0x30 || (op) == 0x38)

int gx_list_vat(const uint8_t *src, uint32_t size)
{
    while (size > 5 && (!*src || IS_LOAD(*src))) {
        uint32_t n = *src ? 5 : 1;
        src += n;
        size -= n;
    }
    return size > 3 && *src >= 0x80 && *src < 0xC0 ? *src & 7 : -1;
}

int gx_list_next(const GXList *li, const uint8_t **p, const uint8_t *end, GXListItem *it)
{
    const uint8_t *q = *p;
    while (q < end && !*q)
        q++;
    if (end - q < 3)
        return 0;
    it->load = 0;
    if (IS_LOAD(*q)) {
        it->load = *q;
        it->val = gx_be32(q + 1);
        *p = q + 5;
        return 1;
    }
    it->prim = (*q >> 3) & 7;
    it->count = gx_be16(q + 1);
    it->data = q + 3;
    *p = q + 3 + it->count * li->pl->vsize;
    return 1;
}

/* 0: something else than primitives of one format and matrix loads in it. With `ranges`, also
 * finds the memory the vertices are read from. */
int gx_list_scan(uint32_t addr, const uint8_t *src, uint32_t size, GXList *li, int ranges)
{
    const uint8_t *p = src, *end = src + size;
    li->nprims = li->nverts = li->nidx = li->nranges = li->nloads = li->nparts = 0;
    int fresh = 1;
    li->vat = gx_list_vat(src, size);
    if (li->vat < 0)
        return 0;
    const VtxPlan *pl = li->pl = draw_setup(li->vat);
    uint32_t lo[12], hi[12];
    for (int i = 0; i < 12; i++) {
        lo[i] = ~0u;
        hi[i] = 0;
    }
    while (p < end) {
        if (!*p) {
            p++;
            continue;
        }
        if (IS_LOAD(*p)) {
            /* a position, normal or texture matrix; nothing the setup reads */
            if (end - p < 5 || (gx_be16(p + 3) & 0xFFF) >= 0x500)
                return 0;
            li->nloads++;
            fresh = 1;
            p += 5;
            continue;
        }
        if (*p < 0x80 || *p >= 0xC0 || (*p & 7) != li->vat || end - p < 3)
            return 0;
        int prim = (*p >> 3) & 7;
        uint32_t n = gx_be16(p + 1);
        const uint8_t *data = p + 3;
        if ((uint32_t)(end - data) < n * pl->vsize)
            return 0;
        p = data + n * pl->vsize;
        uint32_t ntri = prim <= 1 ? n / 4 * 2 : prim == 2 ? n / 3 : prim <= 4 ? (n >= 3 ? n - 2 : 0) : 0;
        if (!ntri)
            continue;
        li->nparts += (uint32_t)fresh;
        fresh = 0;
        li->nprims++;
        li->nverts += n;
        li->nidx += ntri * 3;
        for (int i = 0; ranges && i < 12; i++) {
            const Attr *at = array_attr(pl, i);
            uint32_t off = i == 0 ? pl->off_pos : i == 1 ? pl->off_nrm : i < 4 ? pl->off_col[i - 2] : pl->off_tex[i - 4];
            if (at->type < 2)
                continue;
            const uint8_t *s = data + off;
            for (uint32_t k = 0; k < n; k++, s += pl->vsize) {
                uint32_t x = at->type == 2 ? s[0] : gx_be16(s);
                if (x < lo[i]) lo[i] = x;
                if (x > hi[i]) hi[i] = x;
            }
        }
    }
    if (ranges) {
        li->range[0].addr = addr;
        li->range[0].len = size;
        li->nranges = 1;
        for (int i = 0; i < 12; i++) {
            const Attr *at = array_attr(pl, i);
            if (lo[i] > hi[i])
                continue;
            li->range[li->nranges].addr = g_gx.cp_array_base[i] + lo[i] * pl->astride[i];
            li->range[li->nranges].len = (hi[i] - lo[i]) * pl->astride[i] + at->size;
            li->nranges++;
        }
    }
    return li->nprims != 0;
}
#endif

/* A cross-frame vertex cache was measured here and abandoned. 92% of display
 * lists repeat their address and size, but the game rebuilds their contents
 * every frame, so only 54% of primitives carry a payload seen before -- and
 * hashing the payload to find out cost 5% of the frame by itself. At 54% it
 * could remove about 33 ms of a 119 ms frame, short of the 69 ms that 20 fps
 * in this scene needs. See the decomposition in the session notes. */

/* Room for n elements in a buffer whose old contents do not matter: freed
 * before the new one is taken, an Old 3DS has no memory for both. */
static void *scratch(void *buf, uint32_t *cap, uint32_t n, size_t size)
{
    if (n <= *cap)
        return buf;
    free(buf);
    *cap = n + 256;
    if (!(buf = malloc(*cap * size))) {
        *cap = n;
        buf = malloc(n * size);
    }
    static int warned;
    if (!buf) {
        *cap = 0;
        if (!warned++)
            rt_log("gx: out of memory for %lu vertices, primitive dropped", (unsigned long)n);
    }
    return buf;
}

#define PART_VERTS 240

void gx_draw_primitive(uint8_t op, const uint8_t *data, uint32_t count)
{
    int vat = op & 7, prim = (op >> 3) & 7;    /* 0 quads,2 tris,3 strip,4 fan,5 lines,6 strip,7 points */
    if (!count)
        return;
    uint32_t ntri;
    switch (prim) {
    case 0: case 1: ntri = count / 4 * 2; break;
    case 2: ntri = count / 3; break;
    case 3: case 4: ntri = count >= 3 ? count - 2 : 0; break;
    default: return;                               /* lines and points: not drawn yet */
    }
    if (!ntri || gx_hidden())
        return;
#ifdef __3DS__
    if (exp_drop(count))
        return;
    if (!s_exp.no_submit && gfx_draw_direct(draw_setup(vat), data, count, prim, ntri))
        return;
    /* What follows in an open batch goes from the game's arrays straight into
     * the GPU's; the first of it takes the long way, 188 bytes a vertex. So
     * something long opens its batch with its first few vertices. Not with an
     * indirect texture, where four vertices alone mean something else. */
    static int opened;
    if (!opened && count > 24 && prim <= 3 && !(g_gx.bp[0] >> 16 & 7)) {
        uint32_t vs = gx_vertex_size(vat), n = prim == 2 ? 3 : 4, step = prim == 3 ? 2 : n;
        opened = 1;
        gx_draw_primitive(op, data, n);
        gx_draw_primitive(op, data + step * vs, count - step);
        opened = 0;
        return;
    }
    /* In parts, so that the buffers taken for the first primitives always do:
     * on an Old 3DS the heap soon has no larger piece left, and the ground of
     * the world map was dropped for it. 240 is whole quads and triangles; a
     * strip goes on from its last two vertices, an even number further. */
    if (count > PART_VERTS && prim != 4) {
        uint32_t vs = gx_vertex_size(vat), step = prim == 3 ? PART_VERTS - 2 : PART_VERTS;
        for (; count > PART_VERTS; count -= step, data += step * vs)
            gx_draw_primitive(op, data, PART_VERTS);
        gx_draw_primitive(op, data, count);
        return;
    }
#endif
    s_raw = scratch(s_raw, &s_cap, count, sizeof *s_raw);
    s_idx = scratch(s_idx, &s_idx_cap, ntri * 3, sizeof *s_idx);
    if (!s_raw || !s_idx)
        return;
#ifdef __3DS__
    g_prof_tick++;
#endif
    PROF_SBEGIN(tl);
    const VtxPlan *pl = draw_setup(vat);
    for (uint32_t i = 0; i < count; i++)
        data = load_vertex(pl, data, &s_raw[i]);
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
    PROF_SEND(tl, PROF_TL);
    uint32_t nidx = (uint32_t)(o - s_idx);
#ifdef __3DS__
    if (s_exp.no_submit)
        return;
    {
        PROF_SBEGIN(sub);
        int done = gfx_draw_raw(s_raw, count, s_idx, nidx,
                                (pl->pnmtx_direct | pl->texmtx_direct) != 0);
        PROF_SEND(sub, PROF_SUBMIT);
        if (done)
            return;
    }
#endif
    s_verts = scratch(s_verts, &s_verts_cap, count, sizeof *s_verts);
    if (!s_verts)
        return;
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
