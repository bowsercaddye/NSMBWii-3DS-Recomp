/* 3DS render backend (citro3d / PICA200).
 *
 * The EFB is a 512x512 RGBA8 render-target texture in which the picture lies
 * on its side, as the top screen's memory has it, and at the size it has there
 * (EfbMap). Vertices come transformed from gx_vertex.c and are mapped to that
 * space on the CPU; GX depth d (0 near) becomes z_ndc = d - 1, so the PICA's
 * reversed depth stores 1 - d.
 * A copy to XFB is a transfer of the EFB to the top screen; copies to textures
 * render the EFB region into a GPU texture registered under the destination
 * address.
 * The TEV is translated to the 6 PICA combiner stages (approximate where the
 * PICA has no equivalent). */
#ifdef __3DS__
#include <3ds.h>
#include <citro3d.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <malloc.h>
#include "runtime.h"
#include "guest_ram.h"
#include "platform.h"
#include "gx_state.h"
#include "menu.h"
#include "net.h"
#include "vshader_shbin.h"
#include "vshader_tl_shbin.h"

#define EFB_W 640
#define EFB_H 528
#define RT_SIZE 512
#define SCREEN_W 400
#define SCREEN_H 240

/* Slots are CVert-sized; a GPU-transform vertex is a 68-byte TLVert, so it
 * takes ceil(68/56) of them -- 1.21 slots each. The heaviest measured scene
 * draws ~91,600 vertices a frame, which is ~111,200 slots: at 60,000 the
 * buffer filled mid-frame and ensure_space() paid a full GPU sync (one
 * "mid-frame split" per frame in the [tl] line). 120,000 slots hold the whole
 * frame, for 6.7 MB of the ~29 MB of linear memory free at startup. */
#define VBUF_VERTS (g_old3ds ? 28000u : 120000u)   /* Old 3DS: heavy frames split; most of a scene
                                                    * is in the model cache, not here */

typedef struct {
    float pos[4];
    float col[4];
    float tc[3][2];
} CVert;

static DVLB_s *s_dvlb, *s_dvlb_tl;
static shaderProgram_s s_prog, s_prog_tl;
static C3D_AttrInfo s_attr, s_attr_tl;
static int s_cur_prog;            /* 0 passthrough, 1 GPU transform, 2 the same with a model's layout */
/* What has changed since the state was last set up, by what depends on it: a
 * scene full of effects changes the state 300 times a picture, and nearly every
 * time only a texture or two colours, where a whole setup used to follow. */
enum {
    G_UNIT0 = 1,                  /* also 2 and 4: the texture of one unit */
    G_TEX = 8,                    /* which textures from where, and all that comes with them */
    G_TEV = 16, G_PE = 32, G_SCISSOR = 64,
    G_GEN = 128, G_POST = 256,    /* texgens; post matrices */
    G_PROJ = 512,
    G_COLOR = 1024,               /* the vertices' colours: an open batch goes on with others */
    G_ALL = 2047
};
static uint32_t s_todo = G_ALL;   /* the batch's own setup is behind in these */
static uint32_t s_gpu = G_ALL;    /* and what the GPU was given in these */
static int s_env_ok;              /* the GPU has the combiners s_env holds */
static uint32_t s_tl_count[7];    /* primitives per path, mid-frame splits, GPU draws; per 120 frames */
static uint32_t s_tl_verts[3];    /* GPU transform vertices, of them with an indirect lookup, written directly */
/* Primitives in the frame just presented. The intro auto-advance in
 * hle_input.c reads it to know when a level is finally on screen: menus and
 * the title draw a few hundred, a course draws twelve thousand. */
uint32_t g_gfx_prims_last;
static uint32_t s_prims_cur;
static void gfx_prim_counted(void) { s_prims_cur++; }
/* what a look at the state found: nothing written, nothing that matters
 * changed, something did. And how often each group had to be set up. */
static uint32_t s_look[3], s_ngroup[11];
static void batch_flush(void);

/* GPU transform: vertex layout and uniform locations (vshader_tl.v.pica) */


static struct {
    int mtx, post, proj, tcs, colscale, srcscale, b_proj, b_dual, b_norm, b_use, b_flat;
    uint32_t gen[66];             /* xf_row_gen of the matrix row the GPU holds */
    uint8_t valid[66];
} s_tl;

/* The GPU transform's draws write their own commands: citro3d takes 4,000
 * instructions for one, a fifth of all the graphics thread did on the map,
 * most of it to look for constants that changed and to add commands singly.
 * These are the commands it would write, in its order. It still keeps the rest
 * of the state (C3Di_UpdateContext), and does the first draw into each target,
 * which tells it that there is something to flush. */
void C3Di_UpdateContext(void);
static int s_fresh;               /* nothing drawn into this target yet */
static uint32_t s_bools, s_bools_sent;
static uint32_t s_phys;           /* linear memory: address for the GPU's registers less the CPU's */

static inline u32 *cmd_words(uint32_t n)
{
    u32 *p = gpuCmdBuf + gpuCmdBufOffset;      /* room: CMD_SPARE */
    gpuCmdBufOffset += n;
    return p;
}

/* n constants of the vertex shader from `loc` on */
static void unifs(int loc, const float *f, uint32_t n)
{
    u32 *p = cmd_words(4 * n + 4);
    typedef float __attribute__((may_alias)) word;     /* the buffer is u32 to everyone else */
    word *w = (word *)p;
    p[0] = (u32)loc | 1u << 31;                /* as floats */
    p[1] = 0x000F02C0;
    w[2] = f[3];
    p[3] = 0x000F02C1 | (4 * n - 1) << 20;
    w[4] = f[2]; w[5] = f[1]; w[6] = f[0];
    for (w += 7, f += 4; --n; w += 4, f += 4) {
        w[0] = f[3]; w[1] = f[2]; w[2] = f[1]; w[3] = f[0];
    }
    w[0] = 0;                                  /* commands are 8 bytes aligned */
}
static void unif4(int loc, const float *f) { unifs(loc, f, 1); }
static void unif_bool(int loc, int on)
{
    uint32_t bit = 1u << (loc - 0x68);         /* libctru numbers them from there */
    s_bools = on ? s_bools | bit : s_bools & ~bit;
}

static void use_program(int tl)
{
    if (!tl)
        s_todo = G_ALL;
    if (s_cur_prog == tl)
        return;
    s_cur_prog = tl;
    s_bools_sent = ~0u;
    C3D_BindProgram(tl ? &s_prog_tl : &s_prog);
    C3D_SetAttrInfo(tl ? &s_attr_tl : &s_attr);
}
static C3D_Tex s_efb_tex;
static C3D_RenderTarget *s_efb_rt, *s_screen;

/* Where the EFB's pixels are in the target: (ex, ey) at x = top - ey * ky,
 * y = RT_SIZE - ex * kx, so that the target's memory begins with the left
 * column of the picture, from the bottom up, like the screen's.
 *
 * The picture has the screen's own size there and goes to the screen without
 * being drawn once more. On the consoles the pixels are what the GPU spends its
 * time on: 26 ms for a course at 0.75 (480x342 for the picture, and then the
 * whole screen again), of which 21 went with the pixels. "Fine" in the menu
 * brings that size back.
 *
 * Below the picture, from row s_rows on, the game draws the little textures it
 * copies out of the EFB (coins, moving tiles), while the picture above is being
 * made. They have a scale of their own, as fine as there is room for. */
typedef struct { float kx, ky, top; } EfbMap;
static EfbMap s_map[2];                       /* the picture; the strip below it */
static int s_xfb_w = EFB_W, s_xfb_h = 456;    /* size of the last picture shown */
static int s_cols, s_rows, s_fine;            /* and what s_map was made for */

static void efb_maps(void)
{
    s_cols = s_xfb_w;
    s_rows = s_xfb_h;
    s_fine = g_opt_fine;
    s_map[0].kx = s_fine ? 0.75f : (float)SCREEN_W / s_cols;
    s_map[0].ky = s_fine ? 0.75f : (float)SCREEN_H / s_rows;
    s_map[0].top = s_rows * s_map[0].ky;
    s_map[1].kx = (float)RT_SIZE / EFB_W;
    s_map[1].ky = 1.0f;
    s_map[1].top = ceilf(s_map[0].top) + EFB_H;
}

static const EfbMap *efb_map(int y) { return &s_map[y >= s_rows]; }
static CVert *s_vbuf;
static uint32_t s_vpos, s_vend;    /* this picture's part of it: next free slot, end */
/* A heavy frame''+chr(39)+''s ~12,200 primitives average 7.5 vertices each, and a strip of
 * n vertices costs (n-2)*3 indices -- about 2.2 per vertex, so ~200,000 for the
 * ~91,600 vertices of the heaviest measured scene. At 180,000 the index buffer
 * overflowed and ensure_space() split the frame even once the vertex buffer was
 * large enough to hold it; both have to fit or the split stays. 300,000 is
 * 600 KB. */
#define IBUF_INDICES (g_old3ds ? 80000u : 300000u)
static u16 *s_ibuf;
static uint32_t s_ipos, s_iend;
static int s_in_frame;
static uint32_t s_frame;

/* ------------------------------------------------------------- textures */

typedef struct {
    uint32_t key;          /* GXTexture key, or EFB copy destination address */
    int efb_copy;
    uint16_t w, h;         /* GX size */
    C3D_Tex tex;           /* power-of-two GPU texture */
    int rt;                /* can be drawn into: EFB copies, and textures copies land in */
    uint32_t addr, fmt;    /* guest address and GX format of a decoded texture */
    uint16_t gw, gh;       /* its GX size (w, h can be half of it) */
    uint8_t fx, fy;        /* source texels per texel of tex, from tex_shrink() */
    uint32_t last_use;
    uint32_t read_frame;   /* last frame the CPU fetched it (see cpu_view) */
    int used;
    int next;              /* hash chain, -1 end */
    uint16_t idle;         /* copies made since one was looked at */
    uint8_t patched;       /* the copy went into other textures */
    uint8_t plain;         /* a copy of nothing but the clear colour, this: */
    uint32_t plain_ar, plain_gb, plain_fmt;
} GpuTex;

#define GPU_TEX_SLOTS 384
static GpuTex s_gtex[GPU_TEX_SLOTS];
/* where the decoded ones have their texels in the game's memory: looked
 * through for every copy the game makes (patch_textures), 12 times in the
 * picture of a course, and the slots themselves are 40 KB */
static struct { uint32_t addr, len; } s_gmem[GPU_TEX_SLOTS];
static void tex_block(uint32_t fmt, int *bw, int *bh, int *bytes);
static uint32_t s_tex_short;             /* bytes that did not fit since the last frame */
static uint32_t s_drawn_frame;           /* s_frame of the last picture drawn */

/* lookups by (key, kind, size) through hash chains: a linear scan of all
 * slots for every texture of every draw cost tens of ms per frame */
#define GTEX_BUCKETS 512
static int s_gbucket[GTEX_BUCKETS];
static int s_ghash_ready;

static uint32_t gtex_bucket(uint32_t key, int efb, int w, int h)
{
    uint32_t x = key * 2654435761u ^ (uint32_t)efb * 0x9E3779B9u ^ (uint32_t)(w << 16 | h) * 40503u;
    return (x ^ (x >> 15)) % GTEX_BUCKETS;
}

static void ghash_init(void)
{
    for (int i = 0; i < GTEX_BUCKETS; i++)
        s_gbucket[i] = -1;
    s_ghash_ready = 1;
}

static void ghash_insert(GpuTex *g)
{
    uint32_t b = gtex_bucket(g->key, g->efb_copy, g->w, g->h);
    g->next = s_gbucket[b];
    s_gbucket[b] = (int)(g - s_gtex);
}

static void ghash_remove(GpuTex *g)
{
    int *link = &s_gbucket[gtex_bucket(g->key, g->efb_copy, g->w, g->h)], idx = (int)(g - s_gtex);
    while (*link >= 0) {
        if (*link == idx) {
            *link = g->next;
            return;
        }
        link = &s_gtex[*link].next;
    }
}

static GpuTex *ghash_find(uint32_t key, int efb, int w, int h)
{
    if (!s_ghash_ready)
        ghash_init();
    for (int i = s_gbucket[gtex_bucket(key, efb, w, h)]; i >= 0; i = s_gtex[i].next) {
        GpuTex *g = &s_gtex[i];
        if (g->key == key && g->efb_copy == efb && g->w == w && g->h == h)
            return g;
    }
    return NULL;
}

/* Textures still named by GPU commands. The GPU draws a picture while the next
 * one is prepared, and is done with it before that one is handed over: freed
 * two pictures later. */
typedef struct { C3D_Tex tex; uint32_t frame; } Retired;
static Retired s_gretired[GPU_TEX_SLOTS * 2];
static int s_ngretired;

static void free_retired(int all)
{
    int keep = 0;
    for (int i = 0; i < s_ngretired; i++) {
        Retired *r = &s_gretired[i];
        if (all || r->frame + 2 <= s_frame)
            C3D_TexDelete(&r->tex);
        else
            s_gretired[keep++] = *r;
    }
    s_ngretired = keep;
}
static uint32_t s_gtex_bytes;
extern u32 __ctru_heap_size;
#define GPU_TEX_BUDGET (g_old3ds ? 11u << 19 : 20u << 20)  /* of 16.5 and 40 MiB of linear memory */

static int pow2(int v)
{
    int p = 8;
    while (p < v && p < 1024)
        p <<= 1;
    return p;
}

/* A coin's pictures, one for each angle (coins.c), and which of them is shown
 * where the game has its only one */
#define COIN_KEY(dest, angle) ((dest) | 1u << 29 | (angle))
static struct { uint32_t addr, key; } s_coin[2];
volatile uint32_t g_coin_have[2], g_tilesets;

static void coin_gone(uint32_t key)
{
    for (int i = 0; i < 2; i++)
        if (key >> 5 == COIN_KEY(s_coin[i].addr, 0) >> 5) {
            g_coin_have[i] &= ~(1u << (key & 31));
            if (s_coin[i].key == key)
                s_coin[i].key = 0;
        }
}

static void gtex_free(GpuTex *g)
{
    if (!g->used)
        return;
    if (g->efb_copy && g->key >> 29)
        coin_gone(g->key);
    ghash_remove(g);
    if (s_ngretired < (int)(sizeof s_gretired / sizeof s_gretired[0])) {
        Retired *r = &s_gretired[s_ngretired++];
        r->tex = g->tex;
        r->frame = s_frame;
    }
    s_gtex_bytes -= g->tex.size;
    s_gmem[g - s_gtex].len = 0;
    memset(g, 0, sizeof *g);
}

/* A texture can be decoded again; a copy of the screen exists nowhere else.
 * The still picture behind the map's menu is copied once, and the menu may
 * take several pictures to load its own textures before it first shows it. So
 * copies count as used for this many frames longer than they were. */
#define COPY_KEEP_FRAMES 600

static uint32_t evict_age(const GpuTex *g)
{
    return g->last_use + (g->efb_copy ? COPY_KEEP_FRAMES : 0);
}

static GpuTex *gtex_alloc(void)
{
    GpuTex *best = NULL;
    for (int i = 0; i < GPU_TEX_SLOTS; i++) {
        if (!s_gtex[i].used)
            return &s_gtex[i];
        if (!best || evict_age(&s_gtex[i]) < evict_age(best))
            best = &s_gtex[i];
    }
    gtex_free(best);
    return best;
}

static void evict_to_budget(void)
{
    while (s_gtex_bytes > GPU_TEX_BUDGET) {
        GpuTex *old = NULL;
        for (int i = 0; i < GPU_TEX_SLOTS; i++) {
            GpuTex *g = &s_gtex[i];
            if (g->used && evict_age(g) + 2 < s_frame && (!old || evict_age(g) < evict_age(old)))
                old = g;
        }
        if (!old)
            break;
        gtex_free(old);
    }
}

/* Makes room in VRAM for a new copy: the copy unused for longest goes. */
static int evict_copy(void)
{
    GpuTex *old = NULL;
    for (int i = 0; i < GPU_TEX_SLOTS; i++)
        if (s_gtex[i].used && s_gtex[i].efb_copy && s_gtex[i].last_use + 2 < s_frame && (!old || s_gtex[i].last_use < old->last_use))
            old = &s_gtex[i];
    if (old)
        gtex_free(old);
    return old != NULL;
}

static inline uint32_t morton8(uint32_t x, uint32_t y)
{
    return (x & 1) | (y & 1) << 1 | (x & 2) << 1 | (y & 2) << 2 | (x & 4) << 2 | (y & 4) << 3;
}

/* How much to shrink every uploaded texture by, per axis: 1 keeps the game's
 * own resolution, 2 halves it for a quarter of the memory, 4 quarters it. The
 * top screen is 400x240, so a 512x512 asset is far more texture than a pixel
 * of it can show. Put a number in sdmc:/3ds/nsmbw/tex_shrink to change it. */
static int tex_shrink(void)
{
    static int v;
    if (!v) {
        v = rt_debug_num("tex_shrink", 1);
        if (v < 1) v = 1;
        if (v > 8) v = 8;
    }
    return v;
}

/* The GPU has grey textures too, as the Wii: 8 bits a texel, or 16 with an
 * alpha, and nothing is lost. Smoke, light, shadows and glyphs are all grey.
 * On an Old 3DS the others have 16 bits, in the format that keeps the most of
 * this texture; small ones (light ramps) stay at 32. */
static GPU_TEXCOLOR pick_format(const uint32_t *src, int n, int texels, int whole)
{
    int i = 0, opaque = 1, coarse = whole;
    for (; i < n; i++) {
        uint32_t c = src[i], l = c & 255;
        if ((c & 0xFFFFFF) != l * 0x10101u)
            break;
        opaque &= c >> 24 == 255;
        coarse &= l % 17 == 0 && (c >> 24) % 17 == 0;
    }
    if (i == n)
        return opaque ? GPU_L8 : coarse ? GPU_LA4 : GPU_LA8;
    if (!g_old3ds || texels <= 64 * 64)
        return GPU_RGBA8;
    int binary = 0;
    for (i = 0; i < n; i++) {
        uint32_t a = src[i] >> 24;
        if (a > 8 && a < 247)
            return GPU_RGBA4;
        binary |= a <= 8;
    }
    return binary ? GPU_RGBA5551 : GPU_RGB565;
}

static int texel_bytes(GPU_TEXCOLOR f)
{
    return f == GPU_RGBA8 ? 4 : f == GPU_L8 || f == GPU_LA4 ? 1 : 2;
}

/* RGBA -> 16 or 8 bits, rounded to the nearest level */
static uint16_t texel16(uint32_t r, uint32_t g, uint32_t b, uint32_t a, GPU_TEXCOLOR f)
{
#define Q(v, max) (((v) * (max) + 127) / 255)
    if (f == GPU_RGB565)
        return (uint16_t)(Q(r, 31) << 11 | Q(g, 63) << 5 | Q(b, 31));
    if (f == GPU_RGBA5551)
        return (uint16_t)(Q(r, 31) << 11 | Q(g, 31) << 6 | Q(b, 31) << 1 | a >> 7);
    if (f == GPU_LA8)
        return (uint16_t)(r << 8 | a);
    if (f == GPU_L8)
        return (uint16_t)r;
    if (f == GPU_LA4)
        return (uint16_t)(Q(r, 15) << 4 | Q(a, 15));
    return (uint16_t)(Q(r, 15) << 12 | Q(g, 15) << 8 | Q(b, 15) << 4 | Q(a, 15));
#undef Q
}

/* linear RGBA (R first in memory) -> tiled GPU_RGBA8 (A,B,G,R bytes), 16 or 8 bits.
 * fx/fy source texels collapse into one destination texel, box filtered. The
 * source is read with the same edge clamp as before, which is what pads a
 * non-power-of-two texture out to its allocated size. */
static void upload_rgba(C3D_Tex *tex, const uint32_t *src, int w, int h, int fx, int fy)
{
    int W = tex->width, H = tex->height;
    int size = texel_bytes(tex->fmt);
    uint8_t *dst = tex->data;
    if (fx == 1 && fy == 1 && w == W && h == H) {      /* nearly all: the texels as they are */
        uint8_t mx[8], my[8];
        for (int i = 0; i < 8; i++) {
            mx[i] = (uint8_t)morton8((uint32_t)i, 0);
            my[i] = (uint8_t)morton8(0, (uint32_t)i);
        }
        for (int ty = 0; ty < H; ty += 8)
            for (int tx = 0; tx < W; tx += 8, dst += 64 * size)
                for (int y = 0; y < 8; y++) {
                    const uint32_t *s = src + (ty + y) * W + tx;
                    for (int x = 0; x < 8; x++) {
                        uint32_t c = s[x], i = mx[x] | my[y];
                        if (size == 4) {
                            ((uint32_t *)dst)[i] = __builtin_bswap32(c);
                            continue;
                        }
                        uint32_t t = texel16(c & 255, (c >> 8) & 255, (c >> 16) & 255, c >> 24, tex->fmt);
                        if (size == 2)
                            ((uint16_t *)dst)[i] = (uint16_t)t;
                        else
                            dst[i] = (uint8_t)t;
                    }
                }
        g_gfx_loads++;             /* gpu_submit writes the cache back */
        return;
    }
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            uint32_t r = 0, g = 0, b = 0, a = 0;
            for (int dy = 0; dy < fy; dy++) {
                int sy = y * fy + dy;
                sy = sy < h ? sy : h - 1;
                for (int dx = 0; dx < fx; dx++) {
                    int sx = x * fx + dx;
                    sx = sx < w ? sx : w - 1;
                    uint32_t c = src[sy * w + sx];
                    r += c & 255;
                    g += (c >> 8) & 255;
                    b += (c >> 16) & 255;
                    a += c >> 24;
                }
            }
            uint32_t n = (uint32_t)(fx * fy);
            uint32_t idx = ((uint32_t)(y >> 3) * (W >> 3) + (x >> 3)) * 64 + morton8(x & 7, y & 7);
            if (size == 4)
                ((uint32_t *)dst)[idx] = __builtin_bswap32((r / n) | (g / n) << 8 | (b / n) << 16 | (a / n) << 24);
            else if (size == 2)
                ((uint16_t *)dst)[idx] = texel16(r / n, g / n, b / n, a / n, tex->fmt);
            else
                dst[idx] = (uint8_t)texel16(r / n, g / n, b / n, a / n, tex->fmt);
        }
    }
    g_gfx_loads++;
}

/* where the EFB shows its clear colour: nothing was drawn since it was cleared
 * (x1 0: nowhere) */
static struct { int x0, y0, x1, y1; uint32_t ar, gb, z; } s_clean;
static uint32_t s_copies[5];      /* made; left out: plain, not looked at; coins shown, put in a block */

static GpuTex *find_efb_copy(uint32_t addr, int w, int h)
{
    for (int i = 0; i < 2; i++)
        if (addr == s_coin[i].addr && s_coin[i].key)
            addr = s_coin[i].key;
    return ghash_find(addr, 1, w, h);
}

static GpuTex *gpu_texture(int unit)
{
    uint32_t img0 = g_gx.bp[BP_TX_IMAGE0(unit)];
    uint32_t addr = (g_gx.bp[BP_TX_IMAGE3(unit)] & 0xFFFFFF) << 5;
    int w = (int)BITS(img0, 0, 10) + 1, h = (int)BITS(img0, 10, 10) + 1;
    GpuTex *g = find_efb_copy(addr, w, h);
    if (g) {
        g->last_use = s_frame;
        g->idle = 0;
        return g;
    }
    const GXTexture *t = gx_get_texture_key(unit);
    if (!t)
        return NULL;
    g = ghash_find(t->key, 0, t->width, t->height);
    if (g) {
        g->last_use = s_frame;
        return g;
    }
    t = gx_get_texture(unit);
    if (!t)
        return NULL;
    PROF_BEGIN(up);
    g = gtex_alloc();
    /* pow2() never returns under 8, which is also the smallest tiled texture,
     * so clamp there and take the factor back from the size actually used --
     * a 8x8 asset with shrink 2 stays 8x8 and is uploaded unshrunk. */
    int fw = pow2(t->width), fh = pow2(t->height), sk = tex_shrink();
    int aw = fw / sk, ah = fh / sk;
    if (aw < 8) aw = 8;
    if (ah < 8) ah = 8;
    GPU_TEXCOLOR fmt = pick_format(t->rgba, t->width * t->height, aw * ah, fw == aw && fh == ah);
    if (!C3D_TexInit(&g->tex, (u16)aw, (u16)ah, fmt)) {
        s_tex_short += (uint32_t)(aw * ah * texel_bytes(fmt));   /* make_room() before the next frame */
        static int warned;
        if (!warned++)
            rt_log("gfx: texture allocation failed (%dx%d, linear free %lu KiB)", t->width, t->height,
                   (unsigned long)(linearSpaceFree() >> 10));
        return NULL;
    }
    g->used = 1;
    g->key = t->key;
    g->w = t->width;
    g->h = t->height;
    g->addr = addr;
    g->fmt = BITS(img0, 20, 4);
    g->gw = (uint16_t)w;
    g->gh = (uint16_t)h;
    g->fx = (uint8_t)(fw / aw);
    g->fy = (uint8_t)(fh / ah);
    g->last_use = s_frame;
    int bw, bh, bytes;
    tex_block(g->fmt, &bw, &bh, &bytes);
    s_gmem[g - s_gtex].addr = addr;
    s_gmem[g - s_gtex].len = (uint32_t)((w + bw - 1) / bw * bytes * ((h + bh - 1) / bh));
    if (w >= 1024)
        g_tilesets++;
    ghash_insert(g);
    s_gtex_bytes += g->tex.size;
    upload_rgba(&g->tex, t->rgba, t->width, t->height, fw / aw, fh / ah);
    gx_texture_drop(t);
    evict_to_budget();
    PROF_END(up, PROF_TEX);
    return g;
}

/* ---------------------------------------------------------------- frame */

/* GPU-rendered pixels the CPU reads: emulators keep render targets on the
 * host GPU and write them back on a cache invalidate, the console needs it
 * for linear memory */
static uint32_t s_cpu_views;
static void gpu_wait(void);
static void cpu_view(void *data, uint32_t size)
{
    s_cpu_views++;
    gpu_wait();
    GSPGPU_InvalidateDataCache(data, size);
}

/* A texture did not fit: linear memory is full of the previous scene's, which
 * stay as long as they are under the budget, and a course kept its blocks and
 * ground blank. Runs with the GPU idle and nothing drawn yet, so what goes is
 * free at once; only textures the last picture did not use. */
static void make_room(void)
{
    uint32_t got = 0;
    while (got < s_tex_short + (512u << 10)) {
        GpuTex *old = NULL;
        for (int i = 0; i < GPU_TEX_SLOTS; i++)
            if (s_gtex[i].used && !s_gtex[i].efb_copy && !s_gtex[i].rt && s_gtex[i].last_use < s_drawn_frame &&
                (!old || s_gtex[i].last_use < old->last_use))
                old = &s_gtex[i];
        if (!old)
            break;
        uint32_t n = old->tex.size;
        got += n;
        s_gtex_bytes -= n;
        ghash_remove(old);
        C3D_TexDelete(&old->tex);
        s_gmem[old - s_gtex].len = 0;
        memset(old, 0, sizeof *old);
    }
    s_tex_short = 0;
}

static void models_make_room(void);

