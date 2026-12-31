/* GX (Flipper/Hollywood GPU) state as written through the command stream,
 * shared by the command processor and the render backends. Register layouts
 * follow the hardware (BP = raster/pixel, CP = vertex loader, XF = transform). */
#pragma once
#include <stdint.h>

typedef struct {
    uint32_t bp[256];
    uint32_t cp_matidx_a, cp_matidx_b;
    uint32_t cp_vcd_lo, cp_vcd_hi;
    uint32_t cp_vat[3][8];
    uint32_t cp_array_base[16], cp_array_stride[16];
    union {
        uint32_t xf_mem[0x1000]; /* matrices (0x000), normal (0x400), post (0x500), lights (0x600) */
        float xf_memf[0x1000];   /* the same words as the floats they are */
    };
    /* Bumped whenever a word of a matrix row actually changes, so a backend
     * can tell that a row it uploaded is stale with one compare instead of
     * re-reading the row. One counter per 4-word row. */
    uint32_t xf_row_gen[0x400];
    uint32_t xf_regs[0x58];      /* 0x1000..0x1057 */
    uint8_t tmem_tlut[0x80000];  /* palettes loaded with BP 0x64/0x65 */
    /* TEV registers PREV, C0-C2 (signed, /255) and konst K0-K3 (0..1), as
     * rgba. BP 0xE0-0xE7 hold either, selected by bit 23 of each write. */
    float tev_reg[4][4];
    float tev_konst[4][4];
    uint32_t tev_raw[16];        /* the same as written: 0xE0-0xE7 as registers, then as konst */
} GXState;

extern GXState g_gx;
/* bumped by writes that change draw state (BP, XF registers, CP matrix
 * indices) and by XF memory writes (matrices): equal counters, same state */
extern uint32_t g_gx_state_gen, g_gx_xfmem_gen;
/* Which registers have been written with another value: one bit each, set here
 * and cleared by the backend when it has looked. BP registers by number, then
 * the XF registers, the CP's matrix indices, and tev_raw. */
#define GXR_XF    0x100
#define GXR_MTX   (GXR_XF + 0x58)
#define GXR_TEV   0x160
#define GXR_COUNT 0x170
extern uint32_t g_gx_dirty[(GXR_COUNT + 31) / 32];
static inline uint32_t gx_reg(uint32_t r)
{
    return r < GXR_XF ? g_gx.bp[r] : r < GXR_MTX ? g_gx.xf_regs[r - GXR_XF] :
           r >= GXR_TEV ? g_gx.tev_raw[r - GXR_TEV] : r == GXR_MTX ? g_gx.cp_matidx_a : g_gx.cp_matidx_b;
}

/* Numbers in display lists, which lie at any address. The compiler makes one
 * load of the bytes, and where that crosses into the next page of memory,
 * Azahar takes the rest from whatever comes after the first page on its side:
 * a console does not. A primitive's count came out as 0 there, and the bridge
 * of world 4's map was drawn from nonsense, as a dark rectangle over a quarter
 * of the picture. */
