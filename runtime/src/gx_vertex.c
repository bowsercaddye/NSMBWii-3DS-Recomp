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

static void rd_u16(const uint8_t *p, float scale, int n, float *out)
{
    for (int i = 0; i < n; i++)
        out[i] = (uint16_t)(p[2 * i] << 8 | p[2 * i + 1]) * scale;
}

static void rd_s16(const uint8_t *p, float scale, int n, float *out)
{
    for (int i = 0; i < n; i++)
        out[i] = (int16_t)(p[2 * i] << 8 | p[2 * i + 1]) * scale;
}

static void rd_f32(const uint8_t *p, float scale, int n, float *out)
{
    (void)scale;
    for (int i = 0; i < n; i++)
        out[i] = gx_xf_float((uint32_t)p[4 * i] << 24 | p[4 * i + 1] << 16 | p[4 * i + 2] << 8 | p[4 * i + 3]);
}

static const CompReader k_readers[8] = {rd_u8, rd_s8, rd_u16, rd_s16, rd_f32, rd_f32, rd_f32, rd_f32};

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

/* pointer to attribute data: direct (in the stream) or indexed (array) */
static const uint8_t *attr_ptr(uint32_t type, const uint8_t **cur, int array, uint8_t *tmp, uint32_t size)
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
    (void)tmp;
    (void)size;
    /* MEM1/MEM2 are contiguous on the host: read the attribute in place */
    return host_ptr((g_gx.cp_array_base[array] + index * g_gx.cp_array_stride[array]) | 0x80000000u);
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
} VtxPlan;

static VtxPlan s_vplan[8];
int g_gx_vtx_dirty = 1;

static struct {
    float P[6];
    int persp, nchan, ngen, dual, need_normal;
    uint32_t cc[2][2];                      /* [channel][color, alpha] control */
    float mat[2][4], amb[2][4];
    uint32_t gen[8], post[8];
    uint32_t pnmtx, texmtx[8];              /* defaults from CP matidx */
    uint32_t src_tex;                       /* bit i: raw tex coord i is read */
    int src_nrm;                            /* any of nrm[0..2] is read */
    int narrow;                             /* skip loading what nothing reads */
} s_xp;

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
        v = gfx_cpu_tl() && !rt_debug_flag("no_narrow_load");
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

    /* What the CPU transform will actually read of a loaded vertex. Only a
     * regular texgen reads a raw source; emboss and color texgens read outputs
     * transform() has already computed. Clearing the tex slots and the normal
     * that nothing reads is most of load_vertex's cost, so when the CPU
     * transform is the only consumer of a raw vertex -- which is exactly what
     * cpu_tl means, since gfx_draw_raw then never takes a draw -- skip it. */
    s_xp.src_tex = 0;
    s_xp.src_nrm = s_xp.need_normal;
    for (int i = 0; i < s_xp.ngen; i++) {
        uint32_t type = BITS(s_xp.gen[i], 4, 3);
        if (type >= 1 && type <= 3)
            continue;
        uint32_t row = BITS(s_xp.gen[i], 7, 5);
        if (row >= 5 && row <= 12)
            s_xp.src_tex |= 1u << (row - 5);
        else if (row == 1 || row == 3 || row == 4)
            s_xp.src_nrm = 1;
    }
#ifdef __3DS__
    s_xp.narrow = narrow_load();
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

uint32_t gx_vertex_size(int vat) { return draw_setup(vat)->vsize; }

static const uint8_t *load_vertex(const VtxPlan *pl, const uint8_t *p, RawVertex *v)
{
    uint8_t tmp[64];
    v->pnmtx = s_xp.pnmtx;
    /* texgen i reads texmtx[i] only for i < ngen, and so does every backend */
    memcpy(v->texmtx, s_xp.texmtx,
           s_xp.narrow ? (size_t)s_xp.ngen * sizeof *s_xp.texmtx : sizeof v->texmtx);
    if (pl->pnmtx_direct)
        v->pnmtx = *p++ & 63;
    if (pl->texmtx_direct)
        for (int i = 0; i < 8; i++)
            if ((pl->texmtx_direct >> i) & 1)
                v->texmtx[i] = *p++ & 63;

    v->pos[2] = 0;
    if (pl->pos.type)
        pl->pos.rd(attr_ptr(pl->pos.type, &p, 0, tmp, pl->pos.size), pl->pos.scale, pl->pos.n, v->pos);
    if (pl->nrm.type) {
        if (pl->nrm_idx3) {
            for (int k = 0; k < 3; k++)
                pl->nrm.rd(attr_ptr(pl->nrm.type, &p, 1, tmp, pl->nrm.size), pl->nrm.scale, 3, v->nrm[k]);
        } else {
            pl->nrm.rd(attr_ptr(pl->nrm.type, &p, 1, tmp, pl->nrm.size), pl->nrm.scale, pl->nrm.n, v->nrm[0]);
            if (pl->nrm.n == 3)
                memset(v->nrm[1], 0, sizeof v->nrm[1] * 2);
        }
    } else if (!s_xp.narrow || s_xp.src_nrm) {
        memset(v->nrm, 0, sizeof v->nrm);
    }
    for (int i = 0; i < 2; i++) {
        const Attr *at = &pl->col[i];
        if (at->type)
            read_color(attr_ptr(at->type, &p, at->array, tmp, at->size), at->fmt, v->col8[i], v->col[i]);
        else {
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
            at->rd(attr_ptr(at->type, &p, at->array, tmp, at->size), at->scale, at->n, v->tex[i]);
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
    if (count > s_cap) {
        s_cap = count + 256;
        s_verts = realloc(s_verts, s_cap * sizeof *s_verts);
        s_raw = realloc(s_raw, s_cap * sizeof *s_raw);
    }
#ifdef __3DS__
    g_prof_tick++;
#endif
    PROF_SBEGIN(tl);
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
    PROF_SEND(tl, PROF_TL);
    uint32_t nidx = (uint32_t)(o - s_idx);
#ifdef __3DS__
    {
        PROF_SBEGIN(sub);
        int done = gfx_draw_raw(s_raw, count, s_idx, nidx, pl->texmtx_direct != 0);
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