/* The GPU beside the CPU. citro3d waits, before the first command of a
 * picture, until the GPU has drawn the last one: 20 - 28 ms on an Old 3DS in
 * which this thread stood still. Here the next picture is prepared meanwhile,
 * and the wait comes when it is ready, by when the GPU mostly is as well.
 *
 * So two pictures share each buffer: one is being drawn, the next goes into
 * the larger part of what that one left free. Textures and models are never
 * written in place, and go two pictures after their last use. The one thing
 * the CPU reads back (cpu_view) waits.
 *
 * Nothing goes through C3D_FrameBegin/End; the rest of citro3d only writes
 * commands and does not mind.
 *
 * "late_gpu" (a test, Azahar's GPU draws at once): a picture is drawn only
 * when the next is ready, so whatever that one spoils is there to see. */
bool C3Di_SplitFrame(u32 **buf, u32 *size);        /* citro3d: ends the commands so far */
#define CMD_WORDS (g_old3ds ? 0x40000u : 0x80000u)
#define CMD_SPARE 0x4000u                          /* far more than one draw writes */
static u32 *s_cmd;
static uint32_t s_cmd_at, s_cmd_len, s_cmd_max;    /* this picture's part, in words; the most one took */
static uint32_t s_v0, s_i0;                        /* where its vertices and indices begin */
static gxCmdQueue_s s_queue;
static LightEvent s_gpu_done;
static int s_gpu_state;                            /* 0 idle, 1 drawing, 2 drawn when somebody waits */
static volatile int s_gpu_swap;
static volatile uint64_t s_gpu_t0, s_gpu_ticks;
static uint64_t s_flush_us;

static void on_gpu_done(gxCmdQueue_s *q)           /* on libctru's thread for the GPU's events */
{
    (void)q;
    s_gpu_ticks += svcGetSystemTick() - s_gpu_t0;
    if (s_gpu_swap)
        gfxScreenSwapBuffers(GFX_TOP, false);
    s_gpu_swap = 0;
    LightEvent_Signal(&s_gpu_done);
}

static void gpu_run(void)
{
    s_gpu_state = 1;
    s_gpu_t0 = svcGetSystemTick();
    gxCmdQueueRun(&s_queue);
}

static void gpu_wait(void)
{
    if (!s_gpu_state)
        return;
    PROF_BEGIN(w);
    if (s_gpu_state == 2)
        gpu_run();
    LightEvent_Wait(&s_gpu_done);
    s_gpu_state = 0;
    gxCmdQueueStop(&s_queue);
    gxCmdQueueClear(&s_queue);
    PROF_END(w, PROF_GPUWAIT);
}

/* the larger part of a buffer besides [a, b), what the picture before has there */
static uint32_t other_part(uint32_t size, uint32_t a, uint32_t b, uint32_t *end)
{
    if (size - b >= a) {
        *end = size;
        return b;
    }
    *end = a;
    return 0;
}

/* `idle`: the GPU has nothing left to draw, and all of the buffers is free */
static void gpu_parts(int idle, uint32_t cmd_used)
{
    uint32_t end;
    if (idle)
        s_cmd_at = cmd_used = s_v0 = s_vpos = s_i0 = s_ipos = 0;
    s_v0 = s_vpos = other_part(VBUF_VERTS, s_v0, s_vpos, &s_vend);
    s_i0 = s_ipos = other_part(IBUF_INDICES, s_i0, s_ipos, &s_iend);
    s_cmd_at = other_part(CMD_WORDS, s_cmd_at, s_cmd_at + cmd_used, &end);
    s_cmd_len = end - s_cmd_at;
    GPUCMD_SetBuffer(s_cmd + s_cmd_at, s_cmd_len, 0);
}

/* what goes to the screen afterwards: s_screen, or the picture as it is in the EFB */
enum { SHOW_NOTHING, SHOW_SCREEN, SHOW_EFB };

static void show_transfer(int show)
{
    /* RGBA8 in tiles -> RGB8 in lines. Of each line of the EFB only the part
     * that is the picture: bit 2, for an output narrower than the input */
    uint32_t w = show == SHOW_EFB ? RT_SIZE : SCREEN_H;
    GX_DisplayTransfer(show == SHOW_EFB ? s_efb_tex.data : s_screen->frameBuf.colorBuf, GX_BUFFER_DIM(w, SCREEN_W),
                       (u32 *)gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL), GX_BUFFER_DIM(SCREEN_H, SCREEN_W),
                       GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) |
                       GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB8) |
                       GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO) | (show == SHOW_EFB ? 1u << 2 : 0));
}

/* hand what has been prepared to the GPU, once it is done with the last */
static void gpu_submit(int show)
{
    static int late = -1;
    if (late < 0)
        late = rt_debug_flag("late_gpu");
    u32 *buf, n = 0;
    gpu_wait();
    int any = C3Di_SplitFrame(&buf, &n);
    uint64_t t = plat_time_us();
    /* all of the linear memory at once: more than the cache holds, and the
     * kernel then empties that instead of going through the range */
    extern u32 __ctru_linear_heap, __ctru_linear_heap_size;
    if (R_FAILED(svcFlushProcessDataCache(CUR_PROCESS_HANDLE, __ctru_linear_heap, __ctru_linear_heap_size)))
        GSPGPU_FlushDataCache((void *)__ctru_linear_heap, __ctru_linear_heap_size);
    s_flush_us += plat_time_us() - t;
    if (any)
        GX_ProcessCommandList(buf, n * 4, 0);
    if (show)
        show_transfer(show);
    s_gpu_swap = show != SHOW_NOTHING;
    if (any || show) {
        s_gpu_state = 2;
        if (!late)
            gpu_run();
    }
    if (n > s_cmd_max)
        s_cmd_max = n;
    gpu_parts(0, n);
}

void gfx_idle(void)                                /* before the program ends */
{
    gxCmdQueueWait(&s_queue, -1);
}

static void draw_on(C3D_FrameBuf *fb)
{
    s_fresh = 1;
    C3D_SetFrameBuf(fb);
    C3D_SetViewport(0, 0, fb->width, fb->height);
}

static void draw_on_tex(GpuTex *g)
{
    static C3D_FrameBuf fb;                        /* zero: no depth */
    C3D_FrameBufTex(&fb, &g->tex, GPU_TEXFACE_2D, 0);
    draw_on(&fb);
}

/* the GPU only draws into video memory */
static int drawable(const C3D_Tex *t)
{
    return (u32)t->data >= OS_VRAM_VADDR && (u32)t->data < OS_VRAM_VADDR + OS_VRAM_SIZE;
}

static void tl_begin(void);
static void begin_frame(void)
{
    if (s_in_frame)
        return;
    /* Nothing is drawn on a skipped frame, so no GPU frame may be opened on
     * one. The EFB-copy path opens the frame before it asks to present, and
     * ending a frame nothing was drawn into swaps an empty buffer to the
     * screen -- which showed up as the picture going black. */
    if (g_gfx_skip_frame)
        return;
    if (s_tex_short) {
        g_gfx_stage = 1;          /* waiting for the GPU at frame start */
        gpu_wait();
        models_make_room();
        make_room();
    }
    g_gfx_stage = 2;

    if (s_fine != g_opt_fine || s_cols != s_xfb_w || s_rows != s_xfb_h)
        efb_maps();
    draw_on(&s_efb_rt->frameBuf);
    tl_begin();
    s_in_frame = 1;
    s_todo = G_ALL;
    s_env_ok = 0;
}

/* Heavy frames outgrow the command buffer (citro3d panics) or the vertex
 * buffer: submit what we have, wait for the GPU, and continue on the EFB.
 * Only the screen target is shown, so this does not present anything. */
static void split_frame(void)
{
    batch_flush();
    g_gfx_stage = 3;              /* mid-frame split */
    gpu_submit(SHOW_NOTHING);
    gpu_wait();
    gpu_parts(1, 0);
    g_gfx_stage = 4;
    s_tl_count[5]++;
    draw_on(&s_efb_rt->frameBuf);
}

static void ensure_space(uint32_t nverts, uint32_t nidx)
{
    if (s_in_frame && (gpuCmdBufOffset + CMD_SPARE >= s_cmd_len || s_vpos + nverts > s_vend || s_ipos + nidx > s_iend))
        split_frame();
}

static CVert *alloc_verts(uint32_t n)
{
    if (!s_in_frame)             /* skipped frame: no GPU frame is open */
        return NULL;
    ensure_space(n, 0);
    if (s_vpos + n > s_vend)
        return NULL;
    CVert *v = &s_vbuf[s_vpos];
    s_vpos += n;
    return v;
}

static void draw_verts(CVert *v, uint32_t n)
{
    if (!s_in_frame)
        return;
    use_program(0);
    C3D_BufInfo *bi = C3D_GetBufInfo();
    BufInfo_Init(bi);
    BufInfo_Add(bi, v, sizeof(CVert), 5, 0x43210);
    C3D_DrawArrays(GPU_TRIANGLES, 0, (int)n);
}

void gfx_init(void)
{
    C3D_Init(16);                 /* its own buffer stays unused: see gpu_submit */
    static gxCmdEntry_s entries[8];
    s_queue.entries = entries;
    s_queue.maxEntries = 8;
    LightEvent_Init(&s_gpu_done, RESET_ONESHOT);
    gxCmdQueueSetCallback(&s_queue, on_gpu_done, NULL);
    GX_BindQueue(&s_queue);
    s_cmd = linearAlloc(CMD_WORDS * 4);
    s_dvlb = DVLB_ParseFile((u32 *)vshader_shbin, vshader_shbin_size);
    shaderProgramInit(&s_prog);
    shaderProgramSetVsh(&s_prog, &s_dvlb->DVLE[0]);
    C3D_BindProgram(&s_prog);

    AttrInfo_Init(&s_attr);
    AttrInfo_AddLoader(&s_attr, 0, GPU_FLOAT, 4);   /* position */
    AttrInfo_AddLoader(&s_attr, 1, GPU_FLOAT, 4);   /* color */
    AttrInfo_AddLoader(&s_attr, 2, GPU_FLOAT, 2);   /* tc0 */
    AttrInfo_AddLoader(&s_attr, 3, GPU_FLOAT, 2);   /* tc1 */
    AttrInfo_AddLoader(&s_attr, 4, GPU_FLOAT, 2);   /* tc2 */
    C3D_SetAttrInfo(&s_attr);

    s_dvlb_tl = DVLB_ParseFile((u32 *)vshader_tl_shbin, vshader_tl_shbin_size);
    shaderProgramInit(&s_prog_tl);
    shaderProgramSetVsh(&s_prog_tl, &s_dvlb_tl->DVLE[0]);
    AttrInfo_Init(&s_attr_tl);
    AttrInfo_AddLoader(&s_attr_tl, 0, GPU_FLOAT, 3);          /* position */
    AttrInfo_AddLoader(&s_attr_tl, 1, GPU_UNSIGNED_BYTE, 4);  /* color */
    AttrInfo_AddLoader(&s_attr_tl, 2, GPU_UNSIGNED_BYTE, 4);  /* matrix rows */
    AttrInfo_AddLoader(&s_attr_tl, 3, GPU_FLOAT, 3);          /* texgen sources */
    AttrInfo_AddLoader(&s_attr_tl, 4, GPU_FLOAT, 3);
    AttrInfo_AddLoader(&s_attr_tl, 5, GPU_FLOAT, 3);
    shaderInstance_s *vs = s_prog_tl.vertexShader;
    s_tl.mtx = shaderInstanceGetUniformLocation(vs, "mtx");
    s_tl.post = shaderInstanceGetUniformLocation(vs, "post");
    s_tl.proj = shaderInstanceGetUniformLocation(vs, "proj");
    s_tl.tcs = shaderInstanceGetUniformLocation(vs, "tcs");
    s_tl.b_proj = shaderInstanceGetUniformLocation(vs, "proj0");
    s_tl.b_dual = shaderInstanceGetUniformLocation(vs, "dual0");
    s_tl.b_norm = shaderInstanceGetUniformLocation(vs, "norm0");
    s_tl.b_use = shaderInstanceGetUniformLocation(vs, "use0");
    s_tl.b_flat = shaderInstanceGetUniformLocation(vs, "flat0");
    s_tl.colscale = shaderInstanceGetUniformLocation(vs, "colscale");
    s_tl.srcscale = shaderInstanceGetUniformLocation(vs, "srcscale");
    rt_log("gfx: linear memory free %lu KiB before buffers", (unsigned long)(linearSpaceFree() >> 10));
    s_vbuf = linearAlloc(sizeof(CVert) * VBUF_VERTS);
    /* tl_write_verts leaves the texgen slots of units no TEV stage samples
     * untouched, so they hold whatever the last primitive in that slot left.
     * That is always a real float once a frame has run; clearing the buffer
     * here keeps the very first frame from interpolating uninitialised bits. */
    if (s_vbuf)
        memset(s_vbuf, 0, sizeof(CVert) * VBUF_VERTS);
    s_ibuf = linearAlloc(sizeof(u16) * IBUF_INDICES);
    if (!s_vbuf || !s_ibuf || !s_cmd)
        rt_fatal("gfx: no linear memory for the vertex buffers");
    s_phys = osConvertVirtToPhys(s_vbuf) - (u32)s_vbuf - 0x18000000u;
    gpu_parts(1, 0);

    C3D_TexInitVRAM(&s_efb_tex, RT_SIZE, RT_SIZE, GPU_RGBA8);
    s_efb_rt = C3D_RenderTargetCreateFromTex(&s_efb_tex, GPU_TEXFACE_2D, 0, GPU_RB_DEPTH24_STENCIL8);
    C3D_TexSetFilter(&s_efb_tex, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(&s_efb_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);

    s_screen = C3D_RenderTargetCreate(SCREEN_H, SCREEN_W, GPU_RB_RGBA8, -1);      /* no depth */
    C3D_DepthMap(true, -1.0f, 0.0f);
}

/* --------------------------------------------------------- pipeline state */

static GPU_TESTFUNC gx_depth_func(uint32_t f)
{
    /* stored depth is 1 - d: comparisons flip direction */
    static const GPU_TESTFUNC map[8] = {GPU_NEVER, GPU_GREATER, GPU_EQUAL, GPU_GEQUAL,
                                        GPU_LESS, GPU_NOTEQUAL, GPU_LEQUAL, GPU_ALWAYS};
    return map[f & 7];
}

static GPU_TESTFUNC gx_alpha_func(uint32_t f)
{
    static const GPU_TESTFUNC map[8] = {GPU_NEVER, GPU_LESS, GPU_EQUAL, GPU_LEQUAL,
                                        GPU_GREATER, GPU_NOTEQUAL, GPU_GEQUAL, GPU_ALWAYS};
    return map[f & 7];
}

static GPU_BLENDFACTOR gx_blend_factor(uint32_t f, int is_src)
{
    switch (f & 7) {
    case 0: return GPU_ZERO;
    case 1: return GPU_ONE;
    case 2: return is_src ? GPU_DST_COLOR : GPU_SRC_COLOR;
    case 3: return is_src ? GPU_ONE_MINUS_DST_COLOR : GPU_ONE_MINUS_SRC_COLOR;
    case 4: return GPU_SRC_ALPHA;
    case 5: return GPU_ONE_MINUS_SRC_ALPHA;
    case 6: return GPU_DST_ALPHA;
    default: return GPU_ONE_MINUS_DST_ALPHA;
    }
}

static void apply_fragment_ops(void)
{
    uint32_t zm = g_gx.bp[BP_ZMODE], cm = g_gx.bp[BP_CMODE0], gen = g_gx.bp[BP_GENMODE];
    int mask = 0;
    if (BITS(cm, 3, 1)) mask |= GPU_WRITE_RED | GPU_WRITE_GREEN | GPU_WRITE_BLUE;
    if (BITS(cm, 4, 1)) mask |= GPU_WRITE_ALPHA;
    if (BITS(zm, 0, 1) && BITS(zm, 4, 1)) mask |= GPU_WRITE_DEPTH;
    C3D_DepthTest(BITS(zm, 0, 1), gx_depth_func(BITS(zm, 1, 3)), (GPU_WRITEMASK)mask);

    uint32_t cull = BITS(gen, 14, 2);
    C3D_CullFace(cull == 1 ? GPU_CULL_FRONT_CCW : cull == 2 ? GPU_CULL_BACK_CCW : GPU_CULL_NONE);

    /* constant destination alpha: replaces the alpha written (shadow masks) */
    uint32_t cm1 = g_gx.bp[BP_CMODE1];
    int const_a = BITS(cm1, 8, 1);
    if (const_a)
        C3D_BlendingColor(BITS(cm1, 0, 8) << 24);
    if (BITS(cm, 0, 1)) {
        GPU_BLENDEQUATION eq = BITS(cm, 11, 1) ? GPU_BLEND_REVERSE_SUBTRACT : GPU_BLEND_ADD;
        GPU_BLENDFACTOR sf = BITS(cm, 11, 1) ? GPU_ONE : gx_blend_factor(BITS(cm, 8, 3), 1);
        GPU_BLENDFACTOR df = BITS(cm, 11, 1) ? GPU_ONE : gx_blend_factor(BITS(cm, 5, 3), 0);
        C3D_AlphaBlend(eq, const_a ? GPU_BLEND_ADD : eq, sf, df, const_a ? GPU_CONSTANT_ALPHA : sf, const_a ? GPU_ZERO : df);
    } else {
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, const_a ? GPU_CONSTANT_ALPHA : GPU_ONE, GPU_ZERO);
    }

    /* alpha test: two comparisons combined; keep the meaningful one */
    uint32_t ac = g_gx.bp[BP_ALPHACOMPARE];
    uint32_t c0 = BITS(ac, 16, 3), c1 = BITS(ac, 19, 3), logic = BITS(ac, 22, 2);
    uint32_t r0 = BITS(ac, 0, 8), r1 = BITS(ac, 8, 8);
    if (c0 == 7 && c1 == 7)
        C3D_AlphaTest(false, GPU_ALWAYS, 0);
    else if (logic == 0 && c1 == 7)
        C3D_AlphaTest(true, gx_alpha_func(c0), (int)r0);
    else if (logic == 0 && c0 == 7)
        C3D_AlphaTest(true, gx_alpha_func(c1), (int)r1);
    else if (logic == 1 && c1 == 0)
        C3D_AlphaTest(true, gx_alpha_func(c0), (int)r0);
    else if (logic == 1 && c0 == 0)
        C3D_AlphaTest(true, gx_alpha_func(c1), (int)r1);
    else
        C3D_AlphaTest(true, gx_alpha_func(c0), (int)r0);
}

/* ---------------------------------------------------- TEV -> combiners */

enum { IN_ZERO, IN_ONE, IN_HALF, IN_SRC };

typedef struct {
    int kind;
    int reg;          /* -1: texture/raster/konst; 0-3: TEV register */
    GPU_TEVSRC src;
    int op;           /* GPU_TEVOP_RGB_* or GPU_TEVOP_A_* (non-inverted) */
    uint32_t constant; /* for constant-backed inputs */
    int needs_const;
} In;

typedef struct {
    int pica_stage;   /* stage whose output holds the value, -1: initial (BP) */
} RegState;

/* GX indirect texturing, done per vertex: the PICA has no dependent texture
 * reads. Only for stages whose coordinate comes entirely from the indirect
 * lookup (models light themselves by looking up a light ramp through the
 * light texture, indexed by the normal): interpolating that coordinate
 * across the triangle is close; distortions keep the plain coordinate. */
typedef struct {
    int on;
    int icoord, ss_s, ss_t, bias;
    int m[2][3], shift;          /* matrix rows and (17 - scale) */
    float inv_w, inv_h;          /* 1 / (stage texture size * 128) */
    int gw, gh;                  /* indirect texture size */
    int ws, wt;                  /* its wrap modes: 0 clamp, 1 repeat, 2 mirror */
    const uint32_t *tiled;       /* EFB copy: PICA tiled RGBA8, bottom-up */
    int tw, th;                  /* its power-of-two size */
    const uint32_t *rgba;        /* decoded texture: linear RGBA */
    uint32_t key;                /* its key */
    int dw, dh;                  /* its (maybe halved) size */
} IndUnit;

typedef struct {
    int unit[8];          /* texmap -> PICA unit (-1 none) */
    int unit_coord[3];    /* PICA unit -> GX texcoord */
    int unit_flip[3];     /* uploaded texture: the PICA samples rows bottom-up */
    int unit_map[3];
    int unit_stage[3];    /* first TEV stage that samples the unit */
    IndUnit ind[3];
    int nunits;
    int chan;             /* rasterized color channel passed as primary color */
    int mask_map;         /* fourth texture, only multiplying alpha: -1 none */
    int mask_coord;
} DrawSetup;

static uint32_t pack_rgba8(const float *c)
{
    uint32_t r = (uint32_t)(fminf(fmaxf(c[0], 0), 1) * 255.0f + 0.5f);
    uint32_t g = (uint32_t)(fminf(fmaxf(c[1], 0), 1) * 255.0f + 0.5f);
    uint32_t b = (uint32_t)(fminf(fmaxf(c[2], 0), 1) * 255.0f + 0.5f);
    uint32_t a = (uint32_t)(fminf(fmaxf(c[3], 0), 1) * 255.0f + 0.5f);
    return r | g << 8 | b << 16 | a << 24;
}

static float konst_frac(uint32_t sel)
{
    static const float f[8] = {1.0f, 7 / 8.0f, 6 / 8.0f, 5 / 8.0f, 4 / 8.0f, 3 / 8.0f, 2 / 8.0f, 1 / 8.0f};
    return f[sel & 7];
}

static void konst_rgb(uint32_t sel, float out[3])
{
    if (sel < 8) out[0] = out[1] = out[2] = konst_frac(sel);
    else if (sel >= 0x0C && sel <= 0x0F) memcpy(out, g_gx.tev_konst[sel - 0x0C], 3 * sizeof(float));
    else if (sel >= 0x10) out[0] = out[1] = out[2] = g_gx.tev_konst[(sel - 0x10) & 3][(sel - 0x10) >> 2];
    else out[0] = out[1] = out[2] = 0;
}

static float konst_a(uint32_t sel)
{
    if (sel < 8) return konst_frac(sel);
    if (sel >= 0x10) return g_gx.tev_konst[(sel - 0x10) & 3][(sel - 0x10) >> 2];
    return 0;
}

/* swap table lookup: which source component feeds output component k */
static int swap_comp(int table, int k)
{
    uint32_t k0 = g_gx.bp[BP_KSEL(table * 2)], k1 = g_gx.bp[BP_KSEL(table * 2 + 1)];
    switch (k) {
    case 0: return (int)BITS(k0, 0, 2);
    case 1: return (int)BITS(k0, 2, 2);
    case 2: return (int)BITS(k1, 0, 2);
    default: return (int)BITS(k1, 2, 2);
    }
}

typedef struct {
    C3D_TexEnv env[6];
    int n;
    int buf_mask_rgb, buf_mask_a;
    uint32_t buf_color;
    uint32_t used;                /* of GXState::tev_raw: bit i, i of them */
} Program;
static uint32_t s_used = 0xFFFF;  /* the program's on the GPU */

/* source for a TEV register read while emitting PICA stage `cur` */
static void reg_source(const RegState *rs, int reg, int alpha, int cur, int buffered, In *in)
{
    int st = rs[reg].pica_stage;
    if (st < 0) {
        in->kind = IN_SRC;
        in->src = GPU_CONSTANT;
        in->needs_const = 1;
        in->constant = pack_rgba8(g_gx.tev_reg[reg]);
        return;
    }
    in->kind = IN_SRC;
    in->src = (st == cur - 1) ? GPU_PREVIOUS : (st == buffered ? GPU_PREVIOUS_BUFFER : GPU_PREVIOUS);
    (void)alpha;
}

static void build_input(int is_alpha, uint32_t sel, int stage_tex_unit, int tswap, int rswap,
                        uint32_t kc, uint32_t ka, const RegState *rs_rgb, const RegState *rs_a,
                        int cur, int buffered, int buffered_a, In *in)
{
    memset(in, 0, sizeof *in);
    in->reg = -1;
    in->op = 0;
    if (!is_alpha) {
        switch (sel) {
        case 0: case 2: case 4: case 6:
            reg_source(rs_rgb, (int)sel / 2, 0, cur, buffered, in);
            in->op = GPU_TEVOP_RGB_SRC_COLOR;
            return;
        case 1: case 3: case 5: case 7:
            reg_source(rs_a, (int)sel / 2, 1, cur, buffered_a, in);
            in->op = GPU_TEVOP_RGB_SRC_ALPHA;
            return;
        case 8: case 9:
            if (stage_tex_unit < 0) { in->kind = IN_ONE; return; }
            in->kind = IN_SRC;
            in->src = (GPU_TEVSRC)(GPU_TEXTURE0 + stage_tex_unit);
            if (sel == 9) {
                int c = swap_comp(tswap, 3);
                in->op = c == 3 ? GPU_TEVOP_RGB_SRC_ALPHA : c == 0 ? GPU_TEVOP_RGB_SRC_R :
                         c == 1 ? GPU_TEVOP_RGB_SRC_G : GPU_TEVOP_RGB_SRC_B;
            } else {
                int r = swap_comp(tswap, 0), g = swap_comp(tswap, 1), b = swap_comp(tswap, 2);
                if (r == g && g == b)
                    in->op = r == 0 ? GPU_TEVOP_RGB_SRC_R : r == 1 ? GPU_TEVOP_RGB_SRC_G :
                             r == 2 ? GPU_TEVOP_RGB_SRC_B : GPU_TEVOP_RGB_SRC_ALPHA;
                else
                    in->op = GPU_TEVOP_RGB_SRC_COLOR;
            }
            return;
        case 10: case 11:
            in->kind = IN_SRC;
            in->src = GPU_PRIMARY_COLOR;
            in->op = sel == 11 ? GPU_TEVOP_RGB_SRC_ALPHA : GPU_TEVOP_RGB_SRC_COLOR;
            (void)rswap;
            return;
        case 12: in->kind = IN_ONE; return;
        case 13: in->kind = IN_HALF; return;
        case 14: {
            float rgb[3];
            konst_rgb(kc, rgb);
            float c[4] = {rgb[0], rgb[1], rgb[2], konst_a(ka)};
            in->kind = IN_SRC;
            in->src = GPU_CONSTANT;
            in->needs_const = 1;
            in->constant = pack_rgba8(c);
            in->op = GPU_TEVOP_RGB_SRC_COLOR;
            return;
        }
        default: in->kind = IN_ZERO; return;
        }
    }
    switch (sel) {
    case 0: case 1: case 2: case 3:
        reg_source(rs_a, (int)sel, 1, cur, buffered_a, in);
        in->op = GPU_TEVOP_A_SRC_ALPHA;
        return;
    case 4: {
        if (stage_tex_unit < 0) { in->kind = IN_ONE; return; }
        in->kind = IN_SRC;
        in->src = (GPU_TEVSRC)(GPU_TEXTURE0 + stage_tex_unit);
        int c = swap_comp(tswap, 3);
        in->op = c == 3 ? GPU_TEVOP_A_SRC_ALPHA : c == 0 ? GPU_TEVOP_A_SRC_R : c == 1 ? GPU_TEVOP_A_SRC_G : GPU_TEVOP_A_SRC_B;
        return;
    }
    case 5:
        in->kind = IN_SRC;
        in->src = GPU_PRIMARY_COLOR;
        in->op = GPU_TEVOP_A_SRC_ALPHA;
        return;
    case 6: {
        float c[4] = {0, 0, 0, konst_a(ka)};
        in->kind = IN_SRC;
        in->src = GPU_CONSTANT;
        in->needs_const = 1;
        in->constant = pack_rgba8(c);
        in->op = GPU_TEVOP_A_SRC_ALPHA;
        return;
    }
    default: in->kind = IN_ZERO; return;
    }
}