static inline uint32_t gx_be16(const uint8_t *p)
{
    uint32_t a = p[0];
#ifdef __3DS__
    __asm__("" : "+r"(a));       /* two loads */
#endif
    return a << 8 | p[1];
}
static inline uint32_t gx_be32(const uint8_t *p)
{
    if (((uintptr_t)p & 0xFFF) > 0xFFC)
        return gx_be16(p) << 16 | gx_be16(p + 2);
    return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

/* --- XF registers (index from 0x1000) */
#define XF_NUM_COLORS    0x09
#define XF_AMBIENT0      0x0A
#define XF_MATERIAL0     0x0C
#define XF_COLOR0_CNTRL  0x0E
#define XF_ALPHA0_CNTRL  0x10
#define XF_DUALTEX       0x12
#define XF_VIEWPORT      0x1A    /* wd, ht, zrange, xorig, yorig, farz (floats) */
#define XF_PROJECTION    0x20    /* 6 params + type */
#define XF_NUM_TEXGENS   0x3F
#define XF_TEXGEN0       0x40
#define XF_POSTMTX0      0x50

/* What a draw is set up from and has been written with another value since:
 * gx_vertex.c makes those parts of its setup again, and clears it. */
extern uint32_t g_gx_vtx_dirty;
#define VD_FORMAT 1u             /* what is in a vertex, and how (CP VCD, VAT) */
#define VD_ARRAYS 2u             /* where the first 12 arrays are */
#define VD_MTX    4u             /* the matrix indices for vertices without their own */
#define VD_PROJ   8u             /* XF registers: projection, */
#define VD_CHAN   16u            /* color channels, */
#define VD_TEXGEN 32u            /* texture coordinates */

static inline float gx_xf_float(uint32_t raw) { union { uint32_t u; float f; } c = {raw}; return c.f; }

/* --- BP fields */
#define BP_GENMODE        0x00
#define BP_SCISSOR_TL     0x20
#define BP_SCISSOR_BR     0x21
#define BP_TREF(i)        (0x28 + (i) / 2)
#define BP_SSIZE(i)       (0x30 + (i) * 2)
#define BP_ZMODE          0x40
#define BP_CMODE0         0x41
#define BP_CMODE1         0x42
#define BP_PE_CONTROL     0x43
#define BP_EFB_TL         0x49
#define BP_EFB_SIZE       0x4A
#define BP_COPY_DEST      0x4B
#define BP_COIN           0x4C     /* nothing on the Wii: coins.c to gfx_c3d.c */
#define BP_COPY_STRIDE    0x4D
#define BP_COPY_YSCALE    0x4E
#define BP_CLEAR_AR       0x4F
#define BP_CLEAR_GB       0x50
#define BP_CLEAR_Z        0x51
#define BP_COPY_TRIGGER   0x52
#define BP_SCISSOR_OFFSET 0x59
#define BP_TEV_COLOR(i)   (0xC0 + (i) * 2)
#define BP_TEV_ALPHA(i)   (0xC1 + (i) * 2)
#define BP_ALPHACOMPARE   0xF3
#define BP_KSEL(i)        (0xF6 + (i))

/* texture unit n (0-7): mode0, mode1, image0, image3 (address), tlut */
#define BP_TX_MODE0(n)  ((n) < 4 ? 0x80 + (n) : 0xA0 + (n) - 4)
#define BP_TX_MODE1(n)  ((n) < 4 ? 0x84 + (n) : 0xA4 + (n) - 4)
#define BP_TX_IMAGE0(n) ((n) < 4 ? 0x88 + (n) : 0xA8 + (n) - 4)
#define BP_TX_IMAGE3(n) ((n) < 4 ? 0x94 + (n) : 0xB4 + (n) - 4)
#define BP_TX_TLUT(n)   ((n) < 4 ? 0x98 + (n) : 0xB8 + (n) - 4)

#define BITS(v, lo, n) (((v) >> (lo)) & ((1u << (n)) - 1))
/* Both sides of every face culled: how the game hides a part of a model, such
 * as the hair under a cap. */
static inline int gx_hidden(void) { return BITS(g_gx.bp[BP_GENMODE], 14, 2) == 3; }

/* BP_COIN: the next copy is of a coin (bit 8: which) at one of 32 angles (bits
 * 0-4), to be kept; or it is no copy, but that kept picture put in its place */
#define COIN_NEW        0x8000u
#define COIN_USE        0x4000u
extern volatile uint32_t g_coin_have[2];  /* angles there are pictures of */
extern volatile uint32_t g_tilesets;      /* tilesets made from the game's memory so far */

/* --- Transformed vertex handed to the render backends */
typedef struct {
    float pos[4];        /* clip space */
    float color[2][4];   /* lit channel colors, 0..1 */
    float tex[8][3];     /* s, t, q (normalized texture space) */
} GXVertex;

/* Decoded texture ready for sampling / upload */
typedef struct {
    uint32_t key;        /* cache identity */
    uint16_t width, height;
    uint32_t *rgba;      /* width*height, 0xAABBGGRR in memory (R first) */
    uint32_t last_use;
} GXTexture;

/* --- gx_vertex.c */
void gx_draw_primitive(uint8_t op, const uint8_t *data, uint32_t count);
extern uint32_t g_dl_stats[3];       /* display-list calls, bytes */
extern uint32_t g_vtx_stats[24];
extern uint32_t g_last_index[16];      /* per-vertex work breakdown, see gx_vertex.c */
extern uint32_t g_gfx_prims_last;
extern int g_gfx_skip_frame;
extern uint32_t g_gfx_loads;          /* frame_skip.c */
extern int g_gfx_hold;
extern uint32_t g_gfx_prims_seen;    /* primitives offered this frame */
extern int g_gfx_keep;               /* primitives kept per 16; 16 = all */         /* this frame is simulated but not drawn */    /* primitives in the frame just presented */
uint32_t gx_vertex_size(int vat);

/* model space vertex as read by the vertex loader */
typedef struct {
    uint32_t pnmtx;
    uint32_t texmtx[8];
    float pos[3];
    float nrm[3][3];       /* normal, binormal, tangent */
    float col[2][4];
    uint8_t col8[2][4];    /* the same colors as bytes */
    float tex[8][2];
} GXRawVertex;
/* texture coordinate generation i on the CPU (regular texgens: matrix of a
 * position, normal or texture coordinate source) */
void gx_texgen(const GXRawVertex *in, int i, float out[3]);
/* lit vertex color of channel ch; gx_prep_lights() first, once per draw */
void gx_prep_lights(void);
void gx_light_color(const GXRawVertex *in, int ch, float out[4]);
/* color channel ch as transform() computes it, lit or not */
void gx_chan_color(const GXRawVertex *in, int ch, float out[4]);

/* --- gx_texture.c */
const GXTexture *gx_get_texture(int unit);
const GXTexture *gx_get_texture_key(int unit);   /* pixels may have been dropped */
void gx_texture_drop(const GXTexture *t);
void gx_texture_invalidate(void);
uint32_t gx_texture_gen(void);                   /* counts those */
void gx_texture_frame(void);

/* --- render backend (gfx_soft.c / gfx_c3d.c) */
void gfx_init(void);
/* unique transformed vertices plus a triangle list of indices into them */
void gfx_draw_indexed(const GXVertex *v, uint32_t nverts, const uint32_t *idx, uint32_t nidx);
/* for backends that only take triangle lists */
void gx_expand_indexed(const GXVertex *v, const uint32_t *idx, uint32_t nidx,
                       void (*draw)(const GXVertex *, uint32_t));
void gfx_draw_triangles(const GXVertex *v, uint32_t count);   /* count vertices, 3 per triangle */
#ifdef __3DS__
/* model space vertices, transformed by the GPU; 0: the draw needs the CPU
 * transform (color and emboss texgens) */
/* mtx_per_vertex: the vertex format carries a matrix index per vertex, so the
 * indices in v[] may differ between vertices. When it is 0 every vertex of the
 * draw holds the same indices and v[0] speaks for all of them. */
int gfx_draw_raw(const GXRawVertex *v, uint32_t nverts, const uint32_t *idx, uint32_t nidx,
                 int mtx_per_vertex);
/* What the fragment pipeline will actually read of a transformed vertex. The
 * PICA samples at most 3 texture coordinates and one rasterized color channel,
 * where GX computes up to 8 texgens and 2 channels; the CPU transform skips
 * the rest. Derived from the TEV stage configuration only. */
typedef struct {
    uint32_t tex;      /* bit i: texgen i is sampled */
    uint32_t chan;     /* bit i: color channel i is rasterized */
} GXCpuNeed;
void gfx_cpu_need(GXCpuNeed *need);
/* CPU transform counters: primitives, texgens set up, texgens actually
 * computed. Says whether narrowing the transform to the sampled outputs is
 * worth anything on this game's draws, which decides where to optimize next. */
extern uint32_t g_gx_tl_stats[3];
int gfx_cpu_tl(void);

/* The vertex the GPU transform draws with (vshader_tl.v.pica) */
typedef struct {
    float pos[3];
    uint8_t col[4];
    uint8_t mtx[4];               /* matrix rows: position, texture matrix of units 0-2.
                                   * Bytes, not floats: these are row indices, at most
                                   * TL_IDENTITY (66), and the PICA hands an unsigned-byte
                                   * attribute to the shader as that same whole number --
                                   * it does not normalise, which is why the colour above
                                   * arrives as 0..255. Saves 12 bytes of the 68, and the
                                   * shader needs no change. */
    float src[3][3];              /* texgen source per unit */
} TLVert;
#define TL_IDENTITY 66

/* What an open batch wants of every vertex, for the direct path from the
 * vertex arrays to TLVert (gx_vertex.c). */
typedef struct {
    int on;                       /* the batch can take it */
    uint8_t row[3];               /* per unit: texgen source row, 0xFF constant (0, 0, 1) */
    uint8_t z[3];                 /* its third component is the source's, not 1 */
    uint8_t coord[3];             /* its texgen: which texture matrix index */
    uint8_t chan, vrgb, va;       /* color: channel; rgb, alpha from the vertex? */
    uint8_t mcol[4];              /* ... else these */
    uint8_t scale;                /* multiply by amb */
    uint8_t amb[4];
} TLSpec;
struct VtxPlan;
/* color channel ch of the current state for the direct path; 0: it has lights
 * or another case left to the general path */
int gx_tl_color(int ch, TLSpec *sp);
int gx_tl_can(const struct VtxPlan *pl, const TLSpec *sp);
int gx_tl_rows(const struct VtxPlan *pl, const TLSpec *sp, const uint8_t *data, uint32_t count, uint64_t rows[2]);
void gx_tl_write(const struct VtxPlan *pl, const TLSpec *sp, const uint8_t *data, uint32_t count, TLVert *out);
/* texture coordinate i of one vertex, and what goes into it besides the vertex
 * (0: matrices named by the vertices themselves) */
const uint8_t *gx_vertex_texgen(const struct VtxPlan *pl, const uint8_t *data, int i, float out[3]);
uint32_t gx_texgen_state(const struct VtxPlan *pl, int i);
/* A display list that holds nothing but primitives of one vertex format and the
 * matrix loads of an animated model's bones (all of a model's do), looked at
 * without drawing it. */
#define LIST_RANGES 13
typedef struct {
    int vat;
    const struct VtxPlan *pl;
    uint32_t nprims, nverts, nidx;
    uint32_t nloads, nparts;      /* indexed matrix loads; runs of primitives between them */
    uint32_t nranges;             /* guest memory the vertices come from: the list, */
    struct { uint32_t addr, len; } range[LIST_RANGES];      /* and part of each array */
} GXList;
int gx_list_vat(const uint8_t *src, uint32_t size);          /* -1: not such a list */
int gx_list_scan(uint32_t addr, const uint8_t *src, uint32_t size, GXList *li, int ranges);
typedef struct {
    uint8_t load;                 /* not 0: an indexed load, its opcode and operand */
    uint32_t val;
    const uint8_t *data;          /* else a primitive: vertices, how many, type */
    uint32_t count;
    int prim;
} GXListItem;
int gx_list_next(const GXList *li, const uint8_t **p, const uint8_t *end, GXListItem *it);  /* 0: the end */
void gx_indexed_load(uint8_t op, uint32_t v);    /* gx.c */
uint32_t gx_plan_key(int vat, const struct VtxPlan **pl);
int gx_plan_own_mtx(const struct VtxPlan *pl);
float gx_plan_src_scale(const struct VtxPlan *pl, int row);   /* of a fixed point texgen source; 0: floats */
int gx_plan_has_color(const struct VtxPlan *pl, int ch);
uint32_t gx_tl_mtx(const TLSpec *sp);     /* the vertices' matrix rows, as TLVert::mtx */
int gfx_draw_list(uint32_t addr, const uint8_t *src, uint32_t size, uint32_t have);
/* gx_texture.c: written since `seen`? and hashes of texture or vertex data */
uint32_t gx_wr_gen(void);
int gx_written_since(uint32_t addr, uint32_t len, uint32_t seen);
uint32_t gx_hash(const uint8_t *p, uint32_t n);
/* 1: drawn */
int gfx_draw_direct(const struct VtxPlan *pl, const uint8_t *data, uint32_t count, int prim, uint32_t ntri);
#endif
void gfx_efb_copy(uint32_t trigger);                         /* BP 0x52 */
void gfx_present(void);
void gfx_texture_will_change(void);  /* a decoded texture is about to be replaced */