/* one PICA operation: func(s0, s1, s2) with operands */
typedef struct {
    GPU_COMBINEFUNC func;
    In s[3];
    int inv[3];         /* use one-minus operand */
    int prev_op[3];     /* source is the result of the previous op of this channel */
    int x4;             /* scale the result by 4 */
} Op;

/* the bytes of a color an operand reads */
static uint32_t operand_bytes(int is_alpha, int op)
{
    switch (op & ~1) {
    case 0: return is_alpha ? 0xFF000000 : 0x00FFFFFF;     /* alpha / color */
    case 2: return is_alpha ? 0x000000FF : 0xFF000000;     /* r / alpha */
    case 4: return is_alpha ? 0x0000FF00 : 0x000000FF;     /* g / r */
    case 6: return 0x00FF0000;                             /* alpha op: b */
    case 8: return 0x0000FF00;                             /* rgb op: g */
    default: return 0x00FF0000;                            /* rgb op: b */
    }
}

/* a register or konst that holds exactly 0 or 1 in the bytes read */
static void fold_const(In *in, int is_alpha)
{
    if (in->kind != IN_SRC || in->src != GPU_CONSTANT)
        return;
    uint32_t bytes = operand_bytes(is_alpha, in->op);
    if ((in->constant & bytes) == 0)
        in->kind = IN_ZERO;
    else if ((in->constant & bytes) == bytes)
        in->kind = IN_ONE;
}

static int is_const(const In *in) { return in->kind == IN_ONE || in->kind == IN_HALF || (in->kind == IN_SRC && in->src == GPU_CONSTANT); }

/* what a fixed input is, as a colour (or as an alpha) */
static uint32_t const_value(const In *in, int is_alpha)
{
    uint32_t bytes = operand_bytes(is_alpha, in->op), v = in->constant & bytes;
    if (in->kind != IN_SRC)
        return (in->kind == IN_ONE ? 0xFFFFFFFFu : in->kind == IN_HALF ? 0x80808080u : 0) & (is_alpha ? 0xFF000000u : 0x00FFFFFFu);
    if (bytes == 0x00FFFFFF)
        return v;
    v >>= __builtin_ctz(bytes);
    return is_alpha ? v << 24 : v * 0x010101u;
}

/* d + lerp(a, b, c) with a, b and d fixed is lerp(a + d, b + d, c): two fixed
 * colours instead of three. A PICA stage has one, and the first cannot read a
 * second from the buffer, so the clouds of 7-1 had lost their shades. */
static void fold_added(In *a, In *b, const In *c, In *d, int is_alpha, int first)
{
    if (!is_const(d) || c->kind != IN_SRC || c->src == GPU_CONSTANT)
        return;
    int two = a->kind == IN_ZERO || b->kind == IN_ZERO;
    if (!(is_const(a) || a->kind == IN_ZERO) || !(is_const(b) || b->kind == IN_ZERO) || (two && !first))
        return;
    uint32_t va = const_value(a, is_alpha), vb = const_value(b, is_alpha), vd = const_value(d, is_alpha);
    for (int i = 0; i < 32; i += 8)
        if ((va >> i & 255) + (vd >> i & 255) > 255 || (vb >> i & 255) + (vd >> i & 255) > 255)
            return;
    *a = (In){.kind = IN_SRC, .src = GPU_CONSTANT, .constant = va + vd};
    *b = (In){.kind = IN_SRC, .src = GPU_CONSTANT, .constant = vb + vd};
    d->kind = IN_ZERO;
    fold_const(a, is_alpha);
    fold_const(b, is_alpha);
}

static int is_prev(const In *in) { return in->kind == IN_SRC && in->src == GPU_PREVIOUS; }

/* reduces d +/- lerp(a,b,c) to at most two PICA ops. The second op no longer
 * sees the previous TEV stage, only the first op's result: an input that is
 * the previous stage has to be used up in the first. */
static int plan_channel(In a, In b, In c, In d, int sub, uint32_t bias, int room, Op *ops)
{
    memset(ops, 0, 2 * sizeof *ops);
    In L1 = {0}, L2 = {0};
    int lkind;                          /* 0 zero, 1 single, 2 mul, 3 mul inv, 4 lerp */
    if (c.kind == IN_ZERO) { L1 = a; lkind = a.kind == IN_ZERO ? 0 : 1; }
    else if (c.kind == IN_ONE) { L1 = b; lkind = b.kind == IN_ZERO ? 0 : 1; }
    else if (a.kind == IN_ZERO && b.kind == IN_ZERO) lkind = 0;
    else if (a.kind == IN_ZERO) { L1 = b; L2 = c; lkind = b.kind == IN_ONE ? (L1 = c, 1) : 2; }
    else if (b.kind == IN_ZERO) { L1 = a; L2 = c; lkind = 3; }
    else lkind = 4;

    if (bias == 3 && !sub && b.kind == IN_ZERO && a.kind != IN_ZERO) {
        /* compare mode, "a > 0 ? c : 0" added to d. There is no compare here:
         * 4a clamped to 1 stands in for the test, exact for masks. */
        ops[0].func = GPU_REPLACE; ops[0].s[0] = a; ops[0].x4 = 1;
        ops[1].func = GPU_MULTIPLY_ADD; ops[1].prev_op[0] = 1; ops[1].s[1] = c; ops[1].s[2] = d;
        return 2;
    }

    int dz = d.kind == IN_ZERO;
    if (lkind == 4 && dz && !sub && (a.kind == IN_ONE || b.kind == IN_ONE) && !is_const(&c)) {
        /* between a colour and white (fireballs): (1 - c) + b * c, or
         * a * (1 - c) + c, with no constant for the white. As two constants in
         * one stage the white took the place of the colour. */
        int from = a.kind == IN_ONE;
        ops[0].func = GPU_MULTIPLY_ADD;
        ops[0].s[0] = from ? b : a; ops[0].s[1] = c; ops[0].inv[1] = !from; ops[0].s[2] = c; ops[0].inv[2] = from;
        return 1;
    }
    if (lkind == 4 && !sub && room >= 2 && is_const(&a) && is_const(&b) && !is_const(&d) && !is_prev(&c)) {
        /* a gradient between two fixed colours (skies): one constant per PICA
         * stage, so one end of it each. The buffer colour cannot be the second
         * one in the first stage, where it still reads as black. */
        ops[0].func = dz ? GPU_MODULATE : GPU_MULTIPLY_ADD;
        ops[0].s[0] = a; ops[0].s[1] = c; ops[0].inv[1] = 1; ops[0].s[2] = d;
        ops[1].func = GPU_MULTIPLY_ADD; ops[1].s[0] = b; ops[1].s[1] = c; ops[1].prev_op[2] = 1;
        return 2;
    }
    if (lkind == 0) {
        ops[0].func = GPU_REPLACE;
        ops[0].s[0] = dz ? (In){IN_ZERO} : d;
        return 1;
    }
    if (dz && !sub) {
        switch (lkind) {
        case 1: ops[0].func = GPU_REPLACE; ops[0].s[0] = L1; return 1;
        case 2: ops[0].func = GPU_MODULATE; ops[0].s[0] = L1; ops[0].s[1] = L2; return 1;
        case 3: ops[0].func = GPU_MODULATE; ops[0].s[0] = L1; ops[0].s[1] = L2; ops[0].inv[1] = 1; return 1;
        default: ops[0].func = GPU_INTERPOLATE; ops[0].s[0] = b; ops[0].s[1] = a; ops[0].s[2] = c; return 1;
        }
    }
    if (dz && sub) {
        ops[0].func = GPU_REPLACE;
        ops[0].s[0] = (In){IN_ZERO};
        return 1;
    }
    if (!sub) {
        if (lkind == 1) {
            ops[0].func = bias == 2 ? GPU_ADD_SIGNED : GPU_ADD;
            ops[0].s[0] = d; ops[0].s[1] = L1;
            return 1;
        }
        if (lkind == 2 || lkind == 3) {
            ops[0].func = GPU_MULTIPLY_ADD;
            ops[0].s[0] = L1; ops[0].s[1] = L2; ops[0].s[2] = d;
            ops[0].inv[1] = lkind == 3;
            return 1;
        }
        if (is_prev(&d) && !is_prev(&b) && !is_prev(&c)) {
            /* light textures add up one lerp per light: adding d last dropped
             * every light but the final one */
            ops[0].func = GPU_MULTIPLY_ADD; ops[0].s[0] = a; ops[0].s[1] = c; ops[0].inv[1] = 1; ops[0].s[2] = d;
            ops[1].func = GPU_MULTIPLY_ADD; ops[1].s[0] = b; ops[1].s[1] = c; ops[1].prev_op[2] = 1;
            return 2;
        }
        ops[0].func = GPU_INTERPOLATE; ops[0].s[0] = b; ops[0].s[1] = a; ops[0].s[2] = c;
        ops[1].func = GPU_ADD; ops[1].s[0] = d; ops[1].prev_op[1] = 1;
        return 2;
    }
    if (lkind == 1) {
        ops[0].func = GPU_SUBTRACT;
        ops[0].s[0] = d; ops[0].s[1] = L1;
        return 1;
    }
    if ((lkind == 2 || lkind == 3) && is_prev(&d)) {
        /* prev - a * c: a shade taken off (ribbons, the ground of the map).
         * There is no "multiply and subtract", but (1 - prev) + a * c is one
         * minus the result, and the next op turns it round. */
        if (room < 2) {
            ops[0].func = GPU_REPLACE; ops[0].s[0] = d;
            return 1;
        }
        ops[0].func = GPU_MULTIPLY_ADD;
        ops[0].s[0] = L1; ops[0].s[1] = L2; ops[0].inv[1] = lkind == 3;
        ops[0].s[2] = d; ops[0].inv[2] = 1;
        ops[1].func = GPU_REPLACE;
        ops[1].s[0].kind = IN_SRC; ops[1].s[0].src = GPU_PREVIOUS; ops[1].inv[0] = 1;
        return 2;
    }
    if (lkind == 2 || lkind == 3) {
        ops[0].func = GPU_MODULATE; ops[0].s[0] = L1; ops[0].s[1] = L2; ops[0].inv[1] = lkind == 3;
    } else {
        ops[0].func = GPU_INTERPOLATE; ops[0].s[0] = b; ops[0].s[1] = a; ops[0].s[2] = c;
    }
    ops[1].func = GPU_SUBTRACT; ops[1].s[0] = d; ops[1].prev_op[1] = 1;
    return 2;
}

/* "x * fixed + fixed" as the very first op: the second fixed input has no place
 * there, so it is added by an op of its own. */
static int plan_first(int room, Op *ops, int n, int is_alpha)
{
    const In *f = is_const(&ops[0].s[0]) ? &ops[0].s[0] : &ops[0].s[1];
    if (n != 1 || room < 2 || ops[0].func != GPU_MULTIPLY_ADD || !is_const(f) || !is_const(&ops[0].s[2])
        || const_value(f, is_alpha) == const_value(&ops[0].s[2], is_alpha))
        return n;
    ops[0].func = GPU_MODULATE;
    ops[0].prev_op[2] = 1;
    ops[1].func = GPU_ADD;
    ops[1].prev_op[0] = ops[1].prev_op[2] = 1;
    ops[1].s[1] = ops[0].s[2];
    ops[1].inv[1] = ops[0].inv[2];
    return 2;
}

/* The half a stage adds or takes off before it scales the result, for the
 * channels planned as one op. Left out, clouds with "(alpha - 0.5) * 2" were
 * all but solid (the sky of 7-1 was white). */
static int plan_bias(uint32_t bias, int room, Op *ops, int n)
{
    if ((bias != 1 && bias != 2) || n != 1 || room < 2 || ops[0].func == GPU_ADD_SIGNED)
        return n;
    ops[1].func = bias == 1 ? GPU_ADD : GPU_SUBTRACT;
    ops[1].prev_op[0] = ops[1].prev_op[2] = 1;
    ops[1].s[1].kind = IN_HALF;
    return 2;
}

/* Constants an operation reads: each PICA stage has one constant color, and
 * the combiner buffer starts out as a second one (until a stage updates the
 * buffer). An operand only reads some bytes of it (rgb, alpha or one
 * component), so two constants can share a color when those bytes agree. */
typedef struct {
    uint32_t val, mask;           /* stage constant and the bytes in use */
    uint32_t *bval, *bmask;       /* buffer color, for the whole program */
    int buf_ok;                   /* the buffer still holds its color */
} Consts;

static int fits(uint32_t *val, uint32_t *mask, uint32_t want, uint32_t bytes)
{
    if ((*val ^ want) & *mask & bytes)
        return 0;
    *val = (*val & ~bytes) | (want & bytes);
    *mask |= bytes;
    return 1;
}

/* resolves an In to a PICA source/operand */
static void resolve(const In *in, int inv, int is_alpha, Consts *k, GPU_TEVSRC *src, int *op)
{
    uint32_t want;
    int base_op = in->op;
    switch (in->kind) {
    case IN_ZERO: want = 0x00000000; base_op = 0; break;
    case IN_ONE: want = 0xFFFFFFFF; base_op = 0; break;
    case IN_HALF: want = 0x80808080; base_op = 0; break;
    default:
        if (in->src != GPU_CONSTANT) {
            *src = in->src;
            *op = base_op + (inv ? 1 : 0);
            return;
        }
        want = in->constant;
    }
    uint32_t bytes = operand_bytes(is_alpha, base_op);
    *src = GPU_CONSTANT;
    if (!fits(&k->val, &k->mask, want, bytes) && k->buf_ok && fits(k->bval, k->bmask, want, bytes))
        *src = GPU_PREVIOUS_BUFFER;
    /* else: both colors taken, keep the stage constant (approximation) */
    *op = base_op + (inv ? 1 : 0);
}

static void emit_op(C3D_TexEnv *env, const Op *op, int is_alpha, Consts *k)
{
    GPU_TEVSRC src[3] = {GPU_PREVIOUS, GPU_PREVIOUS, GPU_PREVIOUS};
    int ops[3] = {0, 0, 0};
    for (int i = 0; i < 3; i++) {
        if (op->prev_op[i]) {
            src[i] = GPU_PREVIOUS;
            ops[i] = 0;
            continue;
        }
        if (op->s[i].kind == IN_ZERO && i > 0 && op->func == GPU_REPLACE)
            continue;
        resolve(&op->s[i], op->inv[i], is_alpha, k, &src[i], &ops[i]);
    }
    C3D_TexEnvSrc(env, is_alpha ? C3D_Alpha : C3D_RGB, src[0], src[1], src[2]);
    if (is_alpha)
        C3D_TexEnvOpAlpha(env, (GPU_TEVOP_A)ops[0], (GPU_TEVOP_A)ops[1], (GPU_TEVOP_A)ops[2]);
    else
        C3D_TexEnvOpRgb(env, (GPU_TEVOP_RGB)ops[0], (GPU_TEVOP_RGB)ops[1], (GPU_TEVOP_RGB)ops[2]);
    C3D_TexEnvFunc(env, is_alpha ? C3D_Alpha : C3D_RGB, op->func);
}

/* Does a stage after `s` read what register `reg` holds after `s`? */
static int read_later(int reg, int alpha, int s, int nstages)
{
    for (int t = s + 1; t < nstages; t++) {
        uint32_t ce = g_gx.bp[BP_TEV_COLOR(t)], ae = g_gx.bp[BP_TEV_ALPHA(t)];
        for (int k = 0; k < 4; k++)
            if ((int)BITS(ce, k * 4, 4) == reg * 2 + alpha || (alpha && (int)BITS(ae, 4 + k * 3, 3) == reg))
                return 1;
        if ((int)BITS(alpha ? ae : ce, 22, 2) == reg)
            return 0;
    }
    return 0;
}

/* The stage about to be made, at PICA stage `cur`, takes the place of the last
 * result: does the buffer have to keep that one? It has room for one. */
static void keep_result(const RegState *rs, int alpha, int s, int nstages, int cur, int *mask, int *buffered)
{
    int dest = (int)BITS(g_gx.bp[alpha ? BP_TEV_ALPHA(s) : BP_TEV_COLOR(s)], 22, 2), used = 0;
    for (int r = 0; r < 4; r++)
        used |= *buffered >= 0 && rs[r].pica_stage == *buffered && read_later(r, alpha, s - 1, nstages);
    for (int r = used ? 1 : 0; r < 4; r++)
        if (rs[r].pica_stage == cur - 1 && dest != r && read_later(r, alpha, s, nstages)) {
            *mask |= 1 << (cur - 1);
            *buffered = cur - 1;
        }
}

static void build_program(const DrawSetup *ds, Program *p)
{
    uint32_t gen = g_gx.bp[BP_GENMODE];
    int nstages = (int)BITS(gen, 10, 4) + 1;
    RegState rs_rgb[4], rs_a[4];
    for (int i = 0; i < 4; i++)
        rs_rgb[i].pica_stage = rs_a[i].pica_stage = -1;
    memset(p, 0, sizeof *p);
    int buffered = -1, buffered_a = -1;     /* PICA stage whose output the buffer holds */
    uint32_t buf_bytes = 0;     /* bytes of the buffer color in use */

    for (int s = 0; s < nstages && p->n < 6; s++) {
        uint32_t tref = g_gx.bp[BP_TREF(s)] >> ((s & 1) * 12);
        uint32_t map = BITS(tref, 0, 3), en = BITS(tref, 6, 1);
        uint32_t cenv = g_gx.bp[BP_TEV_COLOR(s)], aenv = g_gx.bp[BP_TEV_ALPHA(s)];
        uint32_t ksel = g_gx.bp[BP_KSEL(s / 2)] >> ((s & 1) * 10);
        uint32_t kc = BITS(ksel, 4, 5), ka = BITS(ksel, 9, 5);
        int unit = en ? ds->unit[map] : -1;
        int tswap = (int)BITS(aenv, 2, 2), rswap = (int)BITS(aenv, 0, 2);

        int cur = p->n;
        if (cur >= 1 && cur <= 4) {
            keep_result(rs_rgb, 0, s, nstages, cur, &p->buf_mask_rgb, &buffered);
            keep_result(rs_a, 1, s, nstages, cur, &p->buf_mask_a, &buffered_a);
        }

        In ci[4], ai[4];
        uint32_t csel[4] = {BITS(cenv, 12, 4), BITS(cenv, 8, 4), BITS(cenv, 4, 4), BITS(cenv, 0, 4)};
        uint32_t asel[4] = {BITS(aenv, 13, 3), BITS(aenv, 10, 3), BITS(aenv, 7, 3), BITS(aenv, 4, 3)};
        for (int k = 0; k < 4; k++) {
            build_input(0, csel[k], unit, tswap, rswap, kc, ka, rs_rgb, rs_a, cur, buffered, buffered_a, &ci[k]);
            build_input(1, asel[k], unit, tswap, rswap, kc, ka, rs_rgb, rs_a, cur, buffered, buffered_a, &ai[k]);
        }
        for (int k = 0; k < 4; k++) {
            fold_const(&ci[k], 0);
            fold_const(&ai[k], 1);
        }
        /* A fourth texture has no unit and reads as white: right for one that
         * multiplies, but a sheen added on top (the castle of 1-1) burnt the
         * whole model out. Added ones are left out instead, unless they light
         * a colour worked out by an earlier stage: that is the main light, and
         * without it the model is black (the presents of the opening). */
        int lights = csel[1] >= 8 ? (int)csel[2] : (int)csel[1];
        lights = lights < 8 && !(lights & 1) && rs_rgb[lights / 2].pica_stage >= 0;
        if (en && unit < 0 && csel[0] == 15 && csel[3] != 15 && !lights)
            for (int k = 1; k < 3; k++)
                if (csel[k] == 8 || csel[k] == 9)
                    ci[k].kind = IN_ZERO;
        /* The same when it only says how much of another colour comes over an
         * earlier result: as white it was all of it (the cliffs and the pipes
         * of the map of world 6 were plain white). */
        if (en && unit < 0 && (csel[2] == 8 || csel[2] == 9) && csel[0] < 8 && !(csel[0] & 1) && rs_rgb[csel[0] / 2].pica_stage >= 0)
            ci[2].kind = IN_ZERO;
        Op cop[2], aop[2];
        int room = 6 - p->n - (nstages - s - 1);    /* leave one for each stage to come */
        if (room >= 2 && !BITS(cenv, 18, 1) && BITS(cenv, 16, 2) != 3)
            fold_added(&ci[0], &ci[1], &ci[2], &ci[3], 0, p->n == 0);
        if (room >= 2 && !BITS(aenv, 18, 1) && BITS(aenv, 16, 2) != 3)
            fold_added(&ai[0], &ai[1], &ai[2], &ai[3], 1, p->n == 0);
        int nc = plan_channel(ci[0], ci[1], ci[2], ci[3], (int)BITS(cenv, 18, 1), BITS(cenv, 16, 2), room, cop);
        int na = plan_channel(ai[0], ai[1], ai[2], ai[3], (int)BITS(aenv, 18, 1), BITS(aenv, 16, 2), room, aop);
        if (p->n == 0) {
            nc = plan_first(room, cop, nc, 0);
            na = plan_first(room, aop, na, 1);
        }
        nc = plan_bias(BITS(cenv, 16, 2), room, cop, nc);
        na = plan_bias(BITS(aenv, 16, 2), room, aop, na);
        int steps = nc > na ? nc : na;
        if (p->n + steps > 6)
            steps = 6 - p->n;
        for (int k = 0; k < steps; k++) {
            C3D_TexEnv *env = &p->env[p->n];
            C3D_TexEnvInit(env);
            /* a result is in the buffer from the second stage after its own on */
            int kept = p->buf_mask_rgb | p->buf_mask_a;
            Consts consts = {0, 0, &p->buf_color, &buf_bytes, p->n > 0 && (!kept || p->n <= __builtin_ctz((unsigned)kept) + 1)};
            if (k < nc) emit_op(env, &cop[k], 0, &consts);
            else { C3D_TexEnvSrc(env, C3D_RGB, GPU_PREVIOUS, 0, 0); C3D_TexEnvFunc(env, C3D_RGB, GPU_REPLACE); }
            if (k < na) emit_op(env, &aop[k], 1, &consts);
            else { C3D_TexEnvSrc(env, C3D_Alpha, GPU_PREVIOUS, 0, 0); C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE); }
            C3D_TexEnvColor(env, consts.val);
            if (k == steps - 1) {
                static const GPU_TEVSCALE sc_map[4] = {GPU_TEVSCALE_1, GPU_TEVSCALE_2, GPU_TEVSCALE_4, GPU_TEVSCALE_1};
                /* bias 3 is compare mode, where these bits are the operand size */
                C3D_TexEnvScale(env, C3D_RGB, BITS(cenv, 16, 2) == 3 ? GPU_TEVSCALE_1 : sc_map[BITS(cenv, 20, 2)]);
                C3D_TexEnvScale(env, C3D_Alpha, BITS(aenv, 16, 2) == 3 ? GPU_TEVSCALE_1 : sc_map[BITS(aenv, 20, 2)]);
            }
            if (k < nc && cop[k].x4) C3D_TexEnvScale(env, C3D_RGB, GPU_TEVSCALE_4);
            if (k < na && aop[k].x4) C3D_TexEnvScale(env, C3D_Alpha, GPU_TEVSCALE_4);
            p->n++;
        }
        rs_rgb[BITS(cenv, 22, 2)].pica_stage = p->n - 1;
        rs_a[BITS(aenv, 22, 2)].pica_stage = p->n - 1;
    }
    if (p->n == 0) {
        C3D_TexEnvInit(&p->env[0]);
        C3D_TexEnvSrc(&p->env[0], C3D_Both, GPU_PRIMARY_COLOR, 0, 0);
        p->n = 1;
    }
}

/* the TEV -> combiner translation only depends on registers that change
 * rarely between draws: cache it */
#define PROG_CACHE 256
typedef struct {
    uint32_t key[96];
    int n;
    Program prog;
} CachedProg;
static CachedProg s_pcache[PROG_CACHE];

/* the registers and konst colours the stages read, two bits each: ar, bg */
static uint32_t tev_used(int nstages)
{
    uint32_t used = 3;
    for (int s = 0; s < nstages; s++) {
        uint32_t ce = g_gx.bp[BP_TEV_COLOR(s)], ae = g_gx.bp[BP_TEV_ALPHA(s)];
        uint32_t ksel = g_gx.bp[BP_KSEL(s / 2)] >> ((s & 1) * 10), kc = BITS(ksel, 4, 5), ka = BITS(ksel, 9, 5);
        int konst = 0;
        for (int k = 0; k < 4; k++) {
            uint32_t c = BITS(ce, k * 4, 4), a = BITS(ae, 4 + k * 3, 3);
            if (c < 8) used |= 3u << (c & 6);
            if (a < 4) used |= 3u << (a * 2);
            konst |= (c == 14) | (a == 6) << 1;
        }
        if ((konst & 1) && kc >= 0x0C) used |= 0x300u << (kc & 3) * 2;
        if (konst && ka >= 0x10) used |= 0x300u << (ka & 3) * 2;
    }
    return used;
}

static int prog_key(const DrawSetup *ds, uint32_t *k, uint32_t *used)
{
    uint32_t gen = g_gx.bp[BP_GENMODE];
    int n = 0, nstages = (int)BITS(gen, 10, 4) + 1;
    k[n++] = (uint32_t)nstages;
    for (int i = 0; i < (nstages + 1) / 2; i++)
        k[n++] = g_gx.bp[BP_TREF(i * 2)];
    for (int s = 0; s < nstages; s++) {
        k[n++] = g_gx.bp[BP_TEV_COLOR(s)];
        k[n++] = g_gx.bp[BP_TEV_ALPHA(s)];
    }
    for (int i = 0; i < 8; i++)
        k[n++] = g_gx.bp[BP_KSEL(i)];
    for (int i = 0; i < 8; i++)
        k[n++] = (uint32_t)(ds->unit[i] + 1);
    *used = tev_used(nstages);
    for (uint32_t m = *used; m; m &= m - 1)
        k[n++] = g_gx.tev_raw[__builtin_ctz(m)];
    return n;
}

/* test: the file "tev_log" has each new material written to the log */
static void log_program(const DrawSetup *ds, const Program *p)
{
    static int on = -1;
    if (on < 0)
        on = rt_debug_flag("tev_log");
    if (!on)
        return;
    static uint32_t seen[1024];
    int nstages = (int)BITS(g_gx.bp[BP_GENMODE], 10, 4) + 1;
    uint32_t h = 2166136261u;
    for (int i = 0; i < nstages * 2; i++)
        h = (h ^ g_gx.bp[BP_TEV_COLOR(0) + i]) * 16777619u;
    for (int i = 0; i < nstages; i++)
        h = (h ^ g_gx.bp[BP_TREF(i)] ^ g_gx.bp[BP_CMODE0]) * 16777619u;
    if (seen[h >> 22] == h)
        return;
    seen[h >> 22] = h;
    rt_log("[tev] %d stages, %d here; regs %08lX %08lX %08lX %08lX konst %08lX %08lX %08lX %08lX; blend %08lX alpha %08lX chans %lu", nstages, p->n,
           (unsigned long)pack_rgba8(g_gx.tev_reg[0]), (unsigned long)pack_rgba8(g_gx.tev_reg[1]), (unsigned long)pack_rgba8(g_gx.tev_reg[2]),
           (unsigned long)pack_rgba8(g_gx.tev_reg[3]), (unsigned long)pack_rgba8(g_gx.tev_konst[0]), (unsigned long)pack_rgba8(g_gx.tev_konst[1]),
           (unsigned long)pack_rgba8(g_gx.tev_konst[2]), (unsigned long)pack_rgba8(g_gx.tev_konst[3]), (unsigned long)g_gx.bp[BP_CMODE0],
           (unsigned long)g_gx.bp[BP_ALPHACOMPARE], (unsigned long)BITS(g_gx.bp[BP_GENMODE], 4, 3));
    for (int s = 0; s < nstages; s++) {
        uint32_t tref = g_gx.bp[BP_TREF(s)] >> ((s & 1) * 12);
        int map = (int)BITS(tref, 0, 3), on_ = (int)BITS(tref, 6, 1);
        uint32_t im = on_ ? g_gx.bp[BP_TX_IMAGE0(map)] : 0;
        rt_log("[tev]   %d: color %06lX alpha %06lX ksel %03lX map %d (%lux%lu format %lu at %08lX) coord %lu unit %d ras %lu", s, (unsigned long)g_gx.bp[BP_TEV_COLOR(s)] & 0xFFFFFF,
               (unsigned long)g_gx.bp[BP_TEV_ALPHA(s)] & 0xFFFFFF, (unsigned long)(g_gx.bp[BP_KSEL(s / 2)] >> ((s & 1) * 10) >> 4 & 0x3FF),
               on_ ? map : -1, (unsigned long)BITS(im, 0, 10) + 1, (unsigned long)BITS(im, 10, 10) + 1, (unsigned long)BITS(im, 20, 4),
               on_ ? (unsigned long)g_gx.bp[BP_TX_IMAGE3(map)] << 5 & 0x3FFFFFFFul : 0, (unsigned long)BITS(tref, 3, 3), on_ ? ds->unit[map] : -1, (unsigned long)BITS(tref, 7, 3));
    }
}

static const Program *cached_program(const DrawSetup *ds)
{
    uint32_t key[96], used;
    int n = prog_key(ds, key, &used);
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++)
        h = (h ^ key[i]) * 16777619u;
    CachedProg *c = &s_pcache[(h ^ (h >> 16)) % PROG_CACHE];
    if (c->n != n || memcmp(c->key, key, n * sizeof key[0])) {
        memcpy(c->key, key, n * sizeof key[0]);
        c->n = n;
        build_program(ds, &c->prog);
        c->prog.used = used;
        log_program(ds, &c->prog);
    }
    return &c->prog;
}

static void apply_program(const Program *p)
{
    static C3D_TexEnv s_env[6];
    static int rgb, a;
    static uint32_t color;
    for (int i = 0; i < 6; i++) {
        C3D_TexEnv none;
        const C3D_TexEnv *e = &p->env[i];
        if (i >= p->n) {
            C3D_TexEnvInit(&none);         /* passthrough of previous */
            e = &none;
        }
        if (s_env_ok && !memcmp(&s_env[i], e, sizeof *e))
            continue;
        s_env[i] = *e;
        *C3D_GetTexEnv(i) = *e;
    }
    if (!s_env_ok || rgb != p->buf_mask_rgb || a != p->buf_mask_a || color != p->buf_color) {
        C3D_TexEnvBufUpdate(C3D_RGB, rgb = p->buf_mask_rgb);
        C3D_TexEnvBufUpdate(C3D_Alpha, a = p->buf_mask_a);
        C3D_TexEnvBufColor(color = p->buf_color);
    }
    s_env_ok = 1;
    s_used = p->used;
}

/* ---------------------------------------------------------------- draws */

static void setup_indirect(IndUnit *iu, int stage, int map)
{
    uint32_t gen = g_gx.bp[BP_GENMODE];
    int nind = (int)BITS(gen, 16, 3), ngen = (int)BITS(gen, 0, 4);
    uint32_t ic = g_gx.bp[0x10 + stage];
    uint32_t bt = BITS(ic, 0, 2), ifmt = BITS(ic, 2, 2), mid = BITS(ic, 9, 4);
    uint32_t sw = BITS(ic, 13, 3), tw = BITS(ic, 16, 3), add = BITS(ic, 20, 1);
    iu->on = 0;
    if ((int)bt >= nind || ifmt || mid < 1 || mid > 3 || sw < 6 || tw < 6 || add)
        return;
    uint32_t iref = g_gx.bp[0x27];
    int imap = (int)BITS(iref, bt * 6, 3), icoord = (int)BITS(iref, bt * 6 + 3, 3);
    if (icoord >= ngen)
        return;
    uint32_t img0 = g_gx.bp[BP_TX_IMAGE0(imap)];
    uint32_t addr = (g_gx.bp[BP_TX_IMAGE3(imap)] & 0xFFFFFF) << 5;
    int w = (int)BITS(img0, 0, 10) + 1, h = (int)BITS(img0, 10, 10) + 1;
    iu->tiled = NULL;
    iu->rgba = NULL;
    GpuTex *g = find_efb_copy(addr, w, h);
    if (g) {
        /* rendered by the GPU: read last frame's pixels */
        g->idle = 0;
        if (g->read_frame != s_frame + 1) {
            g->read_frame = s_frame + 1;
            cpu_view(g->tex.data, g->tex.size);
        }
        iu->tiled = (const uint32_t *)g->tex.data;
        iu->tw = g->tex.width;
        iu->th = g->tex.height;
    } else {
        const GXTexture *t = gx_get_texture(imap);
        if (!t)
            return;
        iu->rgba = t->rgba;
        iu->key = t->key;
        iu->dw = t->width;
        iu->dh = t->height;
    }
    iu->gw = w;
    iu->gh = h;
    iu->icoord = icoord;
    uint32_t imode = g_gx.bp[BP_TX_MODE0(imap)];
    iu->ws = (int)BITS(imode, 0, 2);
    iu->wt = (int)BITS(imode, 2, 2);
    uint32_t ss = g_gx.bp[0x25 + bt / 2] >> ((bt & 1) * 8);
    iu->ss_s = (int)BITS(ss, 0, 4);
    iu->ss_t = (int)BITS(ss, 4, 4);
    iu->bias = (int)BITS(ic, 4, 3);
    uint32_t r[3];
    for (int i = 0; i < 3; i++)
        r[i] = g_gx.bp[0x06 + (mid - 1) * 3 + i];
    for (int i = 0; i < 3; i++) {
        iu->m[0][i] = (int32_t)(r[i] << 21) >> 21;
        iu->m[1][i] = (int32_t)((r[i] >> 11) << 21) >> 21;
    }
    iu->shift = 17 - (int)(BITS(r[0], 22, 2) | BITS(r[1], 22, 2) << 2 | BITS(r[2], 22, 2) << 4);
    uint32_t simg = g_gx.bp[BP_TX_IMAGE0(map)];
    iu->inv_w = 1.0f / ((BITS(simg, 0, 10) + 1) * 128.0f);
    iu->inv_h = 1.0f / ((BITS(simg, 10, 10) + 1) * 128.0f);
    iu->on = 1;
}

static int wrap_texel(int x, int n, int mode)
{
    if (mode == 0)
        return x < 0 ? 0 : x >= n ? n - 1 : x;
    int p = mode == 2 ? 2 * n : n;
    x %= p;
    if (x < 0)
        x += p;
    return x < n ? x : p - 1 - x;
}

/* indirect texel (x, y) in guest texels, as the (a, b, g) the TEV reads */
static void ind_texel(const IndUnit *iu, int x, int y, float out[3])
{
    x = wrap_texel(x, iu->gw, iu->ws);
    y = wrap_texel(y, iu->gh, iu->wt);
    if (iu->tiled) {
        int my = iu->th - 1 - y;
        uint32_t c = iu->tiled[((uint32_t)(my >> 3) * (iu->tw >> 3) + (x >> 3)) * 64 + morton8(x & 7, my & 7)];
        out[0] = (float)(c & 255);            /* A, B, G: ABGR in memory */
        out[1] = (float)((c >> 8) & 255);
        out[2] = (float)((c >> 16) & 255);
    } else {
        const uint8_t *p = (const uint8_t *)&iu->rgba[(y * iu->dh / iu->gh) * iu->dw + x * iu->dw / iu->gw];
        out[0] = p[3];
        out[1] = p[2];
        out[2] = p[1];
    }
}

/* What the indirect texture holds at a coordinate, filtered and biased. The
 * stage's own coordinate is ind_matrix() times this. */
static void ind_vec(const IndUnit *iu, const float *tc, float ic[3])
{
    float q = tc[2] != 0 ? tc[2] : 1.0f;
    float x = tc[0] / q / (float)(1 << iu->ss_s) * iu->gw - 0.5f;
    float y = tc[1] / q / (float)(1 << iu->ss_t) * iu->gh - 0.5f;
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float fx = x - x0, fy = y - y0, a[3], b[3], c[3], d[3];
    ind_texel(iu, x0, y0, a);
    ind_texel(iu, x0 + 1, y0, b);
    ind_texel(iu, x0, y0 + 1, c);
    ind_texel(iu, x0 + 1, y0 + 1, d);
    for (int k = 0; k < 3; k++) {
        ic[k] = (a[k] * (1 - fx) + b[k] * fx) * (1 - fy) + (c[k] * (1 - fx) + d[k] * fx) * fy;
        if (iu->bias & (1 << k))
            ic[k] -= 128.0f;
    }
}

/* rows for the stage's normalized s and t */
static void ind_matrix(const IndUnit *iu, float m[2][4])
{
    float k = 1.0f / 8.0f * ldexpf(1.0f, -iu->shift);
    for (int i = 0; i < 3; i++) {
        m[0][i] = iu->m[0][i] * k * iu->inv_w;
        m[1][i] = iu->m[1][i] * k * iu->inv_h;
    }
    m[0][3] = m[1][3] = 0;
}

static void ind_coord(const IndUnit *iu, const float *tc, float *s, float *t)
{
    float ic[3], m[2][4];
    ind_vec(iu, tc, ic);
    ind_matrix(iu, m);
    *s = m[0][0] * ic[0] + m[0][1] * ic[1] + m[0][2] * ic[2];
    *t = m[1][0] * ic[0] + m[1][1] * ic[1] + m[1][2] * ic[2];
}

/* Which texgens and which rasterized color channel a primitive will actually
 * be drawn with, from the TEV stage configuration alone: no texture lookups,
 * so this is cheap enough to ask per primitive, and the answer only changes
 * when a BP register does. The CPU transform uses it to skip the texgens and
 * the color channel nothing samples (gx_vertex.c). The unit and channel rules
 * mirror setup_textures below, which decides the same thing for the GPU. */
void gfx_cpu_need(GXCpuNeed *need)
{
    static GXCpuNeed s_cache;
    static uint32_t s_cache_gen = ~0u;
    if (s_cache_gen != g_gx_state_gen) {
        uint32_t gen = g_gx.bp[BP_GENMODE];
        int nstages = (int)BITS(gen, 10, 4) + 1, nind = (int)BITS(gen, 16, 3);
        int used[8] = {0}, nunits = 0, use_chan[2] = {0, 0};
        uint32_t tex = 0;
        for (int s = 0; s < nstages; s++) {
            uint32_t tref = g_gx.bp[BP_TREF(s)] >> ((s & 1) * 12);
            uint32_t map = BITS(tref, 0, 3), coord = BITS(tref, 3, 3);
            uint32_t en = BITS(tref, 6, 1), chan = BITS(tref, 7, 3);
            if (chan < 2)
                use_chan[chan] = 1;
            if (!en || used[map] || nunits >= 3)
                continue;
            used[map] = 1;
            nunits++;
            tex |= 1u << coord;
            /* a stage whose coordinate comes from an indirect lookup reads the
             * indirect texgen as well (setup_indirect) */
            if (nind) {
                uint32_t bt = BITS(g_gx.bp[0x10 + s], 0, 2);
                if ((int)bt < nind)
                    tex |= 1u << BITS(g_gx.bp[0x27], bt * 6 + 3, 3);
            }
        }
        s_cache.tex = tex & 0xFF;
        s_cache.chan = 1u << (use_chan[1] && !use_chan[0] ? 1 : 0);
        s_cache_gen = g_gx_state_gen;
    }
    *need = s_cache;
}

/* the texture of unit u as the registers have it now; 1: whether there is one
 * changed */
static int bind_unit(DrawSetup *ds, int u, float scale[2])
{
    int map = ds->unit_map[u], had = ds->unit[map] >= 0;
    GpuTex *g = gpu_texture(map);
    if (!g) {
        ds->unit[map] = -1;
        return had;
    }
    ds->unit[map] = u;
    uint32_t mode = g_gx.bp[BP_TX_MODE0(map)];
    static const GPU_TEXTURE_WRAP_PARAM wrap[4] = {GPU_CLAMP_TO_EDGE, GPU_REPEAT, GPU_MIRRORED_REPEAT, GPU_REPEAT};
    C3D_TexSetWrap(&g->tex, wrap[BITS(mode, 0, 2)], wrap[BITS(mode, 2, 2)]);
    uint32_t minf = BITS(mode, 5, 3);
    C3D_TexSetFilter(&g->tex, BITS(mode, 4, 1) ? GPU_LINEAR : GPU_NEAREST,
                     (minf == 1 || minf == 3 || minf == 5) ? GPU_LINEAR : GPU_NEAREST);
    C3D_TexBind(u, &g->tex);
    ds->unit_flip[u] = !g->efb_copy;
    scale[0] = (float)g->w / ((g->fx ? g->fx : 1) * g->tex.width);
    scale[1] = (float)g->h / ((g->fy ? g->fy : 1) * g->tex.height);
    return !had;
}

static void setup_textures(DrawSetup *ds, float scale[3][2])
{
    uint32_t gen = g_gx.bp[BP_GENMODE];
    int nstages = (int)BITS(gen, 10, 4) + 1;
    int use_chan[2] = {0, 0};
    for (int i = 0; i < 8; i++)
        ds->unit[i] = -1;
    ds->nunits = 0;
    ds->mask_map = -1;
    for (int s = 0; s < nstages; s++) {
        uint32_t tref = g_gx.bp[BP_TREF(s)] >> ((s & 1) * 12);
        uint32_t map = BITS(tref, 0, 3), coord = BITS(tref, 3, 3), en = BITS(tref, 6, 1), chan = BITS(tref, 7, 3);
        if (chan < 2)
            use_chan[chan] = 1;
        if (en && ds->unit[map] < 0 && ds->nunits >= 3 && ds->mask_map < 0) {
            /* No unit left. The world map's paths fade in through a mask that
             * comes fourth, and without it locked paths showed: a stage that
             * passes the colour on and does alpha = previous * texture can be
             * done in the vertex alpha instead (tl_write_verts). */
            uint32_t ce = g_gx.bp[BP_TEV_COLOR(s)], ae = g_gx.bp[BP_TEV_ALPHA(s)];
            uint32_t ab = BITS(ae, 10, 3), ac = BITS(ae, 7, 3);
            if ((ce & 0xFFFF) == 0xFFF0 && BITS(ae, 13, 3) == 7 && BITS(ae, 4, 3) == 7 && BITS(ae, 16, 6) == 8 &&
                ((ab == 4 && ac == 0) || (ab == 0 && ac == 4))) {
                ds->mask_map = (int)map;
                ds->mask_coord = (int)coord;
            }
        }
        if (!en || ds->unit[map] >= 0 || ds->nunits >= 3)
            continue;
        ds->unit[map] = ds->nunits;
        ds->unit_map[ds->nunits] = (int)map;
        ds->unit_coord[ds->nunits] = (int)coord;
        ds->unit_stage[ds->nunits] = s;
        ds->nunits++;
    }
    ds->chan = use_chan[1] && !use_chan[0] ? 1 : 0;
    for (int u = 0; u < 3; u++) {
        scale[u][0] = scale[u][1] = 1.0f;
        ds->unit_flip[u] = 0;
        ds->ind[u].on = 0;
        if (u >= ds->nunits)
            continue;
        if (BITS(gen, 16, 3))
            setup_indirect(&ds->ind[u], ds->unit_stage[u], ds->unit_map[u]);
        bind_unit(ds, u, scale[u]);
    }
}

/* viewport mapping, folded per draw: rt = clip * a + w * b, where the EFB's x
 * becomes the target's y and the other way round (EfbMap) */
typedef struct { float ax, bx, ay, by, az, bz; } RtMap;

/* the part of the EFB this draw goes to */
static const EfbMap *draw_map(void)
{
    int oy = (int)BITS(g_gx.bp[BP_SCISSOR_OFFSET], 10, 10) * 2, y0 = (int)BITS(g_gx.bp[BP_SCISSOR_TL], 0, 11) - oy;
    float top = gx_xf_float(g_gx.xf_regs[XF_VIEWPORT + 4]) - fabsf(gx_xf_float(g_gx.xf_regs[XF_VIEWPORT + 1])) - (float)oy;
    return efb_map(top >= (float)s_rows - 0.5f ? s_rows : y0);
}

static void rt_map(RtMap *m)
{
    float wd = gx_xf_float(g_gx.xf_regs[XF_VIEWPORT]), ht = gx_xf_float(g_gx.xf_regs[XF_VIEWPORT + 1]);
    float zr = gx_xf_float(g_gx.xf_regs[XF_VIEWPORT + 2]), xo = gx_xf_float(g_gx.xf_regs[XF_VIEWPORT + 3]);
    float yo = gx_xf_float(g_gx.xf_regs[XF_VIEWPORT + 4]), fz = gx_xf_float(g_gx.xf_regs[XF_VIEWPORT + 5]);
    uint32_t off = g_gx.bp[BP_SCISSOR_OFFSET];
    float ox = (float)(BITS(off, 0, 10) * 2), oy = (float)(BITS(off, 10, 10) * 2);
    const EfbMap *e = draw_map();
    const float half = RT_SIZE / 2;
    /* EFB pixel = clip/w * scale + origin; done in homogeneous form */
    m->ax = -wd * e->kx / half;
    m->bx = 1.0f - (xo - ox) * e->kx / half;
    m->ay = -ht * e->ky / half;
    m->by = (e->top - (yo - oy) * e->ky) / half - 1.0f;
    m->az = zr / 16777216.0f;
    m->bz = fz / 16777216.0f - 1.0f;
}

static void to_rt(const GXVertex *v, const DrawSetup *ds, const float scale[3][2], const RtMap *m, CVert *o)
{
    float w = v->pos[3];
    o->pos[0] = v->pos[1] * m->ay + w * m->by;
    o->pos[1] = v->pos[0] * m->ax + w * m->bx;
    o->pos[2] = v->pos[2] * m->az + w * m->bz;
    o->pos[3] = w;
    memcpy(o->col, v->color[ds->chan], sizeof o->col);
    for (int u = 0; u < 3; u++) {
        if (u < ds->nunits) {
            float s, tt;
            if (ds->ind[u].on) {
                ind_coord(&ds->ind[u], v->tex[ds->ind[u].icoord], &s, &tt);
            } else {
                const float *t = v->tex[ds->unit_coord[u]];
                float q = t[2];
                if (q == 1.0f || q == 0.0f) {   /* texgen without projection */
                    s = t[0];
                    tt = t[1];
                } else {
                    float r = 1.0f / q;
                    s = t[0] * r;
                    tt = t[1] * r;
                }
            }
            o->tc[u][0] = s * scale[u][0];
            o->tc[u][1] = tt * scale[u][1];
            if (ds->unit_flip[u])
                o->tc[u][1] = 1.0f - o->tc[u][1];
        } else {
            o->tc[u][0] = o->tc[u][1] = 0;
        }
    }
}

static void set_scissor(void)
{
    uint32_t tl = g_gx.bp[BP_SCISSOR_TL], br = g_gx.bp[BP_SCISSOR_BR], off = g_gx.bp[BP_SCISSOR_OFFSET];
    int ox = (int)BITS(off, 0, 10) * 2, oy = (int)BITS(off, 10, 10) * 2;
    int x0 = (int)BITS(tl, 12, 11) - ox, y0 = (int)BITS(tl, 0, 11) - oy;
    int x1 = (int)BITS(br, 12, 11) - ox + 1, y1 = (int)BITS(br, 0, 11) - oy + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > EFB_W) x1 = EFB_W;
    if (y1 > EFB_H) y1 = EFB_H;
    const EfbMap *e = draw_map();
    if (e == &s_map[0] && y1 > s_rows) y1 = s_rows;
    int left = (int)(e->top - y1 * e->ky + 0.01f), right = (int)(e->top - y0 * e->ky + 0.5f);
    int bottom = (int)(RT_SIZE - x1 * e->kx + 0.01f), top = (int)(RT_SIZE - x0 * e->kx + 0.5f);
    if (x0 >= x1 || y0 >= y1 || left >= right || bottom >= top) {
        /* nothing visible: a pixel outside the EFB's part of the target, not
         * an inside-out rectangle the GPU has to make sense of */
        left = bottom = RT_SIZE - 1;
        right = top = RT_SIZE;
    }
    C3D_SetScissor(GPU_SCISSOR_NORMAL, (u32)left, (u32)bottom, (u32)right, (u32)top);
}

/* unique vertices are converted once and drawn with an index list (strips
 * and quads otherwise duplicate most vertices) */
/* ------------------------------------------------------------- batching
 * NSMBW draws thousands of tiny primitives per frame (tile quads, model
 * strips) and a citro3d draw costs far more than its vertices. Consecutive
 * primitives whose state is identical are appended to one open draw, which
 * goes out when the state changes or anything else touches the GPU (EFB
 * copies, clears, present, a mid-frame split).
 *
 * gx.c marks the registers that are written with another value; state_look()
 * sorts what they mean for the draw set up last. Position matrix rows are per
 * vertex: a row the open batch uses may not change before it is drawn. */

typedef struct {
    int open, tl;                 /* tl: GPU transform vertices (TLVert) */
    uint8_t *vbase;               /* first vertex */
    uint32_t nverts, slots;       /* vertices, CVert slots they occupy */
    u16 *ibase;
    uint32_t nidx;
    uint64_t rows[2];             /* GPU transform: matrix rows used (0..65) */
    /* to append vertices without redoing the setup */
    DrawSetup ds;
    float scale[3][2];
    RtMap m;
    int mode[3];
    int cgen[3];                  /* mode 3: the color channel the coordinate is */
    uint32_t gen[3];
    int chan, crgb, vrgb, va, lit;
    u8 mcol[4];
    int reason;                   /* CPU batch: s_tl_count slot of its fallback */
    TLSpec sp;                    /* the direct path (gfx_draw_direct) */
    int masked;                   /* that, but for a fourth texture: models only */
    uint32_t rgen;                /* g_gx_xfmem_gen its default matrix rows were uploaded at */
    int rgood;
} Batch;

static Batch s_batch;
static int s_fallback = 3;      /* reason of the last CPU fallback */
/* Which texgen types sent a draw to the CPU, bit (type): 1 emboss, 2 and 3
 * colour (channel type - 2). s_tl_count[2] counts those draws but not which
 * kind, and they cost different amounts to put in the shader -- see gx_texgen
 * in gx_vertex.c for what each one actually computes. Reported so the choice
 * is made on a real run rather than guessed. */
static uint32_t s_tl_gentype;

/* What a register changed by `diff` means for the setup in s_batch: 0 nothing.
 * One that means nothing now, a stage or texture not in use, comes into use
 * only through another that has everything looked up again. */
static uint32_t reg_group(uint32_t r, uint32_t diff)
{
    const Batch *b = &s_batch;
    uint32_t gen = g_gx.bp[BP_GENMODE], nstages = BITS(gen, 10, 4) + 1, ind = BITS(gen, 16, 3) ? G_TEX : 0;
    if (r >= GXR_TEV)
        return s_used >> (r - GXR_TEV) & 1 ? G_TEV : 0;
    if (r >= GXR_MTX) {
        s_batch.rgood = 0;                 /* each vertex names its matrices */
        return 0;
    }
    if (r >= GXR_XF) {
        uint32_t x = r - GXR_XF, c = x & 7;
        if (x == XF_NUM_COLORS)
            return G_COLOR;
        if (x >= XF_AMBIENT0 && x < XF_ALPHA0_CNTRL + 2)
            return (int)(x & 1) == b->ds.chan ? G_COLOR : 0;
        if (x == XF_DUALTEX || x == XF_NUM_TEXGENS)
            return G_GEN;
        if (x >= XF_VIEWPORT && x < XF_PROJECTION + 7)
            return x < XF_PROJECTION ? G_PROJ | G_SCISSOR : G_PROJ;     /* both go by draw_map() */
        if (x < XF_TEXGEN0)
            return 0;
        if (ind)
            return G_GEN;
        for (int u = 0; u < b->ds.nunits; u++)
            if ((uint32_t)b->ds.unit_coord[u] == c)
                return G_GEN;
        return 0;
    }
    switch (r >> 4) {
    case 0x0:
        if (r)
            return r >= 0x06 ? ind : 0;    /* indirect matrices */
        return (BITS(diff, 10, 4) || BITS(diff, 16, 3) ? G_TEX : ind) | (BITS(diff, 14, 2) ? G_PE : 0);
    case 0x1:
        return ind;
    case 0x2:
        if (r <= BP_SCISSOR_BR)
            return G_SCISSOR | G_PROJ;
        if (r < BP_TREF(0))
            return r >= 0x25 ? ind : 0;
        r = (r - BP_TREF(0)) * 2;
        return r + 1 < nstages || (r < nstages && (diff & 0xFFF)) ? G_TEX : 0;
    case 0x4:
        return r <= BP_CMODE1 ? G_PE : 0;
    case 0x5:
        return r == BP_SCISSOR_OFFSET ? G_SCISSOR | G_PROJ : 0;
    case 0x8: case 0x9: case 0xA: case 0xB: {
        int map = (int)((r & 3) | (r >= 0xA0 ? 4 : 0));
        static const uint8_t matters[8] = {1, 0, 1, 0, 0, 1, 1, 0};     /* mode, size, address, palette */
        if (!matters[r >> 2 & 7])
            return 0;
        if (ind || map == b->ds.mask_map)
            return G_TEX;
        for (int u = 0; u < b->ds.nunits; u++)
            if (b->ds.unit_map[u] == map)
                return G_UNIT0 << u;
        return 0;
    }
    case 0xC: case 0xD:                    /* a stage can be the mask of tl_write_verts */
        return (r - BP_TEV_COLOR(0)) / 2 >= nstages ? 0 : b->ds.nunits >= 3 ? G_TEX : G_TEV;
    case 0xF:
        if (r == BP_ALPHACOMPARE)
            return G_PE;
        return r >= BP_KSEL(0) && r <= BP_KSEL(7) ? G_TEV : 0;
    }
    return 0;
}

static uint32_t s_seen_gen = ~0u, s_seen_xgen = ~0u, s_seen_tex;      /* counters at the last look */
/* the post matrices the shader has: XF memory row, -1 none */
static struct { int row; uint32_t gen[3]; float val[12]; } s_post[3];

/* A batch transformed on the CPU does not depend on XF memory: its matrices
 * are in the vertices already. Nor does one of the GPU's, but for the post
 * matrices: a row it uses is sent when a vertex names it. */
static void state_look(void)
{
    static uint32_t regs[GXR_COUNT];       /* as of the last look */
    if (s_seen_gen == g_gx_state_gen && s_seen_xgen == g_gx_xfmem_gen) {
        s_look[0]++;
        return;
    }
    uint32_t before = s_todo;
    for (uint32_t w = 0; w < sizeof g_gx_dirty / 4; w++) {
        for (uint32_t m = g_gx_dirty[w]; m; m &= m - 1) {
            uint32_t r = w * 32 + (uint32_t)__builtin_ctz(m), v = gx_reg(r), diff = v ^ regs[r];
            regs[r] = v;
            if (diff && s_todo != G_ALL)
                s_todo |= reg_group(r, diff);
        }
        g_gx_dirty[w] = 0;
    }
    if (s_seen_tex != gx_texture_gen()) {  /* palettes loaded */
        s_seen_tex = gx_texture_gen();
        s_todo |= G_TEX;
    }
    if (s_seen_xgen != g_gx_xfmem_gen && !(s_todo & (G_TEX | G_GEN | G_POST)))
        for (int u = 0; u < 3; u++) {
            uint32_t r = (uint32_t)s_post[u].row;
            if (s_post[u].row < 0 || !memcmp(&g_gx.xf_row_gen[r], s_post[u].gen, sizeof s_post[u].gen))
                continue;
            memcpy(s_post[u].gen, &g_gx.xf_row_gen[r], sizeof s_post[u].gen);
            if (memcmp(&g_gx.xf_memf[r * 4], s_post[u].val, sizeof s_post[u].val))
                s_todo |= G_POST;
        }
    s_seen_gen = g_gx_state_gen;
    s_seen_xgen = g_gx_xfmem_gen;
    s_look[s_todo == before ? 1 : 2]++;
}

static void tl_colors(Batch *b);
static void tl_spec(Batch *b);

/* The open batch can go on with the current state. */
static int batch_matches(int tl)
{
    Batch *b = &s_batch;
    if (!b->open || b->tl != tl)
        return 0;
    state_look();
    if (s_todo & ~(uint32_t)G_COLOR)
        return 0;
    if (s_todo && tl) {
        tl_colors(b);
        tl_spec(b);
        s_todo = 0;
    }
    return 1;
}

/* nidx indices from idx on, of the vertices at `v`; `again`: those of the draw before */
static void tl_draw(const uint8_t *v, uint32_t stride, uint32_t nattr, const u16 *idx, uint32_t nidx, int again)
{
    uint32_t order = 0x543210u & ((1u << nattr * 4) - 1);
    if (s_fresh) {
        C3D_BufInfo *bi = C3D_GetBufInfo();
        BufInfo_Init(bi);
        BufInfo_Add(bi, v, stride, (int)nattr, order);
    }
    C3Di_UpdateContext();
    if (s_bools != s_bools_sent) {
        u32 *p = cmd_words(2);
        p[0] = 0x7FFF0000u | s_bools;
        p[1] = 0x000F02B0;
        s_bools_sent = s_bools;
    }
    if (s_fresh) {
        C3D_DrawElements(GPU_TRIANGLES, (int)nidx, C3D_UNSIGNED_SHORT, idx);
        s_fresh = 0;
        return;
    }
    if (!again) {
        u32 *p = cmd_words(4);
        p[0] = (u32)v + s_phys;
        p[1] = 0x802F0203;
        p[2] = order;
        p[3] = stride << 16 | nattr << 28;
    }
    static const u32 draw[30] = {
        0x300, 0x0002025E, 1, 0x000F025F, 0, 0x000F0227, 0, 0x000F0228, 0, 0x000F022A,
        0x100, 0x00020229, 0x100, 0x00020253, 0, 0x00010245, 1, 0x000F022F, 1, 0x00010245,
        0, 0x00020229, 0, 0x00020253, 1, 0x000F0231, 0, 0x0008025E, 0, 0x0008025E};
    u32 *p = cmd_words(30);
    memcpy(p, draw, sizeof draw);
    p[4] = ((u32)idx + s_phys) | 1u << 31;     /* 16 bits each */
    p[6] = nidx;
}

static void batch_flush(void)
{
    if (!s_batch.open)
        return;
    g_gfx_stage = 5;
    s_batch.open = 0;
    use_program(s_batch.tl);
    if (s_batch.tl) {
        tl_draw(s_batch.vbase, sizeof(TLVert), 6, s_batch.ibase, s_batch.nidx, 0);
    } else {
        C3D_BufInfo *bi = C3D_GetBufInfo();
        BufInfo_Init(bi);
        BufInfo_Add(bi, s_batch.vbase, sizeof(CVert), 5, 0x43210);
        C3D_DrawElements(GPU_TRIANGLES, (int)s_batch.nidx, C3D_UNSIGNED_SHORT, s_batch.ibase);
    }
    s_clean.x1 = 0;
    s_tl_count[6]++;
}

static void batch_open(int tl, uint8_t *vbase, uint32_t nverts, uint32_t slots, u16 *ibase, uint32_t nidx)
{
    state_look();
    s_todo = 0;
    s_batch.open = 1;
    s_batch.tl = tl;
    s_batch.vbase = vbase;
    s_batch.nverts = nverts;
    s_batch.slots = slots;
    s_batch.ibase = ibase;
    s_batch.nidx = nidx;
    s_batch.reason = s_fallback;
    s_fallback = 3;
    if (!tl)
        s_batch.sp.on = 0;
    s_batch.rgood = 0;
}

/* the batch's vertices and indices end where the next ones would go */
static int batch_contiguous(void)
{
    return s_batch.vbase + s_batch.slots * sizeof(CVert) == (uint8_t *)&s_vbuf[s_vpos] &&
           s_batch.ibase + s_batch.nidx == &s_ibuf[s_ipos];
}

static void batch_indices(u16 *ind, const uint32_t *idx, uint32_t nidx, uint32_t base)
{
    for (uint32_t i = 0; i < nidx; i++)
        ind[i] = (u16)(idx[i] + base);
}

void gfx_draw_indexed(const GXVertex *v, uint32_t nverts, const uint32_t *idx, uint32_t nidx)
{
    if (!nidx || nverts > 0xFFFF)
        return;
    begin_frame();
    g_gfx_stage = 7;              /* CPU transform draw */
    if (batch_matches(0) && s_batch.nverts + nverts <= 0xFFFF) {
        ensure_space(nverts, nidx);
        if (s_batch.open && batch_contiguous() && s_vpos + nverts <= s_vend && s_ipos + nidx <= s_iend) {
            CVert *out = &s_vbuf[s_vpos];
            for (uint32_t i = 0; i < nverts; i++)
                to_rt(&v[i], &s_batch.ds, s_batch.scale, &s_batch.m, &out[i]);
            batch_indices(&s_ibuf[s_ipos], idx, nidx, s_batch.nverts);
            s_vpos += nverts;
            s_ipos += nidx;
            s_batch.nverts += nverts;
            s_batch.slots += nverts;
            s_batch.nidx += nidx;
            return;
        }
    }
    batch_flush();
    ensure_space(nverts, nidx);
    if (s_vpos + nverts > s_vend || s_ipos + nidx > s_iend)
        return;
    CVert *out = &s_vbuf[s_vpos];
    u16 *ind = &s_ibuf[s_ipos];
    s_vpos += nverts;
    s_ipos += nidx;
    Batch *b = &s_batch;
    setup_textures(&b->ds, b->scale);
    rt_map(&b->m);
    for (uint32_t i = 0; i < nverts; i++)
        to_rt(&v[i], &b->ds, b->scale, &b->m, &out[i]);
    batch_indices(ind, idx, nidx, 0);
    apply_program(cached_program(&b->ds));
    apply_fragment_ops();
    set_scissor();
    batch_open(0, (uint8_t *)out, nverts, nverts, ind, nidx);
}

/* ------------------------------------------------------- GPU transform */

static void unpack_color(uint32_t c, float *out)
{
    out[0] = (c >> 24) / 255.0f;
    out[1] = ((c >> 16) & 255) / 255.0f;
    out[2] = ((c >> 8) & 255) / 255.0f;
    out[3] = (c & 255) / 255.0f;
}

static u8 to_u8(float f) { return (u8)(f <= 0 ? 0 : f >= 1 ? 255 : f * 255.0f + 0.5f); }

/* eye space -> render target clip space: the GX projection, then the
 * viewport mapping to_rt applies (rt_map) */
static void tl_projection(void)
{
    RtMap m;
    rt_map(&m);
    float P[6];
    for (int i = 0; i < 6; i++)
        P[i] = gx_xf_float(g_gx.xf_regs[XF_PROJECTION + i]);
    float r[4][4] = {{0}};
    if (g_gx.xf_regs[XF_PROJECTION + 6] == 0) {      /* perspective: w = -z */
        r[1][0] = P[0] * m.ax; r[1][2] = P[1] * m.ax - m.bx;
        r[0][1] = P[2] * m.ay; r[0][2] = P[3] * m.ay - m.by;
        r[2][2] = P[4] * m.az - m.bz; r[2][3] = P[5] * m.az;
        r[3][2] = -1.0f;
    } else {
        r[1][0] = P[0] * m.ax; r[1][3] = P[1] * m.ax + m.bx;
        r[0][1] = P[2] * m.ay; r[0][3] = P[3] * m.ay + m.by;
        r[2][2] = P[4] * m.az; r[2][3] = P[5] * m.az + m.bz;
        r[3][3] = 1.0f;
    }
    unifs(s_tl.proj, r[0], 4);
}

/* matrix memory rows a position matrix index covers */
/* Submit-path bisection. The per-primitive cost of the GPU transform path is
 * what the frame time is made of (12,000+ primitives a frame, averaging 7.5
 * vertices), so each of these drops one piece of it to price that piece. They
 * render the frame wrongly on purpose; see gx_vertex.c for the rest of the set
 * and for how the files are read. */
static int exp_skip(int which)
{
    static signed char v[5] = {-1, -1, -1, -1, -1};
    static const char *const names[5] = {"gx_skip_rows", "gx_skip_write", "gx_skip_lights",
                                         "gx_no_cpulight", "gx_skip_texgen"};
    if (v[which] < 0)
        v[which] = (signed char)rt_debug_flag(names[which]);
    return v[which];
}
#define EXP_ROWS   exp_skip(0)      /* matrix row scan, conflict test, upload */
#define EXP_WRITE  exp_skip(1)      /* building the GPU vertices */
#define EXP_LIGHTS exp_skip(2)      /* per-draw CPU lighting setup */
/* gx_prep_lights is the per-draw setup; gx_light_color is the per-VERTEX part,
 * which EXP_LIGHTS never covered. These two price the two halves of
 * tl_write_verts separately: the lit colour of every vertex, and the texgen
 * source block. */
#define EXP_CPULIGHT exp_skip(3)
#define EXP_TEXGEN   exp_skip(4)

static void rows_add(uint64_t *m, uint32_t base)
{
    for (uint32_t r = base; r < base + 3 && r < 66; r++)
        m[r >> 6] |= 1ull << (r & 63);
}

/* Called for every matrix row of every primitive, twice -- once to test the
 * open batch for a conflict and once to upload. It used to memcmp the row
 * against XF memory, which measured at 26 ms a frame in the heaviest scene
 * (42% of all renderer time) at 12,300 primitives; xf_write now counts changes
 * per row, so the same question is one compare and touches no matrix data. */
static int row_stale(uint32_t r)
{
    return !s_tl.valid[r] || s_tl.gen[r] != g_gx.xf_row_gen[r];
}

/* rows in both masks whose uploaded value no longer matches XF memory */
static int rows_conflict(const uint64_t *a, const uint64_t *b)
{
    for (int w = 0; w < 2; w++)
        for (uint64_t m = a[w] & b[w]; m; m &= m - 1)
            if (row_stale((uint32_t)(w * 64 + __builtin_ctzll(m))))
                return 1;
    return 0;
}

static void rows_upload(const uint64_t *mask)
{
    for (int w = 0; w < 2; w++)
        for (uint64_t m = mask[w]; m; ) {
            uint32_t r = (uint32_t)(w * 64 + __builtin_ctzll(m)), n = 0;
            for (; r + n < 66 && (m >> ((r + n) & 63) & 1) && row_stale(r + n); n++) {
                s_tl.gen[r + n] = g_gx.xf_row_gen[r + n];
                s_tl.valid[r + n] = 1;
                m &= ~(1ull << ((r + n) & 63));
                if (((r + n) & 63) == 63) {
                    n++;
                    break;
                }
            }
            if (n)
                unifs(s_tl.mtx + (int)r, &g_gx.xf_memf[r * 4], n);
            else
                m &= m - 1;
        }
}

/* Set by gfx_draw_raw for the draw it is working on; rows_of() below is only
 * ever reached from there, by either of its two paths. */
static int s_mtx_per_vertex;

static void rows_of(const GXRawVertex *v, uint32_t n, uint64_t *m)
{
    const Batch *b = &s_batch;
    uint32_t last = ~0u, tlast[3] = {~0u, ~0u, ~0u};
    m[0] = m[1] = 0;
    /* Without a per-vertex matrix index every vertex carries what the CP
     * registers held, so scanning past the first finds nothing new. The scan
     * was running over every vertex of the frame -- 92,000 in the heaviest
     * scene -- to rediscover the same one or two rows each time. */
    if (!s_mtx_per_vertex && n > 1)
        n = 1;
    for (uint32_t i = 0; i < n; i++) {
        if (v[i].pnmtx != last) {
            last = v[i].pnmtx;
            rows_add(m, last);
        }
        for (int u = 0; u < 3; u++) {
            if (b->mode[u] != 1)
                continue;
            uint32_t t = v[i].texmtx[b->ds.unit_coord[u]];
            if (t != tlast[u]) {
                tlast[u] = t;
                rows_add(m, t);
            }
        }
    }
}

/* GPU transform vertices: position, unlit color, matrix row, texgen sources */
static uint32_t mask_alpha(const GXTexture *mask, uint32_t mode, const float t[3])
{
    float q = t[2] != 0 ? t[2] : 1.0f;
    int x = wrap_texel((int)floorf(t[0] / q * mask->width), mask->width, (int)BITS(mode, 0, 2));
    int y = wrap_texel((int)floorf(t[1] / q * mask->height), mask->height, (int)BITS(mode, 2, 2));
    return mask->rgba[y * mask->width + x] >> 24;
}

static void tl_write_verts(TLVert *out, const GXRawVertex *v, uint32_t nverts)
{
    const Batch *b = &s_batch;
    /* Every unit is written, including those no TEV stage samples. Skipping
     * them saves 16 bytes a vertex each but measured 8.35 fps against 8.42 --
     * nothing -- and left the slot holding the previous primitive's value,
     * so it is not worth the risk. */
    int nu = EXP_TEXGEN ? 0 : 3;
    uint32_t rowof[3];
    for (int u = 0; u < nu; u++)
        rowof[u] = BITS(b->gen[u], 7, 5);
    s_tl_verts[0] += nverts;
    if (b->mode[0] == 2 || b->mode[1] == 2 || b->mode[2] == 2)
        s_tl_verts[1] += nverts;
    const GXTexture *mask = b->ds.mask_map >= 0 ? gx_get_texture(b->ds.mask_map) : NULL;
    uint32_t mmode = mask ? g_gx.bp[BP_TX_MODE0(b->ds.mask_map)] : 0;
    for (uint32_t i = 0; i < nverts; i++) {
        const GXRawVertex *in = &v[i];
        TLVert *o = &out[i];
        memcpy(o->pos, in->pos, sizeof o->pos);
        if (!b->crgb) {
            o->col[0] = o->col[1] = o->col[2] = o->col[3] = 0;
        } else if (b->lit && !EXP_CPULIGHT) {
            float c[4];
            gx_light_color(in, b->chan, c);
            for (int k = 0; k < 4; k++)
                o->col[k] = to_u8(c[k]);
        } else {
            const u8 *vc = in->col8[b->chan];
            if (b->vrgb) { o->col[0] = vc[0]; o->col[1] = vc[1]; o->col[2] = vc[2]; }
            else { o->col[0] = b->mcol[0]; o->col[1] = b->mcol[1]; o->col[2] = b->mcol[2]; }
            o->col[3] = b->va ? vc[3] : b->mcol[3];
        }
        if (mask) {
            float t[3];
            gx_texgen(in, b->ds.mask_coord, t);
            o->col[3] = (u8)(o->col[3] * mask_alpha(mask, mmode, t) / 255);
        }
        o->mtx[0] = (u8)in->pnmtx;
        for (int u = 0; u < nu; u++) {
            float *s = o->src[u];
            o->mtx[1 + u] = b->mode[u] == 1 ? (u8)in->texmtx[b->ds.unit_coord[u]] : (u8)TL_IDENTITY;
            if (b->mode[u] == 1) {
                uint32_t g = b->gen[u], row = rowof[u];
                s[2] = 1.0f;
                switch (row) {
                case 0: memcpy(s, in->pos, 12); break;
                case 1: memcpy(s, in->nrm[0], 12); break;
                case 2: memcpy(s, in->col[0], 12); break;
                case 3: memcpy(s, in->nrm[1], 12); break;
                case 4: memcpy(s, in->nrm[2], 12); break;
                default:
                    if (row >= 5 && row <= 12) { s[0] = in->tex[row - 5][0]; s[1] = in->tex[row - 5][1]; }
                    else s[0] = s[1] = 0;
                }
                if (!BITS(g, 2, 1))
                    s[2] = 1.0f;
            } else if (b->mode[u] == 2) {
                float tc[3];               /* the shader has the matrix (tl_uniforms) */
                gx_texgen(in, b->ds.ind[u].icoord, tc);
                ind_vec(&b->ds.ind[u], tc, s);
            } else if (b->mode[u] == 3) {
                /* a color texgen's coordinate is the channel's rgb, with no
                 * texture matrix, projection or post matrix (gx_vertex.c) */
                float c[4];
                gx_chan_color(in, b->cgen[u], c);
                s[0] = c[0];
                s[1] = c[1];
                s[2] = 1.0f;
            } else {
                s[0] = s[1] = 0;
                s[2] = 1.0f;
            }
        }
    }
}

/* Something small with matrices of its own, in a batch that needs the rows it
 * has now: particles, each a square with its matrix. A draw for each of them
 * costs far more than moving their few vertices here, so they join the batch
 * already moved, and name the identity. */
#define APART_VERTS 24
static uint32_t s_apart;                  /* primitives */

static int rows_here(uint32_t r)
{
    for (uint32_t i = r; i < r + 3 && i < 66; i++)
        if (!(s_batch.rows[i >> 6] >> (i & 63) & 1) || row_stale(i))
            return 0;
    return 1;
}

static void tl_apart(TLVert *o, uint32_t n)
{
    uint32_t last[4] = {~0u, ~0u, ~0u, ~0u};
    int here[4] = {0};
    s_apart++;
    for (; n--; o++)
        for (int k = 0; k < 4; k++) {
            uint32_t r = o->mtx[k];
            if (r != last[k]) {
                last[k] = r;
                here[k] = rows_here(r);
            }
            if (here[k])
                continue;
            const float *m = &g_gx.xf_memf[r * 4];
            float *p = k ? o->src[k - 1] : o->pos, x = p[0], y = p[1], z = p[2];
            p[0] = m[0] * x + m[1] * y + m[2] * z + m[3];
            p[1] = m[4] * x + m[5] * y + m[6] * z + m[7];
            p[2] = m[8] * x + m[9] * y + m[10] * z + m[11];
            o->mtx[k] = TL_IDENTITY;
        }
}

static uint32_t tl_slots(uint32_t nverts)
{
    return (uint32_t)((nverts * sizeof(TLVert) + sizeof(CVert) - 1) / sizeof(CVert));
}

/* appends to the open GPU transform batch (same state); 0: start a new one */
static int tl_append(const GXRawVertex *v, uint32_t nverts, const uint32_t *idx, uint32_t nidx)
{
    if (s_batch.nverts + nverts > 0xFFFF)
        return 0;
    uint64_t rows[2];
    int apart = 0;
    if (EXP_ROWS) {
        rows[0] = rows[1] = 0;
    } else {
        rows_of(v, nverts, rows);
        if (rows_conflict(rows, s_batch.rows)) {
            if (nverts > APART_VERTS)
                return 0;
            apart = 1;
            rows[0] = rows[1] = 0;
        }
    }
    uint32_t slots = tl_slots(s_batch.nverts + nverts) - s_batch.slots;
    ensure_space(slots, nidx);
    if (!s_batch.open || !batch_contiguous() || s_vpos + slots > s_vend || s_ipos + nidx > s_iend)
        return 0;
    if (!EXP_WRITE)
        tl_write_verts((TLVert *)s_batch.vbase + s_batch.nverts, v, nverts);
    if (apart)
        tl_apart((TLVert *)s_batch.vbase + s_batch.nverts, nverts);
    if (!EXP_ROWS)
        rows_upload(rows);
    batch_indices(&s_ibuf[s_ipos], idx, nidx, s_batch.nverts);
    s_vpos += slots;
    s_ipos += nidx;
    s_batch.slots += slots;
    s_batch.nverts += nverts;
    s_batch.nidx += nidx;
    s_batch.rows[0] |= rows[0];
    s_batch.rows[1] |= rows[1];
    return 1;
}

/* the "cpu_tl" switch keeps the transform on the CPU: then gfx_draw_raw never
 * takes a draw, so the CPU transform is the only consumer of a loaded vertex */
int gfx_cpu_tl(void)
{
    static int cpu_tl = -1;
    if (cpu_tl < 0) {
        cpu_tl = rt_debug_flag("cpu_tl");
        rt_log("gfx: vertex transform on the %s", cpu_tl ? "CPU (cpu_tl)" : "GPU");
    }
    return cpu_tl;
}

/* "no_gpu_color_texgen" sends color texgens back to the CPU transform, to tell
 * a rendering bug from this path without a rebuild */
static int gpu_color_texgen(void)
{
    static int v = -1;
    if (v < 0)
        v = !rt_debug_flag("no_gpu_color_texgen");
    return v;
}

/* The light textures are themselves one quad each, whose colour ramps are
 * looked up through a normal map. Doing that at the four corners only leaves
 * a flat, dark light, and everything lit by it dark: such a quad is cut into
 * a grid. The lights turn all the time, but that is only the matrix the looked
 * up values go through, and the shader does that: the vertices are the same
 * for all of them, and stay where the GPU reads them. (Looking up 1,500 of
 * them a picture anew was 45% of the graphics thread's time in 4-1.) */
#define GRID 16
#define GRID_VERTS ((GRID + 1) * (GRID + 1))
#define GRID_IDX (GRID * GRID * 6)
#define GRID_CACHE 24
typedef struct { uint32_t hash, hash2, use; TLVert *v; } GridSlot;
static GridSlot s_grid[GRID_CACHE];
static uint32_t s_grid_idx[GRID_IDX], s_grid_hits, s_grid_built;
static u16 *s_grid_ibuf;                   /* the same for the GPU */

/* its corners in the order p r s q; 0: not such a quad */
static int grid_corners(const GXRawVertex *c[4], const GXRawVertex *v, const uint32_t *idx)
{
    /* corners p r s q: p and q are the ones the two triangles do not share */
    int p = -1, q = -1;
    for (int i = 0; i < 3; i++) {
        if (idx[i] != idx[3] && idx[i] != idx[4] && idx[i] != idx[5]) p = p < 0 ? i : 9;
        if (idx[3 + i] != idx[0] && idx[3 + i] != idx[1] && idx[3 + i] != idx[2]) q = q < 0 ? i : 9;
    }
    if (p < 0 || p > 2 || q < 0 || q > 2)
        return 0;
    c[0] = &v[idx[p]];
    c[1] = &v[idx[(p + 1) % 3]];
    c[2] = &v[idx[(p + 2) % 3]];
    c[3] = &v[idx[3 + q]];
    if (!s_grid_idx[1])
        for (int y = 0, n = 0; y < GRID; y++)
            for (int x = 0; x < GRID; x++) {
                uint32_t a = (uint32_t)(y * (GRID + 1) + x), b = a + 1, d = a + GRID + 1;
                uint32_t t[6] = {a, b, d, b, d + 1, d};
                for (int k = 0; k < 6; k++)
                    s_grid_idx[n++] = t[k];
            }
    return 1;
}

static void grid_verts(GXRawVertex *g, const GXRawVertex *const c[4])
{
    for (int y = 0; y <= GRID; y++)
        for (int x = 0; x <= GRID; x++) {
            GXRawVertex *o = &g[y * (GRID + 1) + x];
            float fx = (float)x / GRID, fy = (float)y / GRID;
            float w[4] = {(1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy};
            *o = *c[0];
#define MIX(f, n) for (int k = 0; k < (n); k++) \
                ((float *)o->f)[k] = ((const float *)c[0]->f)[k] * w[0] + ((const float *)c[1]->f)[k] * w[1] + \
                                     ((const float *)c[2]->f)[k] * w[2] + ((const float *)c[3]->f)[k] * w[3]
            MIX(pos, 3); MIX(nrm, 9); MIX(col, 8); MIX(tex, 16);
#undef MIX
            for (int k = 0; k < 8; k++)
                ((uint8_t *)o->col8)[k] = to_u8(((float *)o->col)[k]);
        }
}

static uint32_t hash_words(uint32_t h, const void *p, size_t bytes)
{
    /* memcpy: read as words where they lie, the compiler took floats just
     * stored in a local array for unused, and the hash was of the stack */
    for (size_t i = 0; i < bytes / 4; i++) {
        uint32_t w;
        memcpy(&w, (const uint8_t *)p + i * 4, 4);
        h = (h ^ w) * 16777619u;
    }
    return h;
}

/* the open setup's grid vertices, kept or made; NULL: write them directly */
static const TLVert *grid_cached(const GXRawVertex *v, const GXRawVertex *const c[4], GXRawVertex *grid)
{
    const Batch *b = &s_batch;
    if (b->lit)
        return NULL;
    uint32_t h[2] = {2166136261u, 0x9E3779B9u};
    for (int k = 0; k < 2; k++) {
        h[k] = hash_words(h[k], v, 4 * sizeof *v);
        h[k] = hash_words(h[k], b->mode, sizeof b->mode);
        h[k] = hash_words(h[k], b->gen, sizeof b->gen);
        h[k] = hash_words(h[k], b->mcol, sizeof b->mcol);
        h[k] = (h[k] ^ (uint32_t)(b->crgb | b->vrgb << 1 | b->va << 2 | b->chan << 3)) * 16777619u;
        for (int u = 0; u < b->ds.nunits; u++) {
            const IndUnit *iu = &b->ds.ind[u];
            if (b->mode[u] != 2)
                continue;
            if (iu->tiled)
                return NULL;               /* rendered: its pixels may change */
            const int id[] = {(int)iu->key, iu->icoord, iu->ss_s, iu->ss_t, iu->bias, iu->gw, iu->gh, iu->ws, iu->wt, iu->dw, iu->dh};
            h[k] = hash_words(h[k], id, sizeof id);
            for (int i = 0; i < 4; i++) {
                float tc[3];
                gx_texgen(&v[i], iu->icoord, tc);
                h[k] = hash_words(h[k], tc, sizeof tc);
            }
        }
    }
    GridSlot *old = &s_grid[0];
    for (int i = 0; i < GRID_CACHE; i++) {
        GridSlot *g = &s_grid[i];
        if (g->v && g->hash == h[0] && g->hash2 == h[1]) {
            g->use = s_frame;
            s_grid_hits++;
            return g->v;
        }
        if (!g->v || (old->v && g->use < old->use))
            old = g;
    }
    if (!s_grid_ibuf) {
        if (!(s_grid_ibuf = linearAlloc(GRID_IDX * sizeof *s_grid_ibuf)))
            return NULL;
        batch_indices(s_grid_ibuf, s_grid_idx, GRID_IDX, 0);
    }
    if (old->v && old->use + 3 > s_frame)
        return NULL;                       /* the GPU may not have drawn it yet */
    if (!old->v && !(old->v = linearAlloc(GRID_VERTS * sizeof(TLVert))))
        return NULL;
    old->hash = h[0];
    old->hash2 = h[1];
    old->use = s_frame;
    s_grid_built++;
    grid_verts(grid, c);
    tl_write_verts(old->v, grid, GRID_VERTS);
    return old->v;
}

/* can what continues this batch take the direct path? */
static void tl_spec(Batch *b)
{
    static int allowed = -1;
    if (allowed < 0)
        allowed = !rt_debug_flag("no_direct_verts") &&
                  !(EXP_ROWS || EXP_WRITE || EXP_LIGHTS || EXP_CPULIGHT || EXP_TEXGEN);
    TLSpec *sp = &b->sp;
    sp->on = 0;
    b->masked = 0;
    if (!allowed)
        return;
    for (int u = 0; u < 3; u++) {
        sp->row[u] = 0xFF;
        sp->z[u] = 0;
        sp->coord[u] = 0;
        if (b->mode[u] > 1)
            return;
        if (b->mode[u] == 1) {
            uint32_t row = BITS(b->gen[u], 7, 5);
            sp->row[u] = (uint8_t)row;
            sp->z[u] = row < 5 && BITS(b->gen[u], 2, 1);
            sp->coord[u] = (uint8_t)b->ds.unit_coord[u];
        }
    }
    sp->on = gx_tl_color(b->chan, sp);
    if (b->ds.mask_map >= 0) {             /* only a model keeps what the mask makes of its vertices */
        b->masked = sp->on;
        sp->on = 0;
    }
}

/* colors: material register or vertex color (unlit) */
static void tl_colors(Batch *b)
{
    int chan = b->ds.chan;
    uint32_t nchan = g_gx.xf_regs[XF_NUM_COLORS] & 3;
    uint32_t ccr = g_gx.xf_regs[XF_COLOR0_CNTRL + chan], cca = g_gx.xf_regs[XF_ALPHA0_CNTRL + chan];
    float mat[4];
    unpack_color(g_gx.xf_regs[XF_MATERIAL0 + chan], mat);
    b->lit = (uint32_t)chan < nchan && ((ccr | cca) & 2);
    b->chan = chan;
    b->crgb = (uint32_t)chan < nchan;
    b->vrgb = ccr & 1;
    b->va = cca & 1;
    for (int k = 0; k < 4; k++)
        b->mcol[k] = to_u8(mat[k]);
}

/* where each unit's coordinate comes from; 0: left to the CPU */
static int tl_texgens(Batch *b)
{
    uint32_t ngen = g_gx.xf_regs[XF_NUM_TEXGENS] & 15;
    /* per unit: 0 constant (0, 0), 1 texgen on the GPU, 2 coordinate from the CPU
     * (indirect), 3 color texgen -- the coordinate is a color channel, so the
     * CPU supplies it and the shader passes it through the identity matrix,
     * leaving the position transform on the GPU */
    for (int u = 0; u < 3; u++) {
        b->mode[u] = 0;
        b->cgen[u] = 0;
        b->gen[u] = 0;
    }
    for (int u = 0; u < b->ds.nunits; u++) {
        int c = b->ds.unit_coord[u];
        if (b->ds.ind[u].on) {
            uint32_t ic = b->ds.ind[u].icoord;
            uint32_t ty = BITS(g_gx.xf_regs[XF_TEXGEN0 + ic], 4, 3);
            if (ty) {
                s_tl_gentype |= 1u << ty;
                s_tl_count[s_fallback = 2]++;
                return 0;
            }
            /* gx_texgen() below reads this texgen's raw source, and load_vertex
             * only fills the sources of texgens under ngen (s_xp.src_tex in
             * gx_vertex.c). Above ngen the slot it would read is never written,
             * so leave the draw to the CPU path, which masks on its own. */
            if (ic >= (ngen > 8 ? 8 : ngen)) {
                s_tl_count[s_fallback = 3]++;
                return 0;
            }
            b->mode[u] = 2;
        } else if ((uint32_t)c < ngen) {
            b->gen[u] = g_gx.xf_regs[XF_TEXGEN0 + c];
            uint32_t ty = BITS(b->gen[u], 4, 3);
            if (ty == 2 || ty == 3) {               /* color texgen */
                if (gpu_color_texgen()) {
                    b->cgen[u] = (int)ty - 2;
                    b->mode[u] = 3;
                    continue;
                }
                s_tl_gentype |= 1u << ty;
                s_tl_count[s_fallback = 2]++;
                return 0;
            }
            if (ty) {                               /* emboss texgen */
                s_tl_gentype |= 1u << ty;
                s_tl_count[s_fallback = 2]++;
                return 0;
            }
            b->mode[u] = 1;
        }
    }
    return 1;
}

/* Brings the batch's setup up to the registers. 0: left to the CPU. */
static int tl_prepare(Batch *b)
{
    state_look();
    uint32_t g = s_todo;
    if (g & G_TEX) {
        setup_textures(&b->ds, b->scale);
    } else if (g & 7) {
        for (int u = 0; u < b->ds.nunits; u++)
            if ((g >> u & 1) && bind_unit(&b->ds, u, b->scale[u]))
                g |= G_TEV;
    }
    if ((g & (G_TEX | G_GEN)) && !tl_texgens(b)) {
        s_todo = G_ALL;
        return 0;
    }
    if (g & (G_TEX | G_GEN | G_COLOR)) {
        tl_colors(b);
        tl_spec(b);
    }
    s_todo = 0;
    s_gpu |= g;
    return 1;
}

static void tl_uniforms(const Batch *b, uint32_t g)
{
    int dual = g_gx.xf_regs[XF_DUALTEX] & 1;
    for (int u = 0; u < 3; u++) {
        int proj = 0, dl = 0, nrm = 0;
        if (!(g & (G_TEX | G_GEN | G_POST | (uint32_t)G_UNIT0 << u)))
            continue;
        s_post[u].row = -1;
        if (b->mode[u] == 1) {
            proj = (int)BITS(b->gen[u], 1, 1);
            if (dual) {
                uint32_t post = g_gx.xf_regs[XF_POSTMTX0 + b->ds.unit_coord[u]];
                dl = 1;
                nrm = (int)BITS(post, 8, 1);
                s_post[u].row = 0x140 + (int)BITS(post, 0, 6);
                memcpy(s_post[u].gen, &g_gx.xf_row_gen[s_post[u].row], sizeof s_post[u].gen);
                memcpy(s_post[u].val, &g_gx.xf_memf[s_post[u].row * 4], sizeof s_post[u].val);
                unifs(s_tl.post + u * 3, s_post[u].val, 3);
            }
        } else if (b->mode[u] == 2) {
            /* the source is what the indirect texture holds (ind_vec); its
             * matrix goes where the post matrix does */
            static const float last[4] = {0, 0, 0, 1};
            float m[2][4];
            ind_matrix(&b->ds.ind[u], m);
            proj = dl = 1;
            unif4(s_tl.post + u * 3, m[0]);
            unif4(s_tl.post + u * 3 + 1, m[1]);
            unif4(s_tl.post + u * 3 + 2, last);
        }
        unif_bool(s_tl.b_proj + u, proj);
        unif_bool(s_tl.b_dual + u, dl);
        unif_bool(s_tl.b_norm + u, nrm);
        int flip = u < b->ds.nunits && b->ds.unit_flip[u];
        float t[4] = {b->scale[u][0], flip ? -b->scale[u][1] : b->scale[u][1], flip ? 1.0f : 0.0f, 0};
        unif4(s_tl.tcs + u, t);
    }
}

/* and gives the GPU what is behind */
static void tl_apply(const Batch *b)
{
    uint32_t g = s_gpu;
    s_gpu = 0;
    if (!g)
        return;
    for (int i = 0; i < 11; i++)
        s_ngroup[i] += g >> i & 1;
    if (g & G_PROJ)
        tl_projection();
    if (g & (7 | G_TEX | G_GEN | G_POST))
        tl_uniforms(b, g);
    if (g & (G_TEX | G_TEV))
        apply_program(cached_program(&b->ds));
    if (g & G_PE)
        apply_fragment_ops();
    if (g & G_SCISSOR)
        set_scissor();
}

static float s_layout[4][4];              /* srcscale and colscale the shader has */

/* what differs between a batch's vertices and a model's */
static void tl_layout(uint32_t use, uint32_t flat, const float *colscale, const float *srcscale)
{
    float s[3][4];
    for (int u = 0; u < 3; u++) {
        unif_bool(s_tl.b_use + u, (use >> u) & 1);
        unif_bool(s_tl.b_flat + u, (flat >> u) & 1);
        s[u][0] = s[u][1] = s[u][2] = srcscale[u];
        s[u][3] = 0;
    }
    if (memcmp(s, s_layout, sizeof s)) {
        memcpy(s_layout, s, sizeof s);
        unifs(s_tl.srcscale, s[0], 3);
    }
    if (memcmp(colscale, s_layout[3], sizeof s_layout[3])) {
        memcpy(s_layout[3], colscale, sizeof s_layout[3]);
        unif4(s_tl.colscale, colscale);
    }
}

/* what the picture before left in the shader is not relied on: the HOME menu
 * may have been there since */
static void tl_begin(void)
{
    static const float identity[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    memset(s_tl.valid, 0, sizeof s_tl.valid);
    s_layout[0][0] = s_layout[3][0] = -1.0f;
    s_bools_sent = ~0u;
    unifs(s_tl.mtx + TL_IDENTITY, identity[0], 3);
}

int gfx_draw_raw(const GXRawVertex *v, uint32_t nverts, const uint32_t *idx, uint32_t nidx,
                 int mtx_per_vertex)
{
    s_mtx_per_vertex = mtx_per_vertex;
    if (gfx_cpu_tl() || !nidx || nverts > 0xFFFF) {
        s_tl_count[4]++;
        return 0;
    }
    begin_frame();
    g_gfx_stage = 6;              /* GPU transform draw */
    {
        /* lit colors are computed on the CPU, with this draw's lights */
        uint32_t nchan = g_gx.xf_regs[XF_NUM_COLORS] & 3;
        int lit = 0;
        for (uint32_t ch = 0; ch < nchan && ch < 2; ch++)
            lit |= (g_gx.xf_regs[XF_COLOR0_CNTRL + ch] | g_gx.xf_regs[XF_ALPHA0_CNTRL + ch]) & 2;
        if (lit) {
            if (!EXP_LIGHTS)
                gx_prep_lights();
            s_tl_count[1]++;
        }
    }
    int quad_ind = nverts == 4 && nidx == 6 && BITS(g_gx.bp[BP_GENMODE], 16, 3);
    if (quad_ind) {
        /* may become a grid: set up afresh */
    } else if (batch_matches(1)) {
        if (tl_append(v, nverts, idx, nidx)) {
            s_tl_count[0]++;
            gfx_prim_counted();
            return 1;
        }
    } else if (batch_matches(0)) {
        s_tl_count[s_batch.reason]++;      /* same state: the same reason sends it to the CPU */
        return 0;
    }
    batch_flush();

    Batch *b = &s_batch;
    if (quad_ind)
        s_todo |= G_TEX;
    if (!tl_prepare(b))
        return 0;
    const GXRawVertex *corners = NULL, *c4[4];
    static GXRawVertex *grid;
    if (quad_ind && (b->mode[0] == 2 || b->mode[1] == 2 || b->mode[2] == 2)) {
        if (!grid)
            grid = malloc(GRID_VERTS * sizeof *grid);
        if (grid && grid_corners(c4, v, idx)) {
            corners = v;
            nverts = GRID_VERTS;
            idx = s_grid_idx;
            nidx = GRID_IDX;
        }
    }

    const TLVert *kept = corners ? grid_cached(corners, c4, grid) : NULL;
    uint32_t slots = tl_slots(nverts);
    ensure_space(kept ? 0 : slots, kept ? 0 : nidx);
    TLVert *out = (TLVert *)&s_vbuf[s_vpos];
    u16 *ind = &s_ibuf[s_ipos];
    if (kept) {
        out = (TLVert *)kept;
        ind = s_grid_ibuf;
    } else {
        if (s_vpos + slots > s_vend || s_ipos + nidx > s_iend)
            return 1;
        s_vpos += slots;
        s_ipos += nidx;
    }

    static const float bytes[4] = {1 / 255.0f, 1 / 255.0f, 1 / 255.0f, 1 / 255.0f};
    tl_apply(b);
    static const float one[3] = {1, 1, 1};
    tl_layout(7, 0, bytes, one);

    if (!kept) {
        if (corners)
            grid_verts(grid, c4);
        tl_write_verts(out, corners ? grid : v, nverts);
        batch_indices(ind, idx, nidx, 0);
    }
    /* a grid's vertices all have the matrices of its first corner */
    if (corners)
        rows_of(c4[0], 1, b->rows);
    else
        rows_of(v, nverts, b->rows);
    rows_upload(b->rows);
    batch_open(1, (uint8_t *)out, nverts, slots, ind, nidx);
    s_tl_count[0]++;
    gfx_prim_counted();
    return 1;
}

/* Most primitives of a frame continue the open batch, and need nothing but
 * their vertices moved from the guest's arrays into the GPU's layout. Going
 * through GXRawVertex for that (188 bytes a vertex, all 8 coordinates, two
 * colors in two formats) cost several times the move itself, and on a console
 * without a second level cache every one of those lines is a trip to memory.
 * 0: not possible here, take the general path. */
int gfx_draw_direct(const struct VtxPlan *pl, const uint8_t *data, uint32_t count, int prim, uint32_t ntri)
{
    Batch *b = &s_batch;
    if (!b->open || !b->sp.on || !s_in_frame || b->nverts + count > 0xFFFF || !batch_matches(1) ||
        !gx_tl_can(pl, &b->sp))
        return 0;
    g_gfx_stage = 6;
    uint64_t rows[2];
    int own = gx_tl_rows(pl, &b->sp, data, count, rows);   /* matrices of its own per vertex */
    int upload = own || !b->rgood || b->rgen != g_gx_xfmem_gen, apart = 0;
    if (upload && rows_conflict(rows, b->rows)) {
        if (count > APART_VERTS)
            return 0;
        apart = 1;
        upload = 0;
    }
    uint32_t slots = tl_slots(b->nverts + count) - b->slots, nidx = ntri * 3;
    ensure_space(slots, nidx);
    if (!b->open || !batch_contiguous() || s_vpos + slots > s_vend || s_ipos + nidx > s_iend)
        return 0;
    gx_tl_write(pl, &b->sp, data, count, (TLVert *)b->vbase + b->nverts);
    if (apart)
        tl_apart((TLVert *)b->vbase + b->nverts, count);
    if (upload) {
        rows_upload(rows);
        b->rows[0] |= rows[0];
        b->rows[1] |= rows[1];
        if (!own) {
            b->rgood = 1;
            b->rgen = g_gx_xfmem_gen;
        }
    }
    u16 *o = &s_ibuf[s_ipos];
    uint32_t n = b->nverts;
    switch (prim) {
    case 0: case 1:
        for (uint32_t q = 0; q + 3 < count; q += 4, n += 4, o += 6) {
            o[0] = (u16)n; o[1] = (u16)(n + 1); o[2] = (u16)(n + 2);
            o[3] = (u16)n; o[4] = (u16)(n + 2); o[5] = (u16)(n + 3);
        }
        break;
    case 2:
        for (uint32_t i = 0; i < nidx; i++)
            o[i] = (u16)(n + i);
        break;
    case 3:
        for (uint32_t i = 0; i < ntri; i++, n++, o += 3) {
            o[0] = (u16)(n + (i & 1)); o[1] = (u16)(n + 1 - (i & 1)); o[2] = (u16)(n + 2);
        }
        break;
    default:
        for (uint32_t i = 1; i <= ntri; i++, o += 3) {
            o[0] = (u16)n; o[1] = (u16)(n + i); o[2] = (u16)(n + i + 1);
        }
    }
    s_vpos += slots;
    s_ipos += nidx;
    b->slots += slots;
    b->nverts += count;
    b->nidx += nidx;
    s_tl_verts[0] += count;
    s_tl_verts[2] += count;
    s_tl_count[0]++;
    gfx_prim_counted();
    return 1;
}


/* ------------------------------------------------------------- models
 * A model's display list holds only primitives, and NSMBW's do not change: on
 * the world map 74,000 of 76,000 vertices a frame are the same ones as in the
 * frame before, read again from the same arrays. So each such list becomes one
 * vertex and index buffer the first time it comes round again, with every
 * vertex in it once, and from then on it is a single draw; matrices, colors
 * from registers and texture matrices are uniforms and may change freely.
 * An animated character is the same with its bones: its list loads up to ten
 * matrices, draws what hangs on them, and loads the next, so it becomes a few
 * draws from one buffer with the loads carried out in between.
 *
 * What it was built from is watched through gx_mem_written(), and its hash
 * compared when something was written near it, or now and then regardless. */
#define MODEL_SETS 128
#define MODEL_WAYS 4
#define MODEL_BUDGET (g_old3ds ? 7u << 19 : 10u << 20)

typedef struct {
    uint32_t first, nidx;                 /* its indices */
    uint32_t nloads;                      /* matrix loads before it */
    uint64_t rows[2];                     /* matrix rows its vertices name */
} ModelPart;

typedef struct {
    uint32_t addr, size, plan, spec, mtx; /* which list, format and arrays, attributes */
    uint8_t *data;                        /* vertices, then indices (linear memory) */
    u16 *idx;
    ModelPart *part;                      /* and these, with the loads' (opcode, operand) */
    uint32_t *load;
    uint32_t nparts, nloads;
    uint32_t bytes, nverts, nprims;
    uint32_t seen;                        /* gx_wr_gen() when last known good */
    uint32_t maskkey;                     /* the fourth texture, taken into the vertices' alpha */
    uint32_t last_use, retry;             /* frames */
    uint32_t changes;
    C3D_AttrInfo attr;
    uint8_t nattr, stride, fcol, fmtx;    /* attributes in the buffer; indices of the fixed ones */
    uint8_t use, flat;                    /* per unit */
    uint8_t own;                          /* the vertices name their matrices */
    float scale[3];                       /* of the units' texgen sources */
    uint32_t nranges;
    struct { uint32_t addr, len; } range[LIST_RANGES];      /* as in GXList */
    uint32_t hash[LIST_RANGES];           /* of each, when last known good */
} Model;
static Model s_models[MODEL_SETS][MODEL_WAYS];
static uint32_t s_model_bytes;
static struct { void *p; uint32_t frame; } s_mretired[256];
static uint32_t s_nmretired;
static uint32_t s_mstat[5];               /* draws, their vertices, builds, rejected, hashed */

static void model_drop(Model *m, int now)
{
    if (!m->data)
        return;
    if (now) {
        linearFree(m->data);
    } else {
        if (s_nmretired == 256) {         /* never waited for: only a scene change gets here */
            gpu_wait();
            linearFree(s_mretired[0].p);
            memmove(s_mretired, s_mretired + 1, --s_nmretired * sizeof s_mretired[0]);
        }
        s_mretired[s_nmretired].p = m->data;
        s_mretired[s_nmretired++].frame = s_frame;
    }
    s_model_bytes -= m->bytes;
    m->data = NULL;
}

static void models_retired(void)
{
    uint32_t keep = 0;
    for (uint32_t i = 0; i < s_nmretired; i++)
        if (s_mretired[i].frame + 2 <= s_frame)
            linearFree(s_mretired[i].p);
        else
            s_mretired[keep++] = s_mretired[i];
    s_nmretired = keep;
}

/* Textures come first: a model that is not kept is only slower to draw, a
 * texture that does not fit is not there. New models leave this much alone. */
#define MODEL_RESERVE (g_old3ds ? 600u << 10 : 4u << 20)

/* GPU idle, nothing drawn yet: what the last picture did not use goes at once,
 * and if that is too little the others too */
static void models_make_room(void)
{
    for (int i = 0; i < MODEL_SETS * MODEL_WAYS; i++)
        if (s_models[i / MODEL_WAYS][i % MODEL_WAYS].data && s_models[i / MODEL_WAYS][i % MODEL_WAYS].last_use < s_drawn_frame)
            model_drop(&s_models[i / MODEL_WAYS][i % MODEL_WAYS], 1);
    for (int i = 0; i < MODEL_SETS * MODEL_WAYS && linearSpaceFree() < s_tex_short + MODEL_RESERVE / 2; i++)
        model_drop(&s_models[i / MODEL_WAYS][i % MODEL_WAYS], 1);
}

/* the models longest unused go until `need` more fits the budget */
static int models_trim(uint32_t need)
{
    while (s_model_bytes + need > MODEL_BUDGET) {
        Model *old = NULL;
        for (int i = 0; i < MODEL_SETS * MODEL_WAYS; i++) {
            Model *m = &s_models[i / MODEL_WAYS][i % MODEL_WAYS];
            if (m->data && m->last_use + 2 < s_frame && (!old || m->last_use < old->last_use))
                old = m;
        }
        if (!old)
            return 0;
        model_drop(old, 0);
    }
    return 1;
}

static uint32_t range_hash(const Model *m, uint32_t i)
{
    uint32_t h = 0, a = m->range[i].addr | 0x80000000u, left = m->range[i].len;
    while (left) {
        uint32_t n = 0x10000 - (a & 0xFFFF);
        if (n > left)
            n = left;
        h = (h << 5 | h >> 27) ^ gx_hash(host_ptr(a), n);
        a += n;
        left -= n;
    }
    return h;
}

static uint32_t model_spec(const TLSpec *sp, int has_color, int own)
{
    uint32_t k = 0;
    for (int u = 0; u < 3; u++)
        k = k << 5 | (uint32_t)sp->z[u] << 4 | (sp->row[u] & 15);
    if (has_color)
        k |= 0x80000000u | (uint32_t)sp->chan << 20 | (uint32_t)sp->vrgb << 21 | (uint32_t)sp->va << 22;
    return k | (uint32_t)own << 23;
}

/* Work space for building one: the part of the vertex buffer this frame has not
 * reached yet. The heap has no 100 KiB in one piece once a scene is loaded. */
static uint8_t *s_work, *s_workend;
static int s_work_short;                  /* the last one did not fit in it */

static void *work(uint32_t n)
{
    n = (n + 7) & ~7u;
    if ((uint32_t)(s_workend - s_work) < n) {
        s_work_short = 1;
        return NULL;
    }
    s_work += n;
    return s_work - n;
}

static int model_build(Model *m, const uint8_t *src, uint32_t have, const TLSpec *want, int has_color, int own)
{
    GXList li;
    uint32_t seen = gx_wr_gen();
    m->nparts = 0;
    s_work_short = 0;
    s_work = (uint8_t *)&s_vbuf[s_vpos];
    s_workend = (uint8_t *)&s_vbuf[s_vend];
    if (have < m->size) {                 /* over several pages: put it together */
        uint32_t n = (m->size + 7) & ~7u;
        if ((uint32_t)(s_workend - s_work) < n) {
            s_work_short = 1;
            return 0;
        }
        s_workend -= n;
        guest_read(s_workend, m->addr | 0x80000000u, m->size);
        src = s_workend;
    }
    if (!gx_list_scan(m->addr, src, m->size, &li, 1) || li.nverts > 0xFFFF)
        return 0;
    /* only the vertices' own part of the color: the rest is a uniform */
    TLSpec sp = *want;
    sp.scale = 0;
    memset(sp.mcol, 255, 4);
    memset(sp.amb, 255, 4);
    uint32_t stride = 12 + (has_color ? 4 : 0) + (own ? 4 : 0), flat = 0, use = 0;
    for (int u = 0; u < 3; u++) {
        if (sp.row[u] == 0xFF)
            continue;
        use |= 1u << u;
        if (!sp.z[u])
            flat |= 1u << u;
        stride += sp.z[u] ? 12 : 8;
    }
    const GXTexture *mask = m->maskkey ? gx_get_texture(s_batch.ds.mask_map) : NULL;
    uint32_t mmode = mask ? g_gx.bp[BP_TX_MODE0(s_batch.ds.mask_map)] : 0;
    if (m->maskkey && (!mask || li.nloads))
        return 0;
    uint32_t tsize = 256;
    while (tsize < li.nverts * 2)
        tsize <<= 1;
    /* the packed vertices, then the table that finds one again, then indices */
    uint32_t nw = stride / 4;
    TLVert *tl = NULL;
    uint32_t tlcap = 0, nv = 0, ni = 0;
    ModelPart *part = work((li.nparts + 1) * sizeof *part), *pt = part;
    uint32_t *load = work((li.nloads + 1) * 8), nl = 0, np = 0;
    uint32_t *pack = work((li.nverts + 1) * stride);
    u16 *table = work(tsize * 2), *ind = work(li.nidx * 2);
    int ok = pack && table && ind && part && load;
    if (ok) {
        memset(table, 0xFF, tsize * 2);
        memset(part, 0, (li.nparts + 1) * sizeof *part);
    }
    const uint8_t *p = src;
    GXListItem it;
    int fresh = 1;
    while (ok && gx_list_next(&li, &p, src + m->size, &it)) {
        if (it.load) {
            load[nl * 2] = it.load;
            load[nl++ * 2 + 1] = it.val;
            fresh = 1;
            continue;
        }
        const uint8_t *data = it.data;
        uint32_t count = it.count;
        int prim = it.prim;
        if (prim > 4 || count < 3)
            continue;
        if (fresh) {
            /* the loads since the last part (np: how many went to earlier ones) */
            fresh = 0;
            pt = part + m->nparts++;
            pt->first = ni;
            pt->nloads = nl - np;
            np = nl;
        }
        if (own) {
            uint64_t rows[2];
            gx_tl_rows(li.pl, &sp, data, count, rows);
            pt->rows[0] |= rows[0];
            pt->rows[1] |= rows[1];
        }
        if (count > tlcap) {
            tlcap = count + 64;
            tl = work(tlcap * (sizeof *tl + 2));
            if (!tl) {
                ok = 0;
                break;
            }
        }
        u16 *no = (u16 *)(tl + tlcap);
        gx_tl_write(li.pl, &sp, data, count, tl);
        if (m->maskkey) {
            const uint8_t *d = data;
            for (uint32_t i = 0; i < count; i++) {
                float t[3];
                d = gx_vertex_texgen(li.pl, d, s_batch.ds.mask_coord, t);
                tl[i].col[3] = (u8)(tl[i].col[3] * mask_alpha(mask, mmode, t) / 255);
            }
        }
        for (uint32_t i = 0; i < count; i++) {
            uint32_t *w = pack + nv * nw, *o = w, h = 0;
            memcpy(o, tl[i].pos, 12);
            o += 3;
            if (has_color)
                memcpy(o++, tl[i].col, 4);
            if (own)
                memcpy(o++, tl[i].mtx, 4);
            for (int u = 0; u < 3; u++) {
                if (!((use >> u) & 1))
                    continue;
                uint32_t n = (flat >> u) & 1 ? 2 : 3;
                memcpy(o, tl[i].src[u], n * 4);
                o += n;
            }
            for (uint32_t k = 0; k < nw; k++)
                h = (h ^ w[k]) * 0x9E3779B1u, h ^= h >> 15;
            uint32_t t = h & (tsize - 1);
            while (table[t] != 0xFFFF && memcmp(pack + table[t] * nw, w, stride))
                t = (t + 1) & (tsize - 1);
            if (table[t] == 0xFFFF)
                table[t] = (u16)nv++;
            no[i] = table[t];
        }
        uint32_t ntri;
        switch (prim) {
        case 0: case 1:
            for (uint32_t q = 0; q + 3 < count; q += 4) {
                ind[ni++] = no[q]; ind[ni++] = no[q + 1]; ind[ni++] = no[q + 2];
                ind[ni++] = no[q]; ind[ni++] = no[q + 2]; ind[ni++] = no[q + 3];
            }
            break;
        case 2:
            for (uint32_t i = 0; i < count / 3 * 3; i++)
                ind[ni++] = no[i];
            break;
        case 3: case 4:
            ntri = count >= 3 ? count - 2 : 0;
            for (uint32_t i = 0; i < ntri; i++) {
                u16 a = prim == 4 ? no[0] : no[i + (i & 1)], b = prim == 4 ? no[i + 1] : no[i + 1 - (i & 1)], c = no[i + 2];
                if (a == b || b == c || a == c)
                    continue;             /* joins two strips, covers nothing */
                ind[ni++] = a; ind[ni++] = b; ind[ni++] = c;
            }
            break;
        }
        pt->nidx = ni - pt->first;
    }
    /* Two thirds of the size: coordinates as the 16 bit integers they were, and
     * normals, which only look a light up in a small texture, in 8 bits. */
    GPU_FORMATS sfmt[3] = {GPU_FLOAT, GPU_FLOAT, GPU_FLOAT};
    uint32_t out = 12 + (has_color ? 4 : 0) + (own ? 4 : 0), at = out / 4;
    for (int u = 0; ok && u < 3; u++) {
        m->scale[u] = 1.0f;
        if (!((use >> u) & 1))
            continue;
        uint32_t n = (flat >> u) & 1 ? 2 : 3;
        float unit = gx_plan_src_scale(li.pl, sp.row[u]);
        int nrm = n == 3 && sp.row[u] >= 1 && sp.row[u] < 5, fit = nrm || (n == 2 && unit > 0);
        for (uint32_t i = 0; fit && i < nv; i++) {
            const float *f = (const float *)(void *)(pack + i * nw + at);
            for (uint32_t k = 0; k < n && fit; k++) {
                float q = nrm ? f[k] : f[k] / unit;
                fit = nrm ? q >= -1.001f && q <= 1.001f : q >= -32768.0f && q <= 32767.0f && q == (float)(int)q;
            }
        }
        if (fit) {
            sfmt[u] = nrm ? GPU_BYTE : GPU_SHORT;
            m->scale[u] = nrm ? 1 / 127.0f : unit;
        }
        out += fit ? 4 : n * 4;
        at += n;
    }
    uint32_t vbytes = nv * out, pat = (vbytes + ni * 2 + 7) & ~7u, lat = pat + m->nparts * sizeof *part;
    uint32_t bytes = lat + nl * 8;
    if (ok && ni && models_trim(bytes) && linearSpaceFree() >= bytes + MODEL_RESERVE && (m->data = linearAlloc(bytes))) {
        for (uint32_t i = 0; i < nv; i++) {
            const uint32_t *w = pack + i * nw;
            uint8_t *o = m->data + i * out;
            uint32_t n = 12 + (has_color ? 4 : 0) + (own ? 4 : 0);
            memcpy(o, w, n);
            o += n;
            w += n / 4;
            for (int u = 0; u < 3; u++) {
                if (!((use >> u) & 1))
                    continue;
                const float *f = (const float *)(const void *)w;
                n = (flat >> u) & 1 ? 2 : 3;
                w += n;
                if (sfmt[u] == GPU_FLOAT) {
                    memcpy(o, f, n * 4);
                    o += n * 4;
                } else if (sfmt[u] == GPU_SHORT) {
                    int16_t h[2] = {(int16_t)(f[0] / m->scale[u]), (int16_t)(f[1] / m->scale[u])};
                    memcpy(o, h, 4);
                    o += 4;
                } else {
                    for (int k = 0; k < 3; k++) {
                        float q = f[k] < -1 ? -1 : f[k] > 1 ? 1 : f[k];
                        *o++ = (uint8_t)(int8_t)(int)(q * 127.0f + (q < 0 ? -0.5f : 0.5f));
                    }
                    *o++ = 0;
                }
            }
        }
        m->idx = (u16 *)(void *)(m->data + vbytes);
        memcpy(m->idx, ind, ni * 2);
        m->part = (ModelPart *)(void *)(m->data + pat);
        memcpy(m->part, part, m->nparts * sizeof *part);
        m->load = (uint32_t *)(void *)(m->data + lat);
        memcpy(m->load, load, nl * 8);
        m->nloads = nl;
        m->own = (uint8_t)own;
        m->bytes = bytes;
        s_model_bytes += bytes;
        m->nverts = nv;
        m->nprims = li.nprims;
        m->stride = (uint8_t)out;
        m->use = (uint8_t)use;
        m->flat = (uint8_t)flat;
        m->nranges = li.nranges;
        memcpy(m->range, li.range, sizeof m->range);
        AttrInfo_Init(&m->attr);
        AttrInfo_AddLoader(&m->attr, 0, GPU_FLOAT, 3);
        int na = 1;
        if (has_color) {
            AttrInfo_AddLoader(&m->attr, 1, GPU_UNSIGNED_BYTE, 4);
            na++;
        }
        if (own) {
            AttrInfo_AddLoader(&m->attr, 2, GPU_UNSIGNED_BYTE, 4);
            na++;
        }
        for (int u = 0; u < 3; u++)
            if ((use >> u) & 1) {
                AttrInfo_AddLoader(&m->attr, 3 + u, sfmt[u], sfmt[u] == GPU_BYTE ? 4 : (flat >> u) & 1 ? 2 : 3);
                na++;
            }
        m->nattr = (uint8_t)na;
        m->fmtx = own ? 0xFF : (uint8_t)AttrInfo_AddFixed(&m->attr, 2);
        m->fcol = has_color ? 0xFF : (uint8_t)AttrInfo_AddFixed(&m->attr, 1);
        m->seen = seen;
        for (uint32_t i = 0; i < m->nranges; i++)
            m->hash[i] = range_hash(m, i);
        s_mstat[2]++;
    }
    return m->data != NULL;
}

/* is what the model was built from still what is there? */
static int model_valid(Model *m)
{
    uint32_t now = gx_wr_gen();
    int all = ((s_frame + (uint32_t)(m - s_models[0])) & 127) == 0 && m->last_use != s_frame;
    if (all || m->seen != now)
        for (uint32_t i = 0; i < m->nranges; i++)
            if (all || gx_written_since(m->range[i].addr, m->range[i].len, m->seen)) {
                s_mstat[4]++;
                if (range_hash(m, i) != m->hash[i])
                    return 0;
            }
    m->seen = now;
    return 1;
}

/* 1: drawn. Only the first `have` bytes are at src, up to the end of the page. */
static int draw_list(uint32_t addr, const uint8_t *src, uint32_t size, uint32_t have);
int gfx_draw_list(uint32_t addr, const uint8_t *src, uint32_t size, uint32_t have)
{
    uint64_t w = g_prof_us[PROF_GPUWAIT];
    PROF_PBEGIN(li);
    int r = draw_list(addr, src, size, have);
    PROF_PEND(li, PROF_LIST);
    if (prof_t0_li)
        g_prof_us[PROF_LIST] -= (g_prof_us[PROF_GPUWAIT] - w) * 8;
    return r;
}

static int draw_list(uint32_t addr, const uint8_t *src, uint32_t size, uint32_t have)
{
    static int allowed = -1;
    if (allowed < 0)
        allowed = !rt_debug_flag("no_models") && !rt_debug_flag("no_direct_verts") && !gfx_cpu_tl();
    int vat;
    if (!allowed || size < 128 || g_gfx_keep < 16 || (vat = gx_list_vat(src, have)) < 0)
        return 0;
    if (g_gfx_skip_frame || gx_hidden()) {  /* nothing is drawn: only step over it */
        GXList li;
        if (have < size || !gx_list_scan(addr, src, size, &li, 0))
            return 0;
        const uint8_t *p = src;
        GXListItem it;
        while (li.nloads && gx_list_next(&li, &p, src + size, &it))
            if (it.load) {                 /* later lists may use the matrices */
                gx_indexed_load(it.load, it.val);
                li.nloads--;
            }
        g_gfx_prims_seen += li.nprims;
        return 1;
    }
    const struct VtxPlan *pl;
    uint32_t plan = gx_plan_key(vat, &pl);
    int own = gx_plan_own_mtx(pl);
    begin_frame();
    g_gfx_stage = 6;
    batch_flush();
    ensure_space(0, 0);
    Batch *b = &s_batch;
    PROF_PBEGIN(st);
    int ok = tl_prepare(b);
    PROF_PEND(st, PROF_STATE);
    if (!ok)
        return 0;
    if (!(b->sp.on | b->masked) || !gx_tl_can(pl, &b->sp))
        return 0;
    uint32_t maskkey = 0;
    if (b->masked) {
        const GXTexture *t = gx_get_texture_key(b->ds.mask_map);
        maskkey = gx_texgen_state(pl, b->ds.mask_coord);
        if (!t || !maskkey)
            return 0;
        maskkey = (maskkey ^ t->key * 0x9E3779B1u ^ BITS(g_gx.bp[BP_TX_MODE0(b->ds.mask_map)], 0, 4)) | 1;
    }
    for (int u = 0; u < b->ds.nunits; u++)
        if (b->mode[u] != 1)
            return 0;

    int has_color = b->masked || ((b->sp.vrgb | b->sp.va) && gx_plan_has_color(pl, b->sp.chan));
    uint32_t spec = model_spec(&b->sp, has_color, own) | (uint32_t)b->masked << 24;
    uint32_t mw = gx_tl_mtx(&b->sp), mkey = own ? mw : 0;
    uint32_t h = (addr ^ spec * 0x85EBCA77u ^ plan) * 0x9E3779B1u;
    /* Two neighbouring sets: five lists of one scene can share a set, and two
     * of them then threw each other out in every picture. */
    Model *m = NULL, *old = s_models[h >> 25];
    for (int w = 0; w < MODEL_WAYS * 2; w++) {
        Model *c = &s_models[((h >> 25) + (uint32_t)w / MODEL_WAYS) % MODEL_SETS][w % MODEL_WAYS];
        if (c->size == size && c->addr == addr && c->plan == plan && c->spec == spec && c->mtx == mkey) {
            m = c;
            break;
        }
        if (c->last_use < old->last_use)
            old = c;
    }
    if (!m && old->size && old->last_use + 1 >= s_frame) {   /* all of them needed: leave them */
        s_mstat[3]++;
        return 0;
    }
    if (!m) {                              /* new: build it if it comes again */
        model_drop(old, 0);
        memset(old, 0, sizeof *old);
        old->addr = addr;
        old->size = size;
        old->plan = plan;
        old->spec = spec;
        old->mtx = mkey;
        old->last_use = s_frame;
        old->retry = s_frame + 1;
        s_mstat[3]++;
        return 0;
    }
    PROF_PBEGIN(ck);
    int same = !m->data || (m->maskkey == maskkey && model_valid(m));
    PROF_PEND(ck, PROF_CHECK);
    if (!same) {
        /* what changes all the time is better read from its arrays */
        model_drop(m, 0);
        if (++m->changes > 1)
            m->retry = s_frame + (30u << (m->changes < 7 ? m->changes : 7));
    }
    if (!m->data) {
        m->last_use = s_frame;
        m->maskkey = maskkey;
        int ok = s_frame >= m->retry && model_build(m, src, have, &b->sp, has_color, own);
        if (!ok && s_frame >= m->retry && s_work_short && (s_vpos || s_vend < VBUF_VERTS)) {
            /* The ground of world 1's map has 21,800 vertices. Drawn from its
             * arrays it fills the buffer it would be prepared in, so it never
             * was, and cost half of each picture. Once with all of it: */
            split_frame();
            ok = model_build(m, src, have, &b->sp, has_color, own);
        }
        if (!ok) {
            if (s_frame >= m->retry)
                m->retry = s_frame + 60;
            s_mstat[3]++;
            return 0;
        }
        g_gfx_loads++;
    }
    m->last_use = s_frame;

    tl_apply(b);
    float cs[4];
    for (int k = 0; k < 4; k++)
        cs[k] = ((k < 3 ? b->sp.vrgb : b->sp.va) ? b->sp.amb[k] : b->sp.mcol[k]) * (1 / 65025.0f);
    tl_layout(m->use, m->flat, cs, m->scale);
    if (s_cur_prog == 0) {
        C3D_BindProgram(&s_prog_tl);
        s_bools_sent = ~0u;
    }
    s_cur_prog = 2;
    C3D_SetAttrInfo(&m->attr);
    s_clean.x1 = 0;
    uint64_t rows[2];
    if (!own) {
        uint8_t mtx[4];
        memcpy(mtx, &mw, 4);
        C3D_FixedAttribSet(m->fmtx, mtx[0], mtx[1], mtx[2], mtx[3]);
        gx_tl_rows(pl, &b->sp, src, 0, rows);
    }
    if (!has_color)
        C3D_FixedAttribSet(m->fcol, 255.0f, 255.0f, 255.0f, 255.0f);
    int again = 0;
    const uint32_t *ld = m->load, *ldend = ld + m->nloads * 2;
    for (uint32_t i = 0; i < m->nparts; i++) {
        const ModelPart *pt = &m->part[i];
        for (uint32_t k = 0; k < pt->nloads; k++, ld += 2)
            gx_indexed_load((uint8_t)ld[0], ld[1]);
        if (!pt->nidx)
            continue;
        if (i)
            ensure_space(0, 0);
        rows_upload(own ? pt->rows : rows);
        tl_draw(m->data, m->stride, m->nattr, m->idx + pt->first, pt->nidx, again);
        again = 1;
        s_tl_count[6]++;
    }
    for (; ld < ldend; ld += 2)            /* for lists after this one */
        gx_indexed_load((uint8_t)ld[0], ld[1]);
    s_mstat[0]++;
    s_mstat[1] += m->nverts;
    s_tl_count[0] += m->nprims;
    s_prims_cur += m->nprims;
    g_gfx_prims_seen += m->nprims;
    return 1;
}


void gfx_draw_triangles(const GXVertex *v, uint32_t count)
{
    static uint32_t *seq;
    static uint32_t cap;
    if (count > cap) {
        cap = count + 256;
        seq = realloc(seq, cap * sizeof *seq);
    }
    for (uint32_t i = 0; i < count; i++)
        seq[i] = i;
    gfx_draw_indexed(v, count, seq, count);
}

/* ------------------------------------------------------------- copies */

static void quad(CVert *q, float x0, float y0, float x1, float y1, float z,
                 float s0, float t0, float s1, float t1, const float col[4])
{
    float xs[6] = {x0, x1, x1, x0, x1, x0}, ys[6] = {y0, y0, y1, y0, y1, y1};
    float ss[6] = {s0, s1, s1, s0, s1, s0}, ts[6] = {t0, t0, t1, t0, t1, t1};
    for (int i = 0; i < 6; i++) {
        q[i].pos[0] = xs[i]; q[i].pos[1] = ys[i]; q[i].pos[2] = z; q[i].pos[3] = 1.0f;
        memcpy(q[i].col, col, sizeof q[i].col);
        q[i].tc[0][0] = ss[i]; q[i].tc[0][1] = ts[i];
        q[i].tc[1][0] = q[i].tc[1][1] = q[i].tc[2][0] = q[i].tc[2][1] = 0;
    }
}

/* The screen is black for as long as the game loads, up to the title: the
 * port's own text stands there instead. Binds it and returns 1 until then, or
 * until a time that says something is wrong and should be seen. */
static int splash_begin(void)
{
    static C3D_Tex tex;
    static int state;                 /* 1 made, 2 over */
    static uint32_t over;
    if (state == 2) {
        if (tex.data && s_frame > over + 3) {
            C3D_TexDelete(&tex);
            tex.data = NULL;
        }
        return 0;
    }
    static uint64_t since;
    static int off;
    if (!since) {
        since = plat_time_us();
        off = rt_debug_flag("no_skip_intro");      /* the wrist strap notice is wanted */
    }
    if (g_opening != OPENING_BOOT || off || g_old3ds || plat_time_us() - since > 60000000u) {
        state = 2;
        over = s_frame;
        return 0;
    }
    if (!state) {
        uint32_t *px = calloc(400 * 240, 4);
        if (!px || !C3D_TexInit(&tex, 512, 256, GPU_RGBA8)) {
            free(px);
            tex.data = NULL;
            state = 2;
            return 0;
        }
        for (int i = 0; i < 400 * 240; i++)
            px[i] = 0xFF000000u | port_splash(i % 400, i / 400) * 0x010101u;
        upload_rgba(&tex, px, 400, 240, 1, 1);
        free(px);
        C3D_TexSetFilter(&tex, GPU_NEAREST, GPU_NEAREST);
        state = 1;
    }
    C3D_TexBind(0, &tex);
    return 1;
}

static void simple_env(int textured)
{
    s_env_ok = 0;
    C3D_TexEnv *env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, textured ? GPU_TEXTURE0 : GPU_PRIMARY_COLOR, 0, 0);
    C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
    for (int i = 1; i < 6; i++)
        C3D_TexEnvInit(C3D_GetTexEnv(i));
    C3D_TexEnvBufUpdate(C3D_Both, 0);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
    C3D_CullFace(GPU_CULL_NONE);
    C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 0, 0);
}

/* simple_env(1), giving what sampling an EFB copy of this format gives:
 * intensity, one channel, no alpha. Without it an alpha-only copy (the world
 * map's shadow mask) came out as the picture itself, and the shadow pass
 * darkened the whole scene by its own colours. Same rules as gfx_gl.c. */
static void copy_env(uint32_t fmt)
{
    simple_env(1);
    C3D_TexEnv *env = C3D_GetTexEnv(0);
    /* pixel formats 0 (RGB8) and 2 (RGB565) have no alpha: it reads as 1 */
    uint32_t pf = BITS(g_gx.bp[BP_PE_CONTROL], 0, 3);
    int noalpha = pf == 0 || pf == 2 || fmt == 4;
    int crgb = GPU_TEVOP_RGB_SRC_COLOR, ca = GPU_TEVOP_A_SRC_ALPHA;
    switch (fmt) {
    case 0: case 1: case 8: crgb = GPU_TEVOP_RGB_SRC_R; ca = GPU_TEVOP_A_SRC_R; noalpha = 0; break;
    case 2: case 3: crgb = GPU_TEVOP_RGB_SRC_R; break;
    case 7: crgb = GPU_TEVOP_RGB_SRC_ALPHA; break;
    case 9: crgb = GPU_TEVOP_RGB_SRC_G; ca = GPU_TEVOP_A_SRC_G; noalpha = 0; break;
    case 10: crgb = GPU_TEVOP_RGB_SRC_B; ca = GPU_TEVOP_A_SRC_B; noalpha = 0; break;
    case 11: crgb = GPU_TEVOP_RGB_SRC_G; ca = GPU_TEVOP_A_SRC_R; noalpha = 0; break;
    case 12: crgb = GPU_TEVOP_RGB_SRC_B; ca = GPU_TEVOP_A_SRC_G; noalpha = 0; break;
    default: break;
    }
    C3D_TexEnvColor(env, 0xFFFFFFFF);
    int white = fmt == 7 && noalpha;
    C3D_TexEnvSrc(env, C3D_RGB, white ? GPU_CONSTANT : GPU_TEXTURE0, 0, 0);
    C3D_TexEnvOpRgb(env, white ? GPU_TEVOP_RGB_SRC_COLOR : (GPU_TEVOP_RGB)crgb, 0, 0);
    C3D_TexEnvSrc(env, C3D_Alpha, noalpha ? GPU_CONSTANT : GPU_TEXTURE0, 0, 0);
    C3D_TexEnvOpAlpha(env, noalpha ? GPU_TEVOP_A_SRC_ALPHA : (GPU_TEVOP_A)ca, 0, 0);
}

/* a quad with w x h pixels of the EFB on it, from (x, y): that corner at (x0, y0) */
static void quad_efb(CVert *q, float x0, float y0, float x1, float y1, int x, int y, int w, int h)
{
    static const float white[4] = {1, 1, 1, 1};
    const EfbMap *e = efb_map(y);
    quad(q, x0, y0, x1, y1, -0.5f, (float)x, (float)y, (float)(x + w), (float)(y + h), white);
    for (int i = 0; i < 6; i++) {
        float ex = q[i].tc[0][0], ey = q[i].tc[0][1];
        q[i].tc[0][0] = (e->top - ey * e->ky) / RT_SIZE;
        q[i].tc[0][1] = 1.0f - ex * e->kx / RT_SIZE;
    }
}

static int patch_textures(GpuTex *src, uint32_t dest, uint32_t copy_fmt);

static int s_rtt_missed;      /* a render-to-texture was wanted while skipping */
/* How long frames take, split by whether they were drawn. Skipping only
 * speeds the game up if a skipped frame is actually cheaper; where a scene
 * is held up by the game's own logic rather than by drawing it is not, and
 * skipping then costs smoothness for nothing. Measured, not assumed. */
static uint64_t s_dur_drawn, s_dur_skip;
static uint32_t s_n_drawn, s_n_skip;



/* no copy: a coin's kept picture (w by h) in its place, or in a block's */
static void coin_put(uint32_t dest, uint32_t cmd, int w, int h, uint32_t copy_fmt)
{
    int k = (int)(cmd >> 8 & 1), own = dest == s_coin[k].addr;
    GpuTex *g = ghash_find(own ? COIN_KEY(dest, cmd & 31) : s_coin[k].key, 1, w, h);
    if (!g)
        return;                       /* it went just now: the one before stays */
    g->last_use = s_frame;
    s_copies[own ? 3 : 4]++;
    if (own)
        s_coin[k].key = g->key;
    else if (s_in_frame)
        if (patch_textures(g, dest, copy_fmt))
            draw_on(&s_efb_rt->frameBuf);
}

static int in_clean(int x0, int y0, int w, int h)
{
    return x0 >= s_clean.x0 && y0 >= s_clean.y0 && x0 + w <= s_clean.x1 && y0 + h <= s_clean.y1;
}

/* Copies nobody will miss: of an empty screen, once more, and those that were
 * made for a long time with nobody looking at them */
static int copy_left_out(GpuTex *g, int plain, uint32_t copy_fmt)
{
    if (g->patched)
        return 0;
    if (plain && g->plain && g->plain_ar == s_clean.ar && g->plain_gb == s_clean.gb && g->plain_fmt == copy_fmt) {
        s_copies[1]++;
        return 1;
    }
    if (g->idle < 0xFFF0)
        g->idle++;
    if (g->idle > 60 && g->idle % 8) {
        s_copies[2]++;
        return 1;
    }
    return 0;
}

static void copy_to_texture(int x0, int y0, int w, int h, int half, uint32_t copy_fmt)
{
    uint32_t dest = (g_gx.bp[BP_COPY_DEST] & 0xFFFFFF) << 5, coin = g_gx.bp[BP_COIN], key = dest;
    int tw = half ? w / 2 : w, th = half ? h / 2 : h, k = (int)(coin >> 8 & 1);
    if (tw < 1 || th < 1)
        return;
    if (coin & COIN_USE) {
        coin_put(dest, coin, tw, th, copy_fmt);
        return;
    }
    if (coin & COIN_NEW) {
        if (s_coin[k].addr != dest) {
            s_coin[k].addr = dest;
            s_coin[k].key = 0;
            g_coin_have[k] = 0;
        }
        key = COIN_KEY(dest, coin & 31);
    }
    GpuTex *g = ghash_find(key, 1, tw, th);
    /* nothing but the clear colour? The format of the EFB matters as well. */
    int plain = in_clean(x0, y0, w, h);
    uint32_t plain_fmt = copy_fmt | BITS(g_gx.bp[BP_PE_CONTROL], 0, 3) << 8;
    if (!s_in_frame) {
        /* This frame is being skipped, so nothing can be drawn into the
         * copy. One that already exists simply goes a frame stale, which
         * nobody can see; one that does not exist yet would be created
         * empty and read back black, so ask for the next frame to be drawn
         * and make it there instead. */
        if (!g)
            s_rtt_missed = 1;
        return;
    }
    if (!g) {
        /* Whole-screen copies are kept at half size: at full size each is a
         * 2 MB texture, two of them do not fit in VRAM, and only a texture in
         * VRAM can be drawn into. The one that went to linear memory instead
         * was never drawn and showed whatever had been there before. They are
         * masks and blurs, on a screen 400 pixels wide. */
        int sk = tw > 256 || th > 256 ? 2 : 1;
        g = gtex_alloc();
        while (!C3D_TexInitVRAM(&g->tex, (u16)(pow2(tw) / sk), (u16)(pow2(th) / sk), GPU_RGBA8)) {
            if (evict_copy())
                continue;
            sk *= 2;
            if (pow2(tw) / sk < 8 || pow2(th) / sk < 8 || sk > 8) {
                static int warned;
                if (!warned++)
                    rt_log("gfx: no VRAM for a %dx%d EFB copy", tw, th);
                return;
            }
        }
        g->rt = 1;
        g->used = 1;
        g->efb_copy = 1;
        g->key = key;
        g->w = (uint16_t)tw;
        g->h = (uint16_t)th;
        g->fx = g->fy = (uint8_t)sk;
        ghash_insert(g);
        s_gtex_bytes += g->tex.size;
    } else if (copy_left_out(g, plain, plain_fmt)) {
        g->last_use = s_frame;
        return;
    }
    g->last_use = s_frame;
    CVert *q = alloc_verts(6);
    if (!q || !g->rt)
        return;
    s_copies[0]++;
    g->plain = (uint8_t)plain;
    g->plain_ar = s_clean.ar;
    g->plain_gb = s_clean.gb;
    g->plain_fmt = plain_fmt;
    /* destination: texel row 0 (t = 0) receives the top EFB row */
    float x1n = 2.0f * tw / g->fx / g->tex.width - 1.0f, y1n = 2.0f * th / g->fy / g->tex.height - 1.0f;
    quad_efb(q, -1, -1, x1n, y1n, x0, y0, w, h);
    draw_on_tex(g);
    copy_env(copy_fmt);
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_TexBind(0, &s_efb_tex);
    draw_verts(q, 6);
    if (coin & COIN_NEW) {
        s_coin[k].key = key;
        g_coin_have[k] |= 1u << (key & 31);
    }
    g->patched = (uint8_t)patch_textures(g, dest, copy_fmt);
    draw_on(&s_efb_rt->frameBuf);
}

#ifdef RT_GXCAP
/* gx_capture.c: the copies that are there, some of which are only made once */
void gfx_copies_io(FILE *f, int save)
{
    struct { uint32_t key, plain_ar, plain_gb, plain_fmt; uint16_t w, h, tw, th; uint8_t fx, fy, plain, patched; uint32_t have; } d;
    gpu_wait();
    if (save) {
        for (int i = 0; i < GPU_TEX_SLOTS; i++) {
            GpuTex *g = &s_gtex[i];
            if (!g->used || !g->efb_copy)
                continue;
            memset(&d, 0, sizeof d);
            d.key = g->key; d.w = g->w; d.h = g->h; d.tw = g->tex.width; d.th = g->tex.height; d.fx = g->fx; d.fy = g->fy;
            d.plain = g->plain; d.patched = g->patched; d.plain_ar = g->plain_ar; d.plain_gb = g->plain_gb; d.plain_fmt = g->plain_fmt;
            d.have = 1;
            fwrite(&d, sizeof d, 1, f);
            fwrite(g->tex.data, g->tex.size, 1, f);
        }
        memset(&d, 0, sizeof d);
        fwrite(&d, sizeof d, 1, f);
        fwrite(s_coin, sizeof s_coin, 1, f);
        fwrite((void *)g_coin_have, sizeof g_coin_have, 1, f);
        return;
    }
    if (!s_ghash_ready)
        ghash_init();
    while (fread(&d, sizeof d, 1, f) == 1 && d.have) {
        GpuTex *g = gtex_alloc();
        if (!C3D_TexInitVRAM(&g->tex, d.tw, d.th, GPU_RGBA8))
            rt_fatal("replay: no VRAM for a copy");
        g->rt = g->used = g->efb_copy = 1;
        g->key = d.key; g->w = d.w; g->h = d.h; g->fx = d.fx; g->fy = d.fy;
        g->plain = d.plain; g->patched = d.patched; g->plain_ar = d.plain_ar; g->plain_gb = d.plain_gb; g->plain_fmt = d.plain_fmt;
        g->last_use = s_frame;
        ghash_insert(g);
        s_gtex_bytes += g->tex.size;
        fread(g->tex.data, g->tex.size, 1, f);
        rt_log("[gxreplay] copy %08lX %dx%d", (unsigned long)d.key, d.w, d.h);
    }
    fread(s_coin, sizeof s_coin, 1, f);
    fread((void *)g_coin_have, sizeof g_coin_have, 1, f);
}
#endif

/* block size of a GX texture format: width, height, bytes */
static void tex_block(uint32_t fmt, int *bw, int *bh, int *bytes)
{
    *bw = 4, *bh = 4, *bytes = 32;
    if (fmt == 6)
        *bytes = 64;
    else if (fmt == 1 || fmt == 2 || fmt == 9)
        *bw = 8;
    else if (fmt == 0 || fmt == 8 || fmt == 14)
        *bw = 8, *bh = 8;
}

/* An EFB copy can land inside a bigger texture (tile animations are copied
 * into the tileset with the tileset's stride). Copies are never written back
 * to RAM here, so draw the copy into every decoded texture that holds the
 * destination, at the texel position the address and stride give. Decoded
 * textures can be half size and are stored bottom-up (see unit_flip). */
static int patch_textures(GpuTex *src, uint32_t dest, uint32_t copy_fmt)
{
    int n = 0;
    int cbw, cbh, cbytes;
    tex_block(copy_fmt == 7 || copy_fmt == 8 || copy_fmt == 9 || copy_fmt == 10 ? 1 :
              copy_fmt == 11 || copy_fmt == 12 ? 3 : copy_fmt, &cbw, &cbh, &cbytes);
    uint32_t row = (g_gx.bp[BP_COPY_STRIDE] & 0x3FF) * 32;
    if (!row)
        return 0;
    for (int i = 0; i < GPU_TEX_SLOTS; i++) {
        GpuTex *g = &s_gtex[i];
        if (dest - s_gmem[i].addr >= s_gmem[i].len)
            continue;
        int bw, bh, bytes;
        tex_block(g->fmt, &bw, &bh, &bytes);
        uint32_t trow = (uint32_t)((g->gw + bw - 1) / bw) * bytes;
        uint32_t off = dest - g->addr;
        if (trow != row || bw != cbw || bh != cbh || bytes != cbytes)
            continue;
        int x = (int)(off % row / bytes) * bw, y = (int)(off / row) * bh;
        if (x >= g->gw || y >= g->gh)
            continue;
        if (!g->rt && !(g->rt = drawable(&g->tex)))
            continue;
        CVert *q = alloc_verts(6);
        if (!q)
            break;
        n++;
        float sx = (float)g->w / (g->fx ? g->fx : 1) / g->gw / g->tex.width;
        float sy = (float)g->h / (g->fy ? g->fy : 1) / g->gh / g->tex.height;
        float x0 = 2.0f * x * sx - 1.0f, x1 = 2.0f * (x + src->w) * sx - 1.0f;
        float ytop = 1.0f - 2.0f * y * sy, ybot = 1.0f - 2.0f * (y + src->h) * sy;
        static const float white[4] = {1, 1, 1, 1};
        quad(q, x0, ybot, x1, ytop, -0.5f, 0, (float)src->h / src->fy / src->tex.height, (float)src->w / src->fx / src->tex.width, 0, white);
        draw_on_tex(g);
        simple_env(1);
        C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
        C3D_TexSetFilter(&src->tex, g->w < g->gw ? GPU_LINEAR : GPU_NEAREST, GPU_NEAREST);
        C3D_TexBind(0, &src->tex);
        draw_verts(q, 6);
    }
    return n;
}

static void clear_rect(int x0, int y0, int w, int h)
{
    uint32_t ar = g_gx.bp[BP_CLEAR_AR], gb = g_gx.bp[BP_CLEAR_GB], z = g_gx.bp[BP_CLEAR_Z];
    int all = (BITS(g_gx.bp[BP_CMODE0], 3, 2) == 3) && BITS(g_gx.bp[BP_ZMODE], 4, 1);
    if (all && in_clean(x0, y0, w, h) && s_clean.ar == ar && s_clean.gb == gb && s_clean.z == z)
        return;
    float d = (g_gx.bp[BP_CLEAR_Z] & 0xFFFFFF) / 16777216.0f;
    float col[4] = {(ar & 255) / 255.0f, (gb >> 8) / 255.0f, (gb & 255) / 255.0f, ((ar >> 8) & 255) / 255.0f};
    const EfbMap *e = efb_map(y0);
    const float half = RT_SIZE / 2;
    int above = y0 < s_rows && y0 + h > s_rows;     /* the strip below the picture as well */
    CVert *q = alloc_verts(above ? 12 : 6);
    if (!q)
        return;
    float ny0 = 1 - (x0 + w) * e->kx / half, ny1 = 1 - x0 * e->kx / half;
    quad(q, (e->top - (above ? s_rows : y0 + h) * e->ky) / half - 1, ny0, (e->top - y0 * e->ky) / half - 1, ny1, d - 1.0f, 0, 0, 0, 0, col);
    if (above)
        quad(q + 6, (s_map[1].top - (y0 + h)) / half - 1, 1 - (x0 + w) * s_map[1].kx / half,
             (s_map[1].top - s_rows) / half - 1, 1 - x0 * s_map[1].kx / half, d - 1.0f, 0, 0, 0, 0, col);
    simple_env(0);
    uint32_t cm = g_gx.bp[BP_CMODE0];
    int mask = 0;
    if (BITS(cm, 3, 1)) mask |= GPU_WRITE_RED | GPU_WRITE_GREEN | GPU_WRITE_BLUE;
    if (BITS(cm, 4, 1)) mask |= GPU_WRITE_ALPHA;
    if (BITS(g_gx.bp[BP_ZMODE], 4, 1)) mask |= GPU_WRITE_DEPTH;
    C3D_DepthTest(true, GPU_ALWAYS, (GPU_WRITEMASK)mask);
    draw_verts(q, above ? 12 : 6);
    s_clean.x0 = x0;
    s_clean.y0 = y0;
    s_clean.x1 = all ? x0 + w : 0;
    s_clean.y1 = y0 + h;
    s_clean.ar = ar;
    s_clean.gb = gb;
    s_clean.z = z;
}

static void efb_copy(uint32_t trigger);
void gfx_efb_copy(uint32_t trigger)
{
    uint64_t w = g_prof_us[PROF_GPUWAIT];
    PROF_PBEGIN(cp);
    efb_copy(trigger);
    PROF_PEND(cp, PROF_COPY);
    if (prof_t0_cp && g_prof_us[PROF_GPUWAIT] >= w)        /* else a new window has begun */
        g_prof_us[PROF_COPY] -= (g_prof_us[PROF_GPUWAIT] - w) * 8;
}

static void efb_copy(uint32_t trigger)
{
    batch_flush();
    s_todo = G_ALL;
    g_gfx_stage = 8;              /* EFB copy */
    uint32_t tl = g_gx.bp[BP_EFB_TL], sz = g_gx.bp[BP_EFB_SIZE];
    int x0 = (int)BITS(tl, 0, 10), y0 = (int)BITS(tl, 10, 10);
    int w = (int)BITS(sz, 0, 10) + 1, h = (int)BITS(sz, 10, 10) + 1;
    begin_frame();
    if (BITS(trigger, 14, 1)) {
        void gx_presented(void);         /* hw.c */
        gfx_present();
        gx_presented();
    } else
        copy_to_texture(x0, y0, w, h, (int)BITS(trigger, 9, 1), BITS(trigger, 3, 4) / 2 + (BITS(trigger, 3, 4) & 1) * 8);
    if (BITS(trigger, 11, 1)) {
        begin_frame();
        clear_rect(x0, y0, w, h);
    }
}

void gfx_texture_will_change(void) {}

/* Frame skip. The game steps its simulation once per loop iteration, so when
 * a frame costs 83 ms it plays at a fifth speed -- the complaint is slow
 * motion, not a low frame rate. Drawing is 53 of those 83 ms, so on a skipped
 * frame the loop costs only the game's own logic and the simulation advances
 * that much more often. The picture updates less; the game runs closer to
 * real time.
 *
 * It is off by default. Now that game and renderer run side by side, a skipped
 * frame saves less than it costs to look at. On an Old 3DS slowed down to a
 * console's speed in Azahar, skipping when late took the world map from 9.8
 * steps a second to 12.1 (9.8 pictures to 9.2), and menus from 15.1 steps to
 * 19.7 (15.1 pictures to 10.8).
 *
 * In sdmc:/3ds/nsmbw/, a file "frameskip_auto" skips when late: a draw is left
 * out when the clock says we are already past the next step's deadline, one in
 * a row at most. "frameskip" holding N > 1 draws every Nth frame. */
#define SIM_STEP_US 16683             /* one 59.94 Hz simulation step */
#define SKIP_RUN_MAX 1                /* never skip more than this in a row */
int g_gfx_skip_frame;
static int s_skip_n = -1;
static uint32_t s_skip_ctr, s_skip_run;
static uint32_t s_drawn, s_skipped;   /* frames drawn vs simulated only */

/* Scene-aware frame-rate target. The game can only present on a 60 Hz
 * retrace, so the rates available are 60, 30, 20, 15 ... and nothing between.
 * Aim each kind of scene at the step it can realistically hold: a loading
 * screen or menu draws almost nothing and keeps 60; a level sits near 30; the
 * world map draws 11,000 primitives and cannot reach even 20 without help.
 * Where a scene misses its target, geometry is thinned a step at a time until
 * it meets it, and restored when it fits again. Scenes that already hit their
 * target -- which is most of them -- are never touched.
 *
 * Classified on the primitive count before thinning, so the decision does not
 * chase its own tail as the level changes. */
int g_gfx_keep = 16;                  /* primitives kept per 16; 16 = all */
static int s_thin_auto = 1;
static uint32_t s_thin_min = 2000;
uint32_t g_gfx_prims_seen;            /* primitives offered this frame, dropped or not */
static uint32_t s_prims_seen_last;

/* Only rates of 60/n exist on a retrace-locked game, so these are the real
 * rungs: 30 is 2 retraces, 20 is 3, 12 is 5.
 *
 * Scenes are told apart by how much they draw, which is the only signal
 * available this early, and by that measure the title screen and a level
 * look the same -- both a couple of thousand primitives. They therefore
 * share the 30 target; the title settles around 20 of its own accord. */
static uint32_t target_us(uint32_t prims)
{
    if (prims < 1000)  return 33366;  /* loading screens and menus: 30 */
    if (prims < 9000)  return 33366;  /* a level, and the title screen: 30 */
    return 83415;                     /* the world map: 12, drawn in full */
}
static uint64_t s_step_due;

void gfx_present(void)
{
    if (!g_gfx_skip_frame)
        g_gfx_prims_last = s_prims_cur;
    s_prims_cur = 0;
    plat_status(g_gfx_prims_last);
    if (s_skip_n < 0) {
        /* Adaptive by default: this is what keeps the game off slow motion.
         * A step is due every target_us(), and a draw is skipped only when
         * the clock is already past that deadline, never twice running.
         * A scene already meeting its target never skips a frame.
         *
         * This used to blacken the screen. The cause was not the skipping
         * but the present: the EFB-copy path opens a GPU frame before it
         * asks to present, and ending a frame nothing was drawn into swaps
         * an empty buffer to the display. begin_frame() now refuses to open
         * one while a frame is being skipped. */
        s_skip_n = rt_debug_flag("frameskip_auto") ? 0 : rt_debug_num("frameskip", 1);
        /* Off by default: dropping primitives to hit a frame-rate target
         * fragments whatever it touches, and on the world map that cost the
         * castle and left holes in the terrain. Correct pictures win. Put a
         * file "auto_quality" in sdmc:/3ds/nsmbw/ to trade detail for the
         * 60/30/20 targets instead. */
        s_thin_auto = rt_debug_flag("auto_quality");
        /* Below this many primitives a scene is held to be limited by the
         * game's own logic rather than by drawing, and is left alone. It also
         * keeps gameplay out of it: a level is mostly ground the player
         * stands on, and punching holes in that is worse than a lower frame
         * rate. Lower it (sdmc:/3ds/nsmbw/thin_min_prims) to let levels thin
         * towards 30 as well. */
        s_thin_min = (uint32_t)rt_debug_num("thin_min_prims", 2000);
        if (s_skip_n < 0)
            s_skip_n = 0;
    }
    int skipped = g_gfx_skip_frame;
    if (skipped) s_skipped++; else s_drawn++;
    if (!skipped) {
        s_rtt_missed = 0;
        s_drawn_frame = s_frame;
    }
    if (skipped) {
        /* begin_frame() refuses to open a GPU frame while this flag is set,
         * so there is nothing to close and nothing is presented: the display
         * holds the last complete picture. */
        goto frame_done;
    }
    batch_flush();
    begin_frame();
    uint32_t sz = g_gx.bp[BP_EFB_SIZE];
    s_xfb_w = (int)BITS(sz, 0, 10) + 1;
    s_xfb_h = (int)BITS(sz, 10, 10) + 1;
    /* drawn once more, onto the screen's own target, only if it does not have
     * the screen's size: "fine", or the first one after another size */
    int splash = splash_begin(), own = splash || s_fine || s_xfb_w != s_cols || s_xfb_h != s_rows;
    CVert *q = own ? alloc_verts(6) : NULL;
    if (q) {
        /* the target's y is the screen's x from the right */
        static const float white[4] = {1, 1, 1, 1};
        const float s1 = s_map[0].top / RT_SIZE, s0 = s1 - s_xfb_h * s_map[0].ky / RT_SIZE;
        quad(q, -1, -1, 1, 1, -0.5f, s0, 1.0f - s_xfb_w * s_map[0].kx / RT_SIZE, s1, 1, white);
        if (splash)
            for (int i = 0; i < 6; i++) {
                q[i].tc[0][0] = q[i].pos[1] < 0 ? SCREEN_W / 512.0f : 0;
                q[i].tc[0][1] = q[i].pos[0] > 0 ? 1 : 1 - SCREEN_H / 256.0f;
            }
        draw_on(&s_screen->frameBuf);
        simple_env(1);
        C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
        if (!splash)
            C3D_TexBind(0, &s_efb_tex);
        draw_verts(q, 6);
    }
    g_gfx_stage = 9;              /* present */
    gpu_submit(own ? SHOW_SCREEN : SHOW_EFB);
    s_in_frame = 0;
frame_done:
    /* Decide before the next frame's drawing begins: exp_drop() in
     * gx_vertex.c reads the flag for every primitive. */
    if (!skipped)                 /* the game does not draw a skipped one: see frame_skip.c */
        s_prims_seen_last = g_gfx_prims_seen;
    g_gfx_prims_seen = 0;
    if (!skipped) {
        /* Measure only drawn frames: a skipped one says nothing about how
         * long the picture takes to produce. */
        static uint64_t prev_drawn_us;
        uint64_t now_q = plat_time_us();
        if (prev_drawn_us && s_thin_auto) {
            uint32_t took = (uint32_t)(now_q - prev_drawn_us);
            uint32_t want = target_us(s_prims_seen_last);   /* counted before thinning */
            static int grace;
            static uint32_t prev_want;
            if (want != prev_want) {
                /* A different kind of scene. Start it at full detail and let
                 * it find its own level: a heavy transition that could never
                 * hold 30 must not leave the map thinned for a target the
                 * map does not have. */
                prev_want = want;
                g_gfx_keep = 16;
                grace = 0;
            }
            if (took > want && g_gfx_keep > 4 && s_prims_seen_last >= s_thin_min) {
                if (++grace >= 8) { g_gfx_keep--; grace = 0;
                    rt_log("[q] %lu primitives at %lu ms, target %lu ms: keeping %d/16",
                           (unsigned long)s_prims_seen_last, (unsigned long)(took / 1000),
                           (unsigned long)(want / 1000), g_gfx_keep); }
            } else if (g_gfx_keep < 16 &&
                       (uint64_t)took * (g_gfx_keep + 1) / g_gfx_keep < want - want / 25) {
                /* One more sixteenth would still fit: put the geometry back.
                 * Thin as little as the target allows. */
                if (--grace <= -16) { g_gfx_keep++; grace = 0;
                    rt_log("[q] room to spare: keeping %d/16", g_gfx_keep); }
            } else {
                grace = 0;
            }
        }
        prev_drawn_us = now_q;
    }
    s_skip_ctr++;
    if (s_skip_n == 0) {
        uint64_t now = plat_time_us();
        uint32_t step = target_us(s_prims_seen_last);
        static uint64_t prev_any;
        static uint32_t prev_step;
        if (step != prev_step) {        /* different scene: measure it afresh */
            prev_step = step;
            s_dur_drawn = s_dur_skip = 0;
            s_n_drawn = s_n_skip = 0;
        }
        if (prev_any) {
            uint64_t dur = now - prev_any;
            if (skipped) { s_dur_skip += dur; s_n_skip++; }
            else         { s_dur_drawn += dur; s_n_drawn++; }
        }
        prev_any = now;
        if (!s_step_due || now > s_step_due + 40 * (uint64_t)step)
            s_step_due = now;                  /* first step, or hopelessly adrift */
        s_step_due += step;
        int behind = (int64_t)(now - s_step_due) > 0 && !g_gfx_hold;
        /* A copy the game asked for while we were skipping produced an
         * empty texture. Draw the next frame whatever the clock says, so it
         * is filled in rather than left black. */
        /* Once there is evidence, stop skipping in a scene where a skipped
         * frame does not cost much less than a drawn one: the drawing is not
         * what is holding it back. An Old 3DS showed every third picture of
         * the opening to run the game 15% faster. */
        if (behind && s_n_skip >= 4 && s_n_drawn >= 4 &&
            (s_dur_skip / s_n_skip) * 5 > (s_dur_drawn / s_n_drawn) * 3)
            behind = 0;
        if (behind && s_rtt_missed) {
            behind = 0;
            s_rtt_missed = 0;
        }
        if (behind && s_skip_run < SKIP_RUN_MAX) {
            g_gfx_skip_frame = 1;
            s_skip_run++;
        } else {
            g_gfx_skip_frame = 0;
            s_skip_run = 0;
        }
    } else {
        g_gfx_skip_frame = s_skip_n > 1 && (s_skip_ctr % (uint32_t)s_skip_n) != 0;
    }
    if (net_live())
        g_gfx_skip_frame = 0;
    s_frame++;
    g_prof_pic = !(s_frame & 7);
    g_progress++;
    g_gfx_stage = 0;
    /* the same window as the [prof] line, so the counters and the frame rate
     * they explain cover the same frames */
    uint32_t nf = rt_prof_frame();
    if (nf) {
        rt_log("[tl] per frame: %lu GPU draws for %lu primitives (%lu GPU transform, %lu of them lit on the CPU; "
               "CPU transform: %lu color/emboss texgen, %lu other, %lu forced), %.2f mid-frame splits",
               (unsigned long)(s_tl_count[6] / nf),
               (unsigned long)((s_tl_count[0] + s_tl_count[2] + s_tl_count[3] + s_tl_count[4]) / nf),
               (unsigned long)(s_tl_count[0] / nf), (unsigned long)(s_tl_count[1] / nf),
               (unsigned long)(s_tl_count[2] / nf), (unsigned long)(s_tl_count[3] / nf),
               (unsigned long)(s_tl_count[4] / nf), s_tl_count[5] / (double)nf);
        if (s_tl_gentype)
            rt_log("[tl] texgen types that forced the CPU transform:%s%s",
                   (s_tl_gentype & 2) ? " emboss" : "",
                   (s_tl_gentype & 0xC) ? " colour" : "");
        rt_log("[tl] %lu vertices per frame, %lu with an indirect lookup, %lu written directly",
               (unsigned long)(s_tl_verts[0] / nf), (unsigned long)(s_tl_verts[1] / nf),
               (unsigned long)(s_tl_verts[2] / nf));
        rt_log("[models] per frame: %lu drawn with %lu vertices, %lu not kept; %lu built, %lu checked, %lu KiB",
               (unsigned long)(s_mstat[0] / nf), (unsigned long)(s_mstat[1] / nf), (unsigned long)(s_mstat[3] / nf),
               (unsigned long)s_mstat[2], (unsigned long)s_mstat[4], (unsigned long)(s_model_bytes >> 10));
        memset(s_mstat, 0, sizeof s_mstat);
        if (s_drawn + s_skipped) {
            rt_log("[skip] %lu of %lu frames drawn (%lu%%); geometry %d/16",
                   (unsigned long)s_drawn, (unsigned long)(s_drawn + s_skipped),
                   (unsigned long)(s_drawn * 100 / (s_drawn + s_skipped)), g_gfx_keep);
            s_drawn = s_skipped = 0;
        }
        rt_log("[dl] per frame: %lu display list calls, %lu KiB of commands",
               (unsigned long)(g_dl_stats[0] / nf), (unsigned long)(g_dl_stats[1] / nf / 1024));
        if (g_dl_stats[2])
            rt_log("[dl] %lu%% of command bytes unchanged since the previous frame",
                   (unsigned long)(100ull * g_dl_stats[2] / (g_dl_stats[1] ? g_dl_stats[1] : 1)));
        if (g_vtx_stats[0]) {
            uint32_t nv = g_vtx_stats[0];
            rt_log("[vtx] per vertex: %lu.%02lu texgens, %lu.%02lu colour channels, "
                   "%lu.%02lu texcoord attrs, %lu.%02lu other attrs; %lu%% with a normal, "
                   "%lu%% with a direct texmtx (%lu vertices)",
                   (unsigned long)(g_vtx_stats[1] / nv), (unsigned long)(g_vtx_stats[1] * 100 / nv % 100),
                   (unsigned long)(g_vtx_stats[2] / nv), (unsigned long)(g_vtx_stats[2] * 100 / nv % 100),
                   (unsigned long)(g_vtx_stats[3] / nv), (unsigned long)(g_vtx_stats[3] * 100 / nv % 100),
                   (unsigned long)(g_vtx_stats[4] / nv), (unsigned long)(g_vtx_stats[4] * 100 / nv % 100),
                   (unsigned long)(g_vtx_stats[5] * 100 / nv), (unsigned long)(g_vtx_stats[6] * 100 / nv),
                   (unsigned long)(nv / nf));
            rt_log("[fmt] position %lu%% index16; formats u8/s8/u16/s16/f32 -- "
                   "position %lu/%lu/%lu/%lu/%lu, normal %lu/%lu/%lu/%lu/%lu, "
                   "texcoord0 %lu/%lu/%lu/%lu/%lu (of %lu vertices)",
                   (unsigned long)(g_vtx_stats[7] * 100 / nv),
                   (unsigned long)g_vtx_stats[8], (unsigned long)g_vtx_stats[9],
                   (unsigned long)g_vtx_stats[10], (unsigned long)g_vtx_stats[11],
                   (unsigned long)g_vtx_stats[12],
                   (unsigned long)g_vtx_stats[13], (unsigned long)g_vtx_stats[14],
                   (unsigned long)g_vtx_stats[15], (unsigned long)g_vtx_stats[16],
                   (unsigned long)g_vtx_stats[17],
                   (unsigned long)g_vtx_stats[18], (unsigned long)g_vtx_stats[19],
                   (unsigned long)g_vtx_stats[20], (unsigned long)g_vtx_stats[21],
                   (unsigned long)g_vtx_stats[22], (unsigned long)nv);
            rt_log("[idx] %lu%% of indexed vertices share one index across "
                   "position, normal and texcoord",
                   (unsigned long)(g_vtx_stats[23] * 100 / nv));
            memset(g_vtx_stats, 0, sizeof g_vtx_stats);
        }
        memset(g_dl_stats, 0, sizeof g_dl_stats);
        if (g_gx_tl_stats[0])
            rt_log("[tl] CPU transform: %lu primitives per frame, %.2f texgens set up and %.2f computed each",
                   (unsigned long)(g_gx_tl_stats[0] / nf),
                   (double)g_gx_tl_stats[1] / g_gx_tl_stats[0],
                   (double)g_gx_tl_stats[2] / g_gx_tl_stats[0]);
        rt_log("[tl] batch state per frame: looked at %lu times unwritten, %lu with nothing changed that matters, %lu changed; "
               "%lu small ones moved here", (unsigned long)(s_look[0] / nf), (unsigned long)(s_look[1] / nf),
               (unsigned long)(s_look[2] / nf), (unsigned long)(s_apart / nf));
        rt_log("[tl] set up per frame: textures %lu + %lu + %lu one by one, %lu all; combiners %lu, blending %lu, scissor %lu, "
               "texgens %lu, post matrices %lu, projection %lu", (unsigned long)(s_ngroup[0] / nf), (unsigned long)(s_ngroup[1] / nf),
               (unsigned long)(s_ngroup[2] / nf), (unsigned long)(s_ngroup[3] / nf), (unsigned long)(s_ngroup[4] / nf),
               (unsigned long)(s_ngroup[5] / nf), (unsigned long)(s_ngroup[6] / nf), (unsigned long)(s_ngroup[7] / nf),
               (unsigned long)(s_ngroup[8] / nf), (unsigned long)(s_ngroup[9] / nf));
        memset(s_ngroup, 0, sizeof s_ngroup);
        s_apart = 0;
        memset(s_look, 0, sizeof s_look);
        memset(g_gx_tl_stats, 0, sizeof g_gx_tl_stats);
        memset(s_tl_verts, 0, sizeof s_tl_verts);
        struct mallinfo mi = mallinfo();
        static uint64_t gpu_seen;
        uint64_t gpu = (s_gpu_ticks - gpu_seen) * 1000000u / SYSCLOCK_ARM11;
        gpu_seen = s_gpu_ticks;
        rt_log("[gpu] commands of a picture: at most %lu of %lu KiB; cache written back in %.2f ms; "
               "%.2f readings of what was drawn per picture", (unsigned long)(s_cmd_max * 4 >> 10), (unsigned long)(CMD_WORDS * 4 >> 10),
               (double)s_flush_us / nf / 1000.0, (double)s_cpu_views / nf);
        rt_log("[copy] per picture: %.1f made; left out %.1f of nothing, %.1f nobody looks at; coins kept: %.1f shown, "
               "%.1f put in a block", (double)s_copies[0] / nf, (double)s_copies[1] / nf, (double)s_copies[2] / nf,
               (double)s_copies[3] / nf, (double)s_copies[4] / nf);
        memset(s_copies, 0, sizeof s_copies);
        s_cmd_max = s_cpu_views = 0;
        s_flush_us = 0;
        rt_log("[mem] GPU %.1f ms drawing per frame, heap %lu/%lu KiB used, linear free %lu KiB, VRAM free %lu KiB, "
               "GPU textures %lu KiB",
               (double)gpu / nf / 1000.0, (unsigned long)(mi.uordblks >> 10), (unsigned long)(__ctru_heap_size >> 10),
               (unsigned long)(linearSpaceFree() >> 10), (unsigned long)(vramSpaceFree() >> 10),
               (unsigned long)(s_gtex_bytes >> 10));
        gram_log();
        samples_log();
        iso_log();
        memset(s_tl_count, 0, sizeof s_tl_count);
        s_tl_gentype = 0;
    }
    free_retired(0);
    models_retired();
    gx_texture_frame();
}
#endif
