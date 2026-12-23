/* 3DS render backend (citro3d / PICA200).
 *
 * The EFB is a 512x512 RGBA8 render-target texture: EFB pixel (ex, ey) maps to
 * RT pixel (ex*0.75, (528-ey)*0.75), y up. Vertices come transformed from
 * gx_vertex.c and are mapped to that space on the CPU; GX depth d (0 near)
 * becomes z_ndc = d - 1, so the PICA's reversed depth stores 1 - d.
 * A copy to XFB draws the EFB onto the top screen; copies to textures render
 * the EFB region into a GPU texture registered under the destination address.
 * The TEV is translated to the 6 PICA combiner stages (approximate where the
 * PICA has no equivalent). */
#ifdef __3DS__
#include <3ds.h>
#include <citro3d.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include <malloc.h>
#include "runtime.h"
#include "platform.h"
#include "gx_state.h"
#include "vshader_shbin.h"
#include "vshader_tl_shbin.h"

#define EFB_W 640
#define EFB_H 528
#define RT_SIZE 512
/* Pixels the GPU fills per frame. Dropping this was measured three times and
 * is worth nothing: 0.75 (480x396), 0.5 (320x264) and 0.265 (170x140) all ran
 * within noise of each other, because the GPU spends under 1 ms a frame
 * rasterising -- the frame time is CPU work. Keep it at 0.75, where the EFB
 * still covers the 400x240 screen without upscaling. */
#define RT_SCALE 0.75f

/* Slots are CVert-sized; a GPU-transform vertex is a 68-byte TLVert, so it
 * takes ceil(68/56) of them -- 1.21 slots each. The heaviest measured scene
 * draws ~91,600 vertices a frame, which is ~111,200 slots: at 60,000 the
 * buffer filled mid-frame and ensure_space() paid a full GPU sync (one
 * "mid-frame split" per frame in the [tl] line). 120,000 slots hold the whole
 * frame, for 6.7 MB of the ~29 MB of linear memory free at startup. */
#define VBUF_VERTS 120000

typedef struct {
    float pos[4];
    float col[4];
    float tc[3][2];
} CVert;

static DVLB_s *s_dvlb, *s_dvlb_tl;
static shaderProgram_s s_prog, s_prog_tl;
static C3D_AttrInfo s_attr, s_attr_tl;
static int s_cur_prog;            /* 0 passthrough, 1 GPU transform */
static uint32_t s_tl_count[7];    /* primitives per path, mid-frame splits, GPU draws; per 120 frames */
static uint32_t s_tl_verts[2];    /* GPU transform vertices, of them with an indirect lookup */
/* Primitives in the frame just presented. The intro auto-advance in
 * hle_input.c reads it to know when a level is finally on screen: menus and
 * the title draw a few hundred, a course draws twelve thousand. */
uint32_t g_gfx_prims_last;
static uint32_t s_prims_cur;
static void gfx_prim_counted(void) { s_prims_cur++; }
/* batch_matches outcomes: generation fast path, signature compare that matched,
 * signature compare that rejected. The middle one is the cost the generation
 * counters are meant to avoid; the last is a genuine state change. */
static uint32_t s_sig_path[3];
static void batch_flush(void);
static void frag_forget(void);
/* "sub_prof": time the pieces of a GPU draw directly. Per-batch sections run
 * for hundreds of microseconds and there are a couple of hundred a frame, so
 * an SVC either side is affordable here, unlike the write-gather pipe where
 * the timer outweighed the code. Off by default; it still costs a few ms a
 * frame when on, so read its split, not its total. */
static int s_subprof = -1;
static uint64_t s_sub_us[7];
static uint32_t s_sub_n[7];
#define SUB_T0(v) uint64_t v = s_subprof > 0 ? plat_time_us() : 0
#define SUB_ADD(k, v) do { if (s_subprof > 0) { s_sub_us[k] += plat_time_us() - (v); s_sub_n[k]++; } } while (0)

/* GPU transform: vertex layout and uniform locations (vshader_tl.v.pica) */
typedef struct {
    float pos[3];
    u8 col[4];
    u8 mtx[4];                    /* matrix rows: position, texture matrix of units 0-2.
                                   * Bytes, not floats: these are row indices, at most
                                   * TL_IDENTITY (66), and the PICA hands an unsigned-byte
                                   * attribute to the shader as that same whole number --
                                   * it does not normalise, which is why the colour above
                                   * arrives as 0..255. Saves 12 bytes of the 68, and the
                                   * shader needs no change. */
    float src[3][3];              /* texgen source per unit */
} TLVert;

#define TL_IDENTITY 66            /* identity rows after the mirrored matrix memory */

/* A matrix row index on its way into the shader, bounded.
 *
 * The shader reads mtx[a0.x], mtx[a0.x+1] and mtx[a0.x+2], so a start row
 * above TL_IDENTITY runs off the end of the 69-register array. The attribute
 * carrying it is an unnormalised byte, so a stray guest value can be anything
 * up to 255 -- which indexes clean out of the PICA's 96 vertex uniform
 * registers. An emulator backs those with an array and reads whatever is
 * there; on hardware it is undefined. Fall back to the identity, and say so
 * once, because if this ever fires it is worth knowing. */
static u8 tl_row(uint32_t row)
{
    static uint32_t bad;
    if (row > TL_IDENTITY) {
        if (!bad++)
            rt_log("gfx: matrix row %lu out of range (max %d): using the identity",
                   (unsigned long)row, TL_IDENTITY);
        return (u8)TL_IDENTITY;
    }
    return (u8)row;
}


static struct {
    int mtx, post, proj, tcs, b_proj, b_dual, b_norm;
    uint32_t gen[66];             /* xf_row_gen of the matrix row the GPU holds */
    uint8_t valid[66];
} s_tl;

static void use_program(int tl)
{
    if (s_cur_prog == tl)
        return;
    s_cur_prog = tl;
    C3D_BindProgram(tl ? &s_prog_tl : &s_prog);
    C3D_SetAttrInfo(tl ? &s_attr_tl : &s_attr);
}
static C3D_Tex s_efb_tex;
static C3D_RenderTarget *s_efb_rt, *s_screen;
static CVert *s_vbuf;
static uint32_t s_vpos;
/* A heavy frame''+chr(39)+''s ~12,200 primitives average 7.5 vertices each, and a strip of
 * n vertices costs (n-2)*3 indices -- about 2.2 per vertex, so ~200,000 for the
 * ~91,600 vertices of the heaviest measured scene. At 180,000 the index buffer
 * overflowed and ensure_space() split the frame even once the vertex buffer was
 * large enough to hold it; both have to fit or the split stays. 300,000 is
 * 600 KB. */
#define IBUF_INDICES 300000
static u16 *s_ibuf;
static uint32_t s_ipos;
static int s_in_frame;
static uint32_t s_frame;

/* ------------------------------------------------------------- textures */

typedef struct {
    uint32_t key;          /* GXTexture key, or EFB copy destination address */
    int efb_copy;
    uint16_t w, h;         /* GX size */
    C3D_Tex tex;           /* power-of-two GPU texture */
    C3D_RenderTarget *rt;  /* for EFB copies, and textures copies land in */
    uint32_t addr, fmt;    /* guest address and GX format of a decoded texture */
    uint16_t gw, gh;       /* its GX size (w, h can be half of it) */
    uint8_t fx, fy;        /* source texels per texel of tex, from tex_shrink() */
    uint32_t last_use;
    uint32_t read_frame;   /* last frame the CPU fetched it (see cpu_view) */
    int used;
    int next;              /* hash chain, -1 end */
} GpuTex;

#define GPU_TEX_SLOTS 384
static GpuTex s_gtex[GPU_TEX_SLOTS];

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

/* Textures and render targets still referenced by submitted GPU commands
 * (and citro3d refuses to delete a render target inside a frame): freed two
 * frames later, outside a frame. */
typedef struct { C3D_Tex tex; C3D_RenderTarget *rt; uint32_t frame; } Retired;
static Retired s_gretired[GPU_TEX_SLOTS * 2];
static int s_ngretired;

static void free_retired(int all)
{
    int keep = 0;
    for (int i = 0; i < s_ngretired; i++) {
        Retired *r = &s_gretired[i];
        if (all || r->frame + 2 <= s_frame) {
            if (r->rt)
                C3D_RenderTargetDelete(r->rt);
            C3D_TexDelete(&r->tex);
        } else {
            s_gretired[keep++] = *r;
        }
    }
    s_ngretired = keep;
}
static uint32_t s_gtex_bytes;
extern u32 __ctru_heap_size;
#define GPU_TEX_BUDGET (14u << 20)   /* linear memory: ~29 MiB free, 4.8 MiB vertex buffer */

static int pow2(int v)
{
    int p = 8;
    while (p < v && p < 1024)
        p <<= 1;
    return p;
}

static void gtex_free(GpuTex *g)
{
    if (!g->used)
        return;
    ghash_remove(g);
    if (s_ngretired < (int)(sizeof s_gretired / sizeof s_gretired[0])) {
        Retired *r = &s_gretired[s_ngretired++];
        r->tex = g->tex;
        r->rt = g->rt;
        r->frame = s_frame;
    }
    s_gtex_bytes -= g->tex.width * g->tex.height * 4;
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

/* linear RGBA (R first in memory) -> tiled GPU_RGBA8 (A,B,G,R bytes).
 * fx/fy source texels collapse into one destination texel, box filtered. The
 * source is read with the same edge clamp as before, which is what pads a
 * non-power-of-two texture out to its allocated size. */
static void upload_rgba(C3D_Tex *tex, const uint32_t *src, int w, int h, int fx, int fy)
{
    int W = tex->width, H = tex->height;
    uint32_t *dst = (uint32_t *)tex->data;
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
            uint32_t c = (r / n) | (g / n) << 8 | (b / n) << 16 | (a / n) << 24;
            uint32_t idx = ((uint32_t)(y >> 3) * (W >> 3) + (x >> 3)) * 64 + morton8(x & 7, y & 7);
            dst[idx] = __builtin_bswap32(c);
        }
    }
    GSPGPU_FlushDataCache(tex->data, tex->size);
}

static GpuTex *find_efb_copy(uint32_t addr, int w, int h) { return ghash_find(addr, 1, w, h); }

static GpuTex *gpu_texture(int unit)
{
    uint32_t img0 = g_gx.bp[BP_TX_IMAGE0(unit)];
    uint32_t addr = (g_gx.bp[BP_TX_IMAGE3(unit)] & 0xFFFFFF) << 5;
    int w = (int)BITS(img0, 0, 10) + 1, h = (int)BITS(img0, 10, 10) + 1;
    GpuTex *g = find_efb_copy(addr, w, h);
    if (g) {
        g->last_use = s_frame;
        return g;
    }
    const GXTexture *t = gx_get_texture(unit);
    if (!t)
        return NULL;
    g = ghash_find(t->key, 0, t->width, t->height);
    if (g) {
        g->last_use = s_frame;
        return g;
    }
    PROF_BEGIN(up);
    g = gtex_alloc();
    /* pow2() never returns under 8, which is also the smallest tiled texture,
     * so clamp there and take the factor back from the size actually used --
     * a 8x8 asset with shrink 2 stays 8x8 and is uploaded unshrunk. */
    int fw = pow2(t->width), fh = pow2(t->height), sk = tex_shrink();
    int aw = fw / sk, ah = fh / sk;
    if (aw < 8) aw = 8;
    if (ah < 8) ah = 8;
    if (!C3D_TexInit(&g->tex, (u16)aw, (u16)ah, GPU_RGBA8)) {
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
    ghash_insert(g);
    s_gtex_bytes += g->tex.width * g->tex.height * 4;
    upload_rgba(&g->tex, t->rgba, t->width, t->height, fw / aw, fh / ah);
    evict_to_budget();
    PROF_END(up, PROF_TEX);
    return g;
}

/* ---------------------------------------------------------------- frame */

/* GPU-rendered pixels the CPU reads: emulators keep render targets on the
 * host GPU and write them back on a cache invalidate, the console needs it
 * for linear memory */
static void cpu_view(void *data, uint32_t size)
{
    GSPGPU_InvalidateDataCache(data, size);
}

/* The PICA reads vertex and index data straight out of physical memory, while
 * the CPU writes it through a write-back cache. Nothing flushed these two
 * buffers, so on a console the GPU fetched whatever was in RAM beforehand --
 * and for index data that means fetching vertices from wherever the stale
 * indices happen to point. The second frame hung the GPU: C3D_FrameBegin then
 * blocked for ever waiting for a frame that would never finish (the stall
 * report's "graphics stage 1"), so the GX thread stopped draining the command
 * ring, the PE_DONE command in it was never reached, and the guest thread
 * sitting in GXDrawDone was never woken. Every other guest thread was waiting
 * on that one, which is the whole-game freeze.
 *
 * Azahar has no cache to go stale, which is why this only ever appeared on
 * hardware. Textures were already flushed (see upload_texture); these were
 * missed because they are rewritten from scratch every frame.
 *
 * Flushed once per submitted frame, over just the range written, at the point
 * the GPU is actually set loose on it. */
static void flush_vertex_data(void)
{
    if (s_vpos)
        GSPGPU_FlushDataCache(s_vbuf, s_vpos * sizeof(CVert));
    if (s_ipos)
        GSPGPU_FlushDataCache(s_ibuf, s_ipos * sizeof(u16));
}

/* C3D_FrameBegin waits for the GPU to finish the previous frame and it waits
 * for ever. A GPU that stops finishing frames therefore takes the whole game
 * down with it: that is how a graphics fault shows up as a dead console with
 * the stall report blaming "graphics stage 1", and why the guest threads
 * behind it all end up queued on one that never wakes.
 *
 * Waiting with a deadline costs nothing while the GPU is healthy -- it draws
 * a frame in well under a millisecond, so a quarter of a second means wedged,
 * not busy -- and when it is not healthy the guest carries on simulating, the
 * watchdog still fires and the log keeps reporting. A dropped frame is a far
 * smaller thing than a dead machine. */
#define FRAME_BEGIN_TIMEOUT_US 250000

static int frame_begin_bounded(u8 flags)
{
    uint64_t t0 = plat_time_us();
    for (;;) {
        if (C3D_FrameBegin(flags | C3D_FRAME_NONBLOCK))
            return 1;
        if (plat_time_us() - t0 >= FRAME_BEGIN_TIMEOUT_US) {
            static uint32_t said;
            if (said < 10) {
                said++;
                rt_log("gfx: GPU has not finished the previous frame after %d ms (frame %lu): "
                       "dropping this one%s", (int)(FRAME_BEGIN_TIMEOUT_US / 1000),
                       (unsigned long)s_frame, said == 10 ? " (last report)" : "");
            }
            return 0;
        }
        plat_sleep_us(100);
    }
}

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
    g_gfx_stage = 1;              /* waiting for the GPU at frame start */
    PROF_BEGIN(w);
    /* SYNCDRAW blocks until the previous frame has finished drawing and been
     * handed to the display. With nothing drawn at all that wait still costs
     * about 9 ms a frame, which is pure serialisation: the CPU could be
     * running the next frame's game logic instead of standing still. The
     * Dropping it measured 10.5 -> 11.9 fps on the world map and, more than
     * that, held every window at exactly 11.9 where the synced build drifted
     * between 10.4 and 10.7: the wait was pushing frames over a retrace
     * boundary. Checked by screenshot for tearing at full geometry and there
     * is none under the emulator. It is off by default for that reason, but
     * the risk it takes is real -- drawing into a buffer the display may
     * still be reading -- so gx_sync puts the wait back on hardware if it
     * ever shows. */
    static int sync = -1;
    if (sync < 0)
        sync = rt_debug_flag("gx_sync");
    int opened = frame_begin_bounded(sync ? C3D_FRAME_SYNCDRAW : 0);
    PROF_END(w, PROF_GPUWAIT);
    g_gfx_stage = 2;
    if (!opened)
        return;               /* s_in_frame stays 0: nothing draws this frame */

    C3D_FrameDrawOn(s_efb_rt);
    frag_forget();
    s_vpos = 0;
    s_ipos = 0;
    s_in_frame = 1;
}

/* Heavy frames outgrow the command buffer (citro3d panics) or the vertex
 * buffer: submit what we have, wait for the GPU, and continue on the EFB.
 * Only the screen target is shown, so this does not present anything. */
static void ensure_space(uint32_t nverts, uint32_t nidx)
{
    /* C3D_GetCmdBufUsage() reports the previous frame: ask libctru directly */
    u32 *buf, size, offset;
    GPUCMD_GetBuffer(&buf, &size, &offset);
    if (!s_in_frame || (offset < size - size / 4 && s_vpos + nverts <= VBUF_VERTS && s_ipos + nidx <= IBUF_INDICES))
        return;
    batch_flush();
    g_gfx_stage = 3;              /* mid-frame split */
    PROF_BEGIN(w);
    flush_vertex_data();
    C3D_FrameEnd(0);
    int reopened = frame_begin_bounded(0);
    PROF_END(w, PROF_GPUWAIT);
    g_gfx_stage = 4;
    if (!reopened) {
        s_in_frame = 0;       /* the rest of this frame is dropped */
        return;
    }
    s_tl_count[5]++;
    C3D_FrameDrawOn(s_efb_rt);
    frag_forget();
    s_vpos = 0;
    s_ipos = 0;
}

static CVert *alloc_verts(uint32_t n)
{
    if (!s_in_frame)             /* skipped frame: no GPU frame is open */
        return NULL;
    ensure_space(n, 0);
    if (s_vpos + n > VBUF_VERTS)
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
    C3D_Init(C3D_DEFAULT_CMDBUF_SIZE * 8);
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
    static const float identity[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    for (int r = 0; r < 3; r++)
        C3D_FVUnifSet(GPU_VERTEX_SHADER, s_tl.mtx + TL_IDENTITY + r, identity[r][0], identity[r][1],
                      identity[r][2], identity[r][3]);

    rt_log("gfx: linear memory free %lu KiB before buffers", (unsigned long)(linearSpaceFree() >> 10));
    s_vbuf = linearAlloc(sizeof(CVert) * VBUF_VERTS);
    /* tl_write_verts leaves the texgen slots of units no TEV stage samples
     * untouched, so they hold whatever the last primitive in that slot left.
     * That is always a real float once a frame has run; clearing the buffer
     * here keeps the very first frame from interpolating uninitialised bits. */
    if (s_vbuf)
        memset(s_vbuf, 0, sizeof(CVert) * VBUF_VERTS);
    s_ibuf = linearAlloc(sizeof(u16) * IBUF_INDICES);
    if (!s_vbuf || !s_ibuf)
        rt_fatal("gfx: no linear memory for the vertex buffers");

    /* A console has 6 MiB of VRAM in two 3 MiB banks and an allocation cannot
     * span them, so what fits depends on what libctru's framebuffers took
     * first -- and the top screen's double when the 3D slider is up. The
     * three allocations below used to go unchecked: a failed one leaves a
     * texture with no pixels behind it and a render target aimed at nothing,
     * which the GPU does not report, it simply stops finishing frames. The
     * free space is logged either side so a failure says how close it was. */
    rt_log("gfx: VRAM free %lu KiB before the render targets", (unsigned long)(vramSpaceFree() >> 10));
    if (!C3D_TexInitVRAM(&s_efb_tex, RT_SIZE, RT_SIZE, GPU_RGBA8)) {
        rt_log("gfx: no VRAM for the %dx%d EFB texture (%lu KiB free): using linear memory",
               RT_SIZE, RT_SIZE, (unsigned long)(vramSpaceFree() >> 10));
        if (!C3D_TexInit(&s_efb_tex, RT_SIZE, RT_SIZE, GPU_RGBA8))
            rt_fatal("gfx: no memory anywhere for the %dx%d EFB texture", RT_SIZE, RT_SIZE);
    }
    s_efb_rt = C3D_RenderTargetCreateFromTex(&s_efb_tex, GPU_TEXFACE_2D, 0, GPU_RB_DEPTH24_STENCIL8);
    if (!s_efb_rt)
        rt_fatal("gfx: no VRAM for the EFB depth buffer (%lu KiB free, %dx%d needs %lu KiB)",
                 (unsigned long)(vramSpaceFree() >> 10), RT_SIZE, RT_SIZE,
                 (unsigned long)((RT_SIZE * RT_SIZE * 4) >> 10));
    C3D_TexSetFilter(&s_efb_tex, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(&s_efb_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);

    s_screen = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
    if (!s_screen)
        rt_fatal("gfx: no VRAM for the screen render target (%lu KiB free)",
                 (unsigned long)(vramSpaceFree() >> 10));
    C3D_RenderTargetSetOutput(s_screen, GFX_TOP, GFX_LEFT,
                              GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) |
                              GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) |
                              GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB8) | GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO));
    C3D_DepthMap(true, -1.0f, 0.0f);
    rt_log("gfx: VRAM free %lu KiB after the render targets", (unsigned long)(vramSpaceFree() >> 10));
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

/* Fragment ops and the scissor are re-applied for every batch, and each
 * citro3d setter marks its state dirty for the next draw to re-emit, though
 * the GX registers behind them rarely change between batches. The last
 * registers applied are remembered; anything else that sets this state --
 * the EFB copies, the present, every change of render target -- forgets
 * them (frag_forget), so the next batch applies in full. "gx_frag_always"
 * re-applies every time. */
static uint32_t s_frag_key[4], s_scis_key[3];
static int s_frag_valid, s_scis_valid, s_frag_always = -1;
static void frag_forget(void) { s_frag_valid = s_scis_valid = 0; }

static void apply_fragment_ops(void)
{
    uint32_t zm = g_gx.bp[BP_ZMODE], cm = g_gx.bp[BP_CMODE0], gen = g_gx.bp[BP_GENMODE];
    if (s_frag_always < 0)
        s_frag_always = rt_debug_flag("gx_frag_always");
    {
        uint32_t key[4] = {zm, cm, gen & (3u << 14), g_gx.bp[BP_ALPHACOMPARE]};
        if (s_frag_valid && !s_frag_always && !memcmp(key, s_frag_key, sizeof key))
            return;
        memcpy(s_frag_key, key, sizeof key);
        s_frag_valid = 1;
    }
    int mask = 0;
    if (BITS(cm, 3, 1)) mask |= GPU_WRITE_RED | GPU_WRITE_GREEN | GPU_WRITE_BLUE;
    if (BITS(cm, 4, 1)) mask |= GPU_WRITE_ALPHA;
    if (BITS(zm, 0, 1) && BITS(zm, 4, 1)) mask |= GPU_WRITE_DEPTH;
    C3D_DepthTest(BITS(zm, 0, 1), gx_depth_func(BITS(zm, 1, 3)), (GPU_WRITEMASK)mask);

    uint32_t cull = BITS(gen, 14, 2);
    C3D_CullFace(cull == 1 ? GPU_CULL_FRONT_CCW : cull == 2 ? GPU_CULL_BACK_CCW : GPU_CULL_NONE);

    if (BITS(cm, 0, 1)) {
        GPU_BLENDEQUATION eq = BITS(cm, 11, 1) ? GPU_BLEND_REVERSE_SUBTRACT : GPU_BLEND_ADD;
        GPU_BLENDFACTOR sf = BITS(cm, 11, 1) ? GPU_ONE : gx_blend_factor(BITS(cm, 8, 3), 1);
        GPU_BLENDFACTOR df = BITS(cm, 11, 1) ? GPU_ONE : gx_blend_factor(BITS(cm, 5, 3), 0);
        C3D_AlphaBlend(eq, eq, sf, df, sf, df);
    } else {
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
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
    float k;                     /* scale of the matrix product */
    int gw, gh;                  /* indirect texture size */
    const uint32_t *tiled;       /* EFB copy: PICA tiled RGBA8, bottom-up */
    int tw, th;                  /* its power-of-two size */
    const uint32_t *rgba;        /* decoded texture: linear RGBA */
    int dw, dh;                  /* its (maybe halved) size */
    int wrap_s, wrap_t;          /* 0 clamp, 1 repeat, 2 mirror */
    uint64_t key;                /* decoded texture's key; 0: do not cache lookups */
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
} Program;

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
                        int cur, int buffered, In *in)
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
            reg_source(rs_a, (int)sel / 2, 1, cur, buffered, in);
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
        reg_source(rs_a, (int)sel, 1, cur, buffered, in);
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
} Op;

/* reduces d +/- lerp(a,b,c) to at most two PICA ops */
static int plan_channel(In a, In b, In c, In d, int sub, uint32_t bias, Op *ops)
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

    int dz = d.kind == IN_ZERO;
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
        if (d.kind == IN_SRC && d.src == GPU_PREVIOUS && !(c.kind == IN_SRC && c.src == GPU_PREVIOUS) &&
            !(a.kind == IN_SRC && a.src == GPU_PREVIOUS)) {
            /* d is the stage before, which the first of two operations hides
             * from the second. Add the halves of the lerp to it in turn; that
             * also needs only one constant at a time. */
            ops[0].func = GPU_MULTIPLY_ADD;
            ops[0].s[0] = b; ops[0].s[1] = c; ops[0].s[2] = d;
            ops[1].func = GPU_MULTIPLY_ADD;
            ops[1].s[0] = a; ops[1].s[1] = c; ops[1].inv[1] = 1; ops[1].prev_op[2] = 1;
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
    if (lkind == 2 || lkind == 3) {
        ops[0].func = GPU_MODULATE; ops[0].s[0] = L1; ops[0].s[1] = L2; ops[0].inv[1] = lkind == 3;
    } else {
        ops[0].func = GPU_INTERPOLATE; ops[0].s[0] = b; ops[0].s[1] = a; ops[0].s[2] = c;
    }
    ops[1].func = GPU_SUBTRACT; ops[1].s[0] = d; ops[1].prev_op[1] = 1;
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
    int buf_used;                 /* some operand reads it there */
} Consts;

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
        *src = GPU_PREVIOUS_BUFFER, k->buf_used = 1;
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

static void known_constant(In *in, int is_alpha)
{
    if (in->kind != IN_SRC || in->src != GPU_CONSTANT || !in->needs_const)
        return;
    uint32_t bytes = operand_bytes(is_alpha, in->op), v = in->constant & bytes;
    if (v == 0)
        in->kind = IN_ZERO;
    else if (v == bytes)
        in->kind = IN_ONE;
}

/* 1: the first PICA stage reads the buffer color */
static int translate(const DrawSetup *ds, Program *p, int lead)
{
    int early = 0;
    uint32_t gen = g_gx.bp[BP_GENMODE];
    int nstages = (int)BITS(gen, 10, 4) + 1;
    RegState rs_rgb[4], rs_a[4];
    for (int i = 0; i < 4; i++)
        rs_rgb[i].pica_stage = rs_a[i].pica_stage = -1;
    memset(p, 0, sizeof *p);
    if (lead) {                 /* a stage that does nothing */
        C3D_TexEnvInit(&p->env[0]);
        C3D_TexEnvSrc(&p->env[0], C3D_Both, GPU_PRIMARY_COLOR, 0, 0);
        p->n = 1;
    }
    int buffered = -1;          /* PICA stage whose output the buffer holds */
    uint32_t buf_bytes = 0;     /* bytes of the buffer color in use */

    for (int s = 0; s < nstages && p->n < 6; s++) {
        uint32_t tref = g_gx.bp[BP_TREF(s)] >> ((s & 1) * 12);
        uint32_t map = BITS(tref, 0, 3), en = BITS(tref, 6, 1);
        uint32_t cenv = g_gx.bp[BP_TEV_COLOR(s)], aenv = g_gx.bp[BP_TEV_ALPHA(s)];
        uint32_t ksel = g_gx.bp[BP_KSEL(s / 2)] >> ((s & 1) * 10);
        uint32_t kc = BITS(ksel, 4, 5), ka = BITS(ksel, 9, 5);
        int unit = en ? ds->unit[map] : -1;
        int tswap = (int)BITS(aenv, 2, 2), rswap = (int)BITS(aenv, 0, 2);

        /* keep the previous stage's result in the buffer when it is not PREV */
        int cur = p->n;
        if (cur >= 1 && cur <= 4) {
            for (int r = 1; r < 4; r++)
                if (rs_rgb[r].pica_stage == cur - 1 || rs_a[r].pica_stage == cur - 1) {
                    p->buf_mask_rgb |= 1 << (cur - 1);
                    p->buf_mask_a |= 1 << (cur - 1);
                    buffered = cur - 1;
                }
        }

        In ci[4], ai[4];
        uint32_t csel[4] = {BITS(cenv, 12, 4), BITS(cenv, 8, 4), BITS(cenv, 4, 4), BITS(cenv, 0, 4)};
        uint32_t asel[4] = {BITS(aenv, 13, 3), BITS(aenv, 10, 3), BITS(aenv, 7, 3), BITS(aenv, 4, 3)};
        for (int k = 0; k < 4; k++) {
            build_input(0, csel[k], unit, tswap, rswap, kc, ka, rs_rgb, rs_a, cur, buffered, &ci[k]);
            build_input(1, asel[k], unit, tswap, rswap, kc, ka, rs_rgb, rs_a, cur, buffered, &ai[k]);
        }
        Op cop[2], aop[2];
        /* The registers and constants a stage reads are very often plain 0 or 1.
         * Known as such, lerp(0, r, tex) + prev is one operation with one
         * constant; not known, it took two operations and two constants, more
         * than a PICA stage has. */
        for (int k = 0; k < 4; k++) {
            if (!BITS(cenv, 16, 2))
                known_constant(&ci[k], 0);
            if (!BITS(aenv, 16, 2))
                known_constant(&ai[k], 1);
        }
        int nc = plan_channel(ci[0], ci[1], ci[2], ci[3], (int)BITS(cenv, 18, 1), BITS(cenv, 16, 2), cop);
        int na = plan_channel(ai[0], ai[1], ai[2], ai[3], (int)BITS(aenv, 18, 1), BITS(aenv, 16, 2), aop);
        int steps = nc > na ? nc : na;
        if (p->n + steps > 6)
            steps = 6 - p->n;
        for (int k = 0; k < steps; k++) {
            C3D_TexEnv *env = &p->env[p->n];
            C3D_TexEnvInit(env);
            Consts consts = {0, 0, &p->buf_color, &buf_bytes, !p->buf_mask_rgb && !p->buf_mask_a, 0};
            if (k < nc) emit_op(env, &cop[k], 0, &consts);
            else { C3D_TexEnvSrc(env, C3D_RGB, GPU_PREVIOUS, 0, 0); C3D_TexEnvFunc(env, C3D_RGB, GPU_REPLACE); }
            if (k < na) emit_op(env, &aop[k], 1, &consts);
            else { C3D_TexEnvSrc(env, C3D_Alpha, GPU_PREVIOUS, 0, 0); C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE); }
            C3D_TexEnvColor(env, consts.val);
            if (!p->n)
                early = consts.buf_used;
            if (k == steps - 1) {
                static const GPU_TEVSCALE sc_map[4] = {GPU_TEVSCALE_1, GPU_TEVSCALE_2, GPU_TEVSCALE_4, GPU_TEVSCALE_1};
                C3D_TexEnvScale(env, C3D_RGB, sc_map[BITS(cenv, 20, 2)]);
                C3D_TexEnvScale(env, C3D_Alpha, sc_map[BITS(aenv, 20, 2)]);
            }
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
    return early;
}

/* The buffer color set by register is what the second stage on reads: the
 * first one gets black. The skies of the map and of the levels are one stage
 * blending two colors, and the one kept in the buffer was lost. */
static void build_program(const DrawSetup *ds, Program *p)
{
    if (translate(ds, p, 0) && p->n < 6)
        translate(ds, p, 1);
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

static int prog_key(const DrawSetup *ds, uint32_t *k)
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
    /* Only the registers and constants some stage reads: the others change
     * between draws, and with them in the key the translation was redone
     * several times a frame for nothing. */
    uint32_t regs = 0, konsts = 0;
    for (int s = 0; s < nstages; s++) {
        uint32_t c = g_gx.bp[BP_TEV_COLOR(s)], a = g_gx.bp[BP_TEV_ALPHA(s)];
        uint32_t ks = g_gx.bp[BP_KSEL(s / 2)] >> ((s & 1) * 10), kc = BITS(ks, 4, 5), ka = BITS(ks, 9, 5);
        for (int i = 0; i < 16; i += 4)
            if (BITS(c, i, 4) < 8)
                regs |= 1u << (BITS(c, i, 4) >> 1);
        for (int i = 4; i < 16; i += 3)
            if (BITS(a, i, 3) < 4)
                regs |= 1u << BITS(a, i, 3);
        if (kc >= 12)
            konsts |= 1u << (kc & 3);
        if (ka >= 16)
            konsts |= 1u << (ka & 3);
    }
    for (int i = 0; i < 4; i++, n += 4) {
        if (regs >> i & 1)
            memcpy(&k[n], g_gx.tev_reg[i], 16);
        else
            memset(&k[n], 0, 16);
    }
    for (int i = 0; i < 4; i++, n += 4) {
        if (konsts >> i & 1)
            memcpy(&k[n], g_gx.tev_konst[i], 16);
        else
            memset(&k[n], 0, 16);
    }
    return n;
}

/* "tev_dump": log each material the first time it is translated -- the TEV
 * stages as the game set them, what they sample and how many of the PICA's six
 * stages the translation took. */
static void dump_material(const DrawSetup *ds, const Program *p)
{
    static int on = -1;
    if (on < 0)
        on = rt_debug_flag("tev_dump");
    if (!on)
        return;
    uint32_t gen = g_gx.bp[BP_GENMODE];
    int ns = (int)BITS(gen, 10, 4) + 1;
    rt_log("[tev] frame %lu %s: %d stages -> %d, %d units, chans %lu, cc %08lX/%08lX, genmode %06lX zmode %02lX cm %04lX ac %06lX",
           (unsigned long)s_frame, g_gx.xf_regs[XF_PROJECTION + 6] ? "ortho" : "persp", ns, p->n, ds->nunits,
           (unsigned long)(g_gx.xf_regs[XF_NUM_COLORS] & 3), (unsigned long)g_gx.xf_regs[XF_COLOR0_CNTRL],
           (unsigned long)g_gx.xf_regs[XF_ALPHA0_CNTRL], (unsigned long)gen, (unsigned long)g_gx.bp[BP_ZMODE],
           (unsigned long)(g_gx.bp[BP_CMODE0] & 0xFFFF), (unsigned long)g_gx.bp[BP_ALPHACOMPARE]);
    for (int s = 0; s < ns; s++) {
        uint32_t t = g_gx.bp[BP_TREF(s)] >> ((s & 1) * 12), ks = g_gx.bp[BP_KSEL(s / 2)] >> ((s & 1) * 10);
        uint32_t c = g_gx.bp[BP_TEV_COLOR(s)], a = g_gx.bp[BP_TEV_ALPHA(s)];
        rt_log("[tev]  %d: map %lu coord %lu en %lu chan %lu | c %lu,%lu,%lu,%lu op %lu b%lu s%lu d%lu | a %lu,%lu,%lu,%lu op %lu b%lu s%lu d%lu sw %lu%lu | k %02lX %02lX ind %06lX", s,
               (unsigned long)BITS(t, 0, 3), (unsigned long)BITS(t, 3, 3), (unsigned long)BITS(t, 6, 1), (unsigned long)BITS(t, 7, 3),
               (unsigned long)BITS(c, 12, 4), (unsigned long)BITS(c, 8, 4), (unsigned long)BITS(c, 4, 4), (unsigned long)BITS(c, 0, 4),
               (unsigned long)BITS(c, 18, 1), (unsigned long)BITS(c, 16, 2), (unsigned long)BITS(c, 20, 2), (unsigned long)BITS(c, 22, 2),
               (unsigned long)BITS(a, 13, 3), (unsigned long)BITS(a, 10, 3), (unsigned long)BITS(a, 7, 3), (unsigned long)BITS(a, 4, 3),
               (unsigned long)BITS(a, 18, 1), (unsigned long)BITS(a, 16, 2), (unsigned long)BITS(a, 20, 2), (unsigned long)BITS(a, 22, 2),
               (unsigned long)BITS(a, 2, 2), (unsigned long)BITS(a, 0, 2),
               (unsigned long)BITS(ks, 4, 5), (unsigned long)BITS(ks, 9, 5), (unsigned long)(g_gx.bp[0x10 + s] & 0xFFFFFF));
    }
    for (int m = 0; m < 8; m++) {
        if (ds->unit[m] < 0) {
            for (int s = 0; s < ns; s++) {
                uint32_t t = g_gx.bp[BP_TREF(s)] >> ((s & 1) * 12);
                if (BITS(t, 6, 1) && BITS(t, 0, 3) == (uint32_t)m) {
                    rt_log("[tev]  map %d has no unit", m);
                    break;
                }
            }
            continue;
        }
        uint32_t i0 = g_gx.bp[BP_TX_IMAGE0(m)], ad = (g_gx.bp[BP_TX_IMAGE3(m)] & 0xFFFFFF) << 5;
        int w = (int)BITS(i0, 0, 10) + 1, h = (int)BITS(i0, 10, 10) + 1;
        rt_log("[tev]  map %d unit %d: %dx%d fmt %lu at %08lX%s, texgen %08lX", m, ds->unit[m], w, h, (unsigned long)BITS(i0, 20, 4),
               (unsigned long)ad, ghash_find(ad, 1, w, h) ? " (EFB copy)" : "",
               (unsigned long)g_gx.xf_regs[XF_TEXGEN0 + ds->unit_coord[ds->unit[m]]]);
    }
    for (int r = 0; r < 4; r++)
        rt_log("[tev]  r%d %.2f %.2f %.2f %.2f  k%d %.2f %.2f %.2f %.2f", r, g_gx.tev_reg[r][0], g_gx.tev_reg[r][1],
               g_gx.tev_reg[r][2], g_gx.tev_reg[r][3], r, g_gx.tev_konst[r][0], g_gx.tev_konst[r][1],
               g_gx.tev_konst[r][2], g_gx.tev_konst[r][3]);
    rt_log("[tev]  mat %08lX amb %08lX", (unsigned long)g_gx.xf_regs[XF_MATERIAL0], (unsigned long)g_gx.xf_regs[XF_AMBIENT0]);
}

static const Program *cached_program(const DrawSetup *ds)
{
    uint32_t key[96];
    int n = prog_key(ds, key);
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++)
        h = (h ^ key[i]) * 16777619u;
    CachedProg *c = &s_pcache[(h ^ (h >> 16)) % PROG_CACHE];
    if (c->n != n || memcmp(c->key, key, n * sizeof key[0])) {
        memcpy(c->key, key, n * sizeof key[0]);
        c->n = n;
        build_program(ds, &c->prog);
        dump_material(ds, &c->prog);
    }
    return &c->prog;
}

static void apply_program(const Program *p)
{
    for (int i = 0; i < 6; i++) {
        C3D_TexEnv *env = C3D_GetTexEnv(i);
        if (i < p->n) {
            *env = p->env[i];
            C3D_DirtyTexEnv(env);
        } else {
            C3D_TexEnvInit(env);   /* passthrough of previous */
        }
    }
    C3D_TexEnvBufUpdate(C3D_RGB, p->buf_mask_rgb);
    C3D_TexEnvBufUpdate(C3D_Alpha, p->buf_mask_a);
    C3D_TexEnvBufColor(p->buf_color);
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
        if (g->read_frame != s_frame + 1) {
            g->read_frame = s_frame + 1;
            cpu_view(g->tex.data, g->tex.size);
        }
        iu->tiled = (const uint32_t *)g->tex.data;
        iu->tw = g->tex.width;
        iu->th = g->tex.height;
        iu->key = 0;
    } else {
        const GXTexture *t = gx_get_texture(imap);
        if (!t)
            return;
        iu->rgba = t->rgba;
        iu->dw = t->width;
        iu->dh = t->height;
        iu->key = t->key;
    }
    iu->gw = w;
    iu->gh = h;
    iu->icoord = icoord;
    iu->wrap_s = (int)BITS(g_gx.bp[BP_TX_MODE0(imap)], 0, 2);
    iu->wrap_t = (int)BITS(g_gx.bp[BP_TX_MODE0(imap)], 2, 2);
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
    iu->k = 1.0f / 8.0f * ldexpf(1.0f, -iu->shift);
    iu->on = 1;
}

/* indirect texel (x, y) in guest texels, as the (a, b, g) the TEV reads */
static int ind_wrap(int x, int n, int mode)
{
    if (mode == 1 || mode == 2) {
        int m = mode == 2 ? 2 * n : n;
        x %= m;
        if (x < 0)
            x += m;
        return x < n ? x : m - 1 - x;
    }
    return x < 0 ? 0 : x >= n ? n - 1 : x;
}

static void ind_texel(const IndUnit *iu, int x, int y, float out[3])
{
    /* The light maps' coordinates run from 0 to -1 in t and count on repeat:
     * clamped, every lookup read the rim of the sphere, where no light falls. */
    x = ind_wrap(x, iu->gw, iu->wrap_s);
    y = ind_wrap(y, iu->gh, iu->wrap_t);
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

/* the stage's texture coordinate (normalized) from the indirect lookup */
static void ind_coord(const IndUnit *iu, const float *tc, float *s, float *t)
{
    float q = tc[2] != 0 ? tc[2] : 1.0f;
    float x = tc[0] / q / (float)(1 << iu->ss_s) * iu->gw - 0.5f;
    float y = tc[1] / q / (float)(1 << iu->ss_t) * iu->gh - 0.5f;
    float k = iu->k;
    /* The same grid of points reads the same normal map for every light of
     * every light map, only through another matrix: keep what was read. */
    static struct { uint64_t key; float x, y, ic[3]; } s_seen[512];
    uint32_t slot = 0;
    if (iu->key) {
        union { float f; uint32_t u; } hx = {x}, hy = {y};
        slot = ((hx.u * 2654435761u) ^ (hy.u * 2246822519u) ^ (uint32_t)iu->key) >> 7;
        slot = (slot ^ (slot >> 9)) & 511;
        if (s_seen[slot].key == iu->key && s_seen[slot].x == x && s_seen[slot].y == y) {
            const float *v = s_seen[slot].ic;
            *s = (iu->m[0][0] * v[0] + iu->m[0][1] * v[1] + iu->m[0][2] * v[2]) * k * iu->inv_w;
            *t = (iu->m[1][0] * v[0] + iu->m[1][1] * v[1] + iu->m[1][2] * v[2]) * k * iu->inv_h;
            return;
        }
    }
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float fx = x - x0, fy = y - y0, a[3], b[3], c[3], d[3], ic[3];
    ind_texel(iu, x0, y0, a);
    ind_texel(iu, x0 + 1, y0, b);
    ind_texel(iu, x0, y0 + 1, c);
    ind_texel(iu, x0 + 1, y0 + 1, d);
    for (int k = 0; k < 3; k++) {
        ic[k] = (a[k] * (1 - fx) + b[k] * fx) * (1 - fy) + (c[k] * (1 - fx) + d[k] * fx) * fy;
        if (iu->bias & (1 << k))
            ic[k] -= 128.0f;
    }
    if (iu->key) {
        s_seen[slot].key = iu->key;
        s_seen[slot].x = x;
        s_seen[slot].y = y;
        memcpy(s_seen[slot].ic, ic, sizeof ic);
    }
    *s = (iu->m[0][0] * ic[0] + iu->m[0][1] * ic[1] + iu->m[0][2] * ic[2]) * k * iu->inv_w;
    *t = (iu->m[1][0] * ic[0] + iu->m[1][1] * ic[1] + iu->m[1][2] * ic[2]) * k * iu->inv_h;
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

static void setup_textures(DrawSetup *ds, float scale[3][2])
{
    uint32_t gen = g_gx.bp[BP_GENMODE];
    int nstages = (int)BITS(gen, 10, 4) + 1;
    int use_chan[2] = {0, 0};
    for (int i = 0; i < 8; i++)
        ds->unit[i] = -1;
    ds->nunits = 0;
    for (int s = 0; s < nstages; s++) {
        uint32_t tref = g_gx.bp[BP_TREF(s)] >> ((s & 1) * 12);
        uint32_t map = BITS(tref, 0, 3), coord = BITS(tref, 3, 3), en = BITS(tref, 6, 1), chan = BITS(tref, 7, 3);
        if (chan < 2)
            use_chan[chan] = 1;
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
        int map = ds->unit_map[u];
        GpuTex *g = gpu_texture(map);
        if (!g) {
            ds->unit[map] = -1;
            continue;
        }
        uint32_t mode = g_gx.bp[BP_TX_MODE0(map)];
        static const GPU_TEXTURE_WRAP_PARAM wrap[4] = {GPU_CLAMP_TO_EDGE, GPU_REPEAT, GPU_MIRRORED_REPEAT, GPU_REPEAT};
        C3D_TexSetWrap(&g->tex, wrap[BITS(mode, 0, 2)], wrap[BITS(mode, 2, 2)]);
        uint32_t minf = BITS(mode, 5, 3);
        C3D_TexSetFilter(&g->tex, BITS(mode, 4, 1) ? GPU_LINEAR : GPU_NEAREST,
                         (minf == 1 || minf == 3 || minf == 5) ? GPU_LINEAR : GPU_NEAREST);
        C3D_TexBind(u, &g->tex);
        ds->unit_flip[u] = !g->efb_copy;
        scale[u][0] = (float)g->w / (g->fx * g->tex.width);
        scale[u][1] = (float)g->h / (g->fy * g->tex.height);
    }
}

/* viewport mapping, folded per draw: rt = clip * a + w * b */
typedef struct { float ax, bx, ay, by, az, bz; } RtMap;

static void rt_map(RtMap *m)
{
    float wd = gx_xf_float(g_gx.xf_regs[XF_VIEWPORT]), ht = gx_xf_float(g_gx.xf_regs[XF_VIEWPORT + 1]);
    float zr = gx_xf_float(g_gx.xf_regs[XF_VIEWPORT + 2]), xo = gx_xf_float(g_gx.xf_regs[XF_VIEWPORT + 3]);
    float yo = gx_xf_float(g_gx.xf_regs[XF_VIEWPORT + 4]), fz = gx_xf_float(g_gx.xf_regs[XF_VIEWPORT + 5]);
    uint32_t off = g_gx.bp[BP_SCISSOR_OFFSET];
    float ox = (float)(BITS(off, 0, 10) * 2), oy = (float)(BITS(off, 10, 10) * 2);
    const float k = RT_SCALE / (RT_SIZE / 2);
    /* EFB pixel = clip/w * scale + origin; done in homogeneous form */
    m->ax = wd * k;
    m->bx = (xo - ox) * k - 1.0f;
    m->ay = -ht * k;
    m->by = ((float)EFB_H - (yo - oy)) * k - 1.0f;
    m->az = zr / 16777216.0f;
    m->bz = fz / 16777216.0f - 1.0f;
}

static void to_rt(const GXVertex *v, const DrawSetup *ds, const float scale[3][2], const RtMap *m, CVert *o)
{
    float w = v->pos[3];
    o->pos[0] = v->pos[0] * m->ax + w * m->bx;
    o->pos[1] = v->pos[1] * m->ay + w * m->by;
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
    {
        uint32_t key[3] = {tl, br, off};
        if (s_scis_valid && s_frag_always <= 0 && !memcmp(key, s_scis_key, sizeof key))
            return;
        memcpy(s_scis_key, key, sizeof key);
        s_scis_valid = 1;
    }
    int ox = (int)BITS(off, 0, 10) * 2, oy = (int)BITS(off, 10, 10) * 2;
    int x0 = (int)BITS(tl, 12, 11) - ox, y0 = (int)BITS(tl, 0, 11) - oy;
    int x1 = (int)BITS(br, 12, 11) - ox + 1, y1 = (int)BITS(br, 0, 11) - oy + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > EFB_W) x1 = EFB_W;
    if (y1 > EFB_H) y1 = EFB_H;
    u32 left = (u32)(x0 * RT_SCALE), right = (u32)(x1 * RT_SCALE + 0.5f);
    u32 bottom = (u32)((EFB_H - y1) * RT_SCALE), top = (u32)((EFB_H - y0) * RT_SCALE + 0.5f);
    C3D_SetScissor(GPU_SCISSOR_NORMAL, left, bottom, right, top);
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
 * The state signature is everything a draw's GPU state is derived from: the
 * BP registers (minus copy and token registers), the XF registers, the CP
 * matrix indices and, for the GPU transform, the texture and post matrices
 * the texgens use. Position matrix rows are per vertex: a row the open
 * batch uses may not change before it is drawn. */

#define SIG_MAX 560

typedef struct {
    int open, tl;                 /* tl: GPU transform vertices (TLVert) */
    uint32_t sig[SIG_MAX];
    int nsig;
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
    u8 tint[4];                   /* vertex colors are multiplied by this */
    int tinted;                   /* ... unless it is white */
    int reason;                   /* CPU batch: s_tl_count slot of its fallback */
    uint32_t sgen, xgen;          /* g_gx_state_gen / g_gx_xfmem_gen its signature matches */
} Batch;

static Batch s_batch;
static uint32_t s_sig[SIG_MAX];
static int s_nsig_regs, s_nsig;      /* registers only, and with the post matrices */
static uint32_t s_sig_gen = ~0u, s_sig_xgen = ~0u;   /* counters s_sig was taken at */
static int s_fallback = 3;      /* reason of the last CPU fallback */
/* Which texgen types sent a draw to the CPU, bit (type): 1 emboss, 2 and 3
 * colour (channel type - 2). s_tl_count[2] counts those draws but not which
 * kind, and they cost different amounts to put in the shader -- see gx_texgen
 * in gx_vertex.c for what each one actually computes. Reported so the choice
 * is made on a real run rather than guessed. */
static uint32_t s_tl_gentype;

/* Register state a draw's GPU setup is derived from: BP (minus the token and
 * EFB copy registers), the XF registers and the CP matrix indices. */
static int state_sig_regs(uint32_t *k)
{
    int n = 0;
    k[n++] = 0;
    memcpy(&k[n], g_gx.bp, sizeof g_gx.bp);
    memset(&k[n + 0x45], 0, (0x53 - 0x45 + 1) * 4);    /* tokens, EFB copy setup */
    k[n + 0xFE] = 0;                                    /* BP write mask */
    n += 256;
    memcpy(&k[n], g_gx.xf_regs, sizeof g_gx.xf_regs);
    n += (int)(sizeof g_gx.xf_regs / 4);
    k[n++] = g_gx.cp_matidx_a;
    k[n++] = g_gx.cp_matidx_b;
    return n;
}

/* The GPU transform reads the post matrices of its texgens as uniforms, so a
 * change to one ends the batch. */
static int state_sig_post(uint32_t *k)
{
    if (!(g_gx.xf_regs[XF_DUALTEX] & 1))
        return 0;
    uint32_t ngen = g_gx.xf_regs[XF_NUM_TEXGENS] & 15;
    int n = 0;
    for (uint32_t g = 0; g < ngen && g < 8; g++) {
        uint32_t post = BITS(g_gx.xf_regs[XF_POSTMTX0 + g], 0, 6);
        memcpy(&k[n], &g_gx.xf_memf[0x500 + post * 4], 12 * 4);
        n += 12;
    }
    return n;
}

static void current_sig(void)
{
    if (s_sig_gen == g_gx_state_gen && s_sig_xgen == g_gx_xfmem_gen)
        return;
    s_nsig_regs = state_sig_regs(s_sig);
    s_nsig = s_nsig_regs + state_sig_post(s_sig + s_nsig_regs);
    s_sig_gen = g_gx_state_gen;
    s_sig_xgen = g_gx_xfmem_gen;
}

/* The open batch has the current state: nothing it depends on written since it
 * was checked (most primitives), else compare signatures.
 *
 * A CPU transform batch does not depend on XF memory: its matrices are already
 * baked into the vertices that were written, and nothing in its GPU setup
 * (TEV program, fragment ops, scissor, textures) is derived from them. XF
 * memory is where the game writes a matrix per object, so counting it would
 * send nearly every primitive down the slow path for nothing. */
static int batch_matches(int tl)
{
    static int split = -1;
    if (!s_batch.open || s_batch.tl != tl)
        return 0;
    if (split < 0)
        split = !rt_debug_flag("no_sig_split");
    /* "no_sig_split" puts a CPU batch back on the full signature and the XF
     * memory generation, to tell a rendering bug from this optimization */
    int full = tl || !split;
    if (s_batch.sgen == g_gx_state_gen && (!full || s_batch.xgen == g_gx_xfmem_gen)) {
        s_sig_path[0]++;
        return 1;
    }
    current_sig();
    if (full && s_batch.nsig != s_nsig) {
        s_sig_path[2]++;
        return 0;
    }
    if (memcmp(s_batch.sig, s_sig, (size_t)(full ? s_nsig : s_nsig_regs) * 4)) {
        s_sig_path[2]++;
        return 0;
    }
    s_sig_path[1]++;
    s_batch.sgen = g_gx_state_gen;
    s_batch.xgen = g_gx_xfmem_gen;
    return 1;
}

static void batch_flush(void)
{
    if (!s_batch.open)
        return;
    SUB_T0(tf);
    g_gfx_stage = 5;
    s_batch.open = 0;
    use_program(s_batch.tl);
    C3D_BufInfo *bi = C3D_GetBufInfo();
    BufInfo_Init(bi);
    if (s_batch.tl)
        BufInfo_Add(bi, s_batch.vbase, sizeof(TLVert), 6, 0x543210);
    else
        BufInfo_Add(bi, s_batch.vbase, sizeof(CVert), 5, 0x43210);
    C3D_DrawElements(GPU_TRIANGLES, (int)s_batch.nidx, C3D_UNSIGNED_SHORT, s_batch.ibase);
    s_tl_count[6]++;
    SUB_ADD(0, tf);
}

static void batch_open(int tl, uint8_t *vbase, uint32_t nverts, uint32_t slots, u16 *ibase, uint32_t nidx)
{
    current_sig();
    s_batch.open = 1;
    s_batch.tl = tl;
    s_batch.sgen = g_gx_state_gen;
    s_batch.xgen = g_gx_xfmem_gen;
    memcpy(s_batch.sig, s_sig, (size_t)s_nsig * 4);
    s_batch.nsig = s_nsig;
    s_batch.vbase = vbase;
    s_batch.nverts = nverts;
    s_batch.slots = slots;
    s_batch.ibase = ibase;
    s_batch.nidx = nidx;
    s_batch.reason = s_fallback;
    s_fallback = 3;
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
        if (s_batch.open && batch_contiguous() && s_vpos + nverts <= VBUF_VERTS && s_ipos + nidx <= IBUF_INDICES) {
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
    if (s_vpos + nverts > VBUF_VERTS || s_ipos + nidx > IBUF_INDICES)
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

/* citro3d marks a uniform dirty on every set, whatever the value, and the
 * draw call then writes every dirty register to the command buffer. Most of
 * what a batch sets -- the projection, the texture-coordinate scales, the
 * three bool flags per unit -- is what the batch before it set, so the
 * redundant sets were uploads with nothing to upload. Compared against
 * citro3d's own copy, so a program switch, which re-dirties the lot, still
 * sends the right values. "gx_unif_always" sets unconditionally again. */
static int s_unif_always = -1;
static void unif4(int loc, const float *f)
{
    const C3D_FVec *u = &C3D_FVUnif[GPU_VERTEX_SHADER][loc];
    if (s_unif_always <= 0 && u->x == f[0] && u->y == f[1] && u->z == f[2] && u->w == f[3])
        return;
    C3D_FVUnifSet(GPU_VERTEX_SHADER, loc, f[0], f[1], f[2], f[3]);
}

static void bool_unif(int id, int value)
{
    int bit = (C3D_BoolUnifs[GPU_VERTEX_SHADER] >> (id - 0x68)) & 1;
    if (s_unif_always <= 0 && bit == (value != 0))
        return;
    C3D_BoolUnifSet(GPU_VERTEX_SHADER, id, value != 0);
}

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
        r[0][0] = P[0] * m.ax; r[0][2] = P[1] * m.ax - m.bx;
        r[1][1] = P[2] * m.ay; r[1][2] = P[3] * m.ay - m.by;
        r[2][2] = P[4] * m.az - m.bz; r[2][3] = P[5] * m.az;
        r[3][2] = -1.0f;
    } else {
        r[0][0] = P[0] * m.ax; r[0][3] = P[1] * m.ax + m.bx;
        r[1][1] = P[2] * m.ay; r[1][3] = P[3] * m.ay + m.by;
        r[2][2] = P[4] * m.az; r[2][3] = P[5] * m.az + m.bz;
        r[3][3] = 1.0f;
    }
    for (int i = 0; i < 4; i++)
        unif4(s_tl.proj + i, r[i]);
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
        for (uint64_t m = mask[w]; m; m &= m - 1) {
            uint32_t r = (uint32_t)(w * 64 + __builtin_ctzll(m));
            if (!row_stale(r))
                continue;
            s_tl.gen[r] = g_gx.xf_row_gen[r];
            s_tl.valid[r] = 1;
            unif4(s_tl.mtx + (int)r, &g_gx.xf_memf[r * 4]);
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
static int s_tl_fast = -1, s_tl_verify;
static uint32_t s_tl_mismatch, s_tl_checked;

/* the ambient color over the components that came from the vertex */
static void tint_color(const Batch *b, u8 *col)
{
    for (int k = 0; k < 4; k++)
        if (k < 3 ? b->vrgb : b->va)
            col[k] = (u8)((col[k] * b->tint[k] + 127) / 255);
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
    /* Matrix row bytes. Without a per-vertex matrix index every vertex of the
     * primitive carries whatever the CP registers held when it began, so all
     * four bytes are the same throughout and the work below -- four bounds
     * checks and four indexings of texmtx[], for each of 25,788 vertices a
     * frame -- produces one answer 25,788 times. rows_of() already skips past
     * vertex 0 for the same reason. Computed once here; the per-vertex branch
     * is kept for the draws that do carry an index. */
    int const_mtx = !s_mtx_per_vertex && nverts > 0;
    u8 cmtx[4];
    if (const_mtx) {
        cmtx[0] = tl_row(v[0].pnmtx);
        for (int u = 0; u < nu; u++)
            cmtx[1 + u] = b->mode[u] == 1 ? tl_row(v[0].texmtx[b->ds.unit_coord[u]])
                                          : (u8)TL_IDENTITY;
    }
    s_tl_verts[0] += nverts;
    if (b->mode[0] == 2 || b->mode[1] == 2 || b->mode[2] == 2)
        s_tl_verts[1] += nverts;
    /* The common case, decided once for the primitive instead of once per
     * vertex: one matrix for every vertex, no CPU lighting, and each unit
     * either constant or a regular texgen. The general loop below re-tests
     * the colour mode and the matrix mode and switches on the texgen's
     * source row for every vertex of every unit; here the row becomes an
     * offset into the vertex and a component count up front, and the loop
     * only copies. Same bytes out -- "tl_verify" runs both and counts any
     * difference, "tl_general" turns this off. */
    const TLVert *verify = NULL;
    if (s_tl_fast < 0) {
        s_tl_fast = !rt_debug_flag("tl_general");
        s_tl_verify = rt_debug_flag("tl_verify");
    }
    if (s_tl_fast && const_mtx && nu == 3 && !(b->crgb && b->lit && !EXP_CPULIGHT)) {
        int kind[3] = {0, 0, 0}, ok = 1;
        size_t off[3] = {0, 0, 0};
        static const size_t k_rowoff[5] = {
            offsetof(GXRawVertex, pos), offsetof(GXRawVertex, nrm[0]), offsetof(GXRawVertex, col[0]),
            offsetof(GXRawVertex, nrm[1]), offsetof(GXRawVertex, nrm[2])};
        for (int u = 0; u < 3 && ok; u++) {
            if (b->mode[u] == 0)
                continue;                               /* (0, 0, 1) */
            if (b->mode[u] != 1) {
                ok = 0;
                break;
            }
            uint32_t row = rowof[u];
            if (row <= 4) {
                off[u] = k_rowoff[row];
                kind[u] = BITS(b->gen[u], 2, 1) ? 2 : 1;  /* three components, or two and 1 */
            } else if (row <= 12) {
                off[u] = offsetof(GXRawVertex, tex) + (row - 5) * sizeof(float[2]);
                kind[u] = 1;
            }
        }
        if (ok) {
            TLVert *dst = out;
            if (s_tl_verify) {
                static TLVert *scratch;
                static uint32_t cap;
                if (nverts > cap) {
                    cap = nverts + 256;
                    scratch = realloc(scratch, cap * sizeof *scratch);
                }
                dst = scratch;
            }
            const int chan = b->chan, crgb = b->crgb, vrgb = b->vrgb, va = b->va, tinted = b->tinted;
            for (uint32_t i = 0; i < nverts; i++) {
                const GXRawVertex *in = &v[i];
                TLVert *o = &dst[i];
                memcpy(o->pos, in->pos, sizeof o->pos);
                if (!crgb) {
                    o->col[0] = o->col[1] = o->col[2] = o->col[3] = 0;
                } else {
                    const u8 *vc = in->col8[chan];
                    if (vrgb) { o->col[0] = vc[0]; o->col[1] = vc[1]; o->col[2] = vc[2]; }
                    else { o->col[0] = b->mcol[0]; o->col[1] = b->mcol[1]; o->col[2] = b->mcol[2]; }
                    o->col[3] = va ? vc[3] : b->mcol[3];
                    if (tinted)
                        tint_color(b, o->col);
                }
                memcpy(o->mtx, cmtx, 4);
                for (int u = 0; u < 3; u++) {
                    float *d = o->src[u];
                    const float *src = (const float *)((const char *)in + off[u]);
                    if (kind[u] == 0) { d[0] = 0; d[1] = 0; d[2] = 1.0f; }
                    else if (kind[u] == 1) { d[0] = src[0]; d[1] = src[1]; d[2] = 1.0f; }
                    else { d[0] = src[0]; d[1] = src[1]; d[2] = src[2]; }
                }
            }
            if (!s_tl_verify)
                return;
            verify = dst;          /* the general loop below writes out; compared after it */
        }
    }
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
            if (b->tinted)
                tint_color(b, o->col);
        }
        o->mtx[0] = const_mtx ? cmtx[0] : tl_row(in->pnmtx);
        for (int u = 0; u < nu; u++) {
            float *s = o->src[u];
            o->mtx[1 + u] = const_mtx ? cmtx[1 + u]
                          : (b->mode[u] == 1 ? tl_row(in->texmtx[b->ds.unit_coord[u]])
                                             : (u8)TL_IDENTITY);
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
                float tc[3];
                gx_texgen(in, b->ds.ind[u].icoord, tc);
                ind_coord(&b->ds.ind[u], tc, &s[0], &s[1]);
                s[2] = 1.0f;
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
    if (verify) {
        for (uint32_t i = 0; i < nverts; i++) {
            if (memcmp(&verify[i], &out[i], sizeof out[i]))
                s_tl_mismatch++;
            s_tl_checked++;
        }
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
    if (EXP_ROWS) {
        rows[0] = rows[1] = 0;
    } else {
        rows_of(v, nverts, rows);
        if (rows_conflict(rows, s_batch.rows))
            return 0;
    }
    uint32_t slots = tl_slots(s_batch.nverts + nverts) - s_batch.slots;
    ensure_space(slots, nidx);
    if (!s_batch.open || !batch_contiguous() || s_vpos + slots > VBUF_VERTS || s_ipos + nidx > IBUF_INDICES)
        return 0;
    if (!EXP_WRITE)
        tl_write_verts((TLVert *)s_batch.vbase + s_batch.nverts, v, nverts);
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

static int tl_modes(void);
static void tl_uniforms(void);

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
    if (batch_matches(1)) {
        SUB_T0(tapp);
        int appended = tl_append(v, nverts, idx, nidx);
        if (appended)
            SUB_ADD(6, tapp);
        if (appended) {
            s_tl_count[0]++;
            gfx_prim_counted();
            return 1;
        }
    } else if (batch_matches(0)) {
        s_tl_count[s_batch.reason]++;      /* same state: the same reason sends it to the CPU */
        return 0;
    }
    batch_flush();

    SUB_T0(tnew);
    Batch *b = &s_batch;
    if (!tl_modes())
        return 0;

    uint32_t slots = tl_slots(nverts);
    ensure_space(slots, nidx);
    if (s_vpos + slots > VBUF_VERTS || s_ipos + nidx > IBUF_INDICES)
        return 1;
    TLVert *out = (TLVert *)&s_vbuf[s_vpos];
    u16 *ind = &s_ibuf[s_ipos];
    s_vpos += slots;
    s_ipos += nidx;

    SUB_T0(tuni);
    tl_uniforms();
    SUB_ADD(2, tuni);

    SUB_T0(tvw);
    tl_write_verts(out, v, nverts);
    rows_of(v, nverts, b->rows);
    rows_upload(b->rows);
    batch_indices(ind, idx, nidx, 0);
    SUB_ADD(3, tvw);
    SUB_T0(tprog);
    apply_program(cached_program(&b->ds));
    apply_fragment_ops();
    set_scissor();
    batch_open(1, (uint8_t *)out, nverts, slots, ind, nidx);
    SUB_ADD(4, tprog);
    s_tl_count[0]++;
    gfx_prim_counted();
    SUB_ADD(5, tnew);
    return 1;
}

/* Textures, texgen modes and colour source of the current state, into
 * s_batch. 0: some texgen needs the CPU transform. */
static int tl_modes(void)
{
    if (s_subprof < 0)
        s_subprof = rt_debug_flag("sub_prof");
    if (s_unif_always < 0)
        s_unif_always = rt_debug_flag("gx_unif_always");
    Batch *b = &s_batch;
    uint32_t nchan = g_gx.xf_regs[XF_NUM_COLORS] & 3, ngen = g_gx.xf_regs[XF_NUM_TEXGENS] & 15;
    SUB_T0(ttex);
    setup_textures(&b->ds, b->scale);
    SUB_ADD(1, ttex);
    int chan = b->ds.chan;
    uint32_t ccr = g_gx.xf_regs[XF_COLOR0_CNTRL + chan], cca = g_gx.xf_regs[XF_ALPHA0_CNTRL + chan];
    b->lit = (uint32_t)chan < nchan && ((ccr | cca) & 2);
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
            /* gx_texgen() below reads this texgen''+chr(39)+''s raw source, and load_vertex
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

    /* colors: material register or vertex color (unlit) */
    float mat[4];
    unpack_color(g_gx.xf_regs[XF_MATERIAL0 + chan], mat);
    b->chan = chan;
    b->crgb = (uint32_t)chan < nchan;
    b->vrgb = ccr & 1;
    b->va = cca & 1;
    /* Lighting enabled with no light in the mask is only the material times the
     * ambient register, the same for every vertex and every position. The game
     * draws much of a scene that way, and such a list can be retained. */
    b->tinted = 0;
    memset(b->tint, 255, sizeof b->tint);
    if (b->lit) {
        const uint32_t masks = 0xFu << 2 | 0xFu << 11;
        int fixed = (!(ccr & 2) || !(ccr & (masks | 0x40))) && (!(cca & 2) || !(cca & (masks | 0x40)));
        if (fixed) {
            float amb[4];
            unpack_color(g_gx.xf_regs[XF_AMBIENT0 + chan], amb);
            for (int k = 0; k < 4; k++) {
                if (!((k < 3 ? ccr : cca) & 2))
                    continue;
                mat[k] *= amb[k];
                b->tint[k] = to_u8(amb[k]);
                if ((k < 3 ? b->vrgb : b->va) && b->tint[k] != 255)
                    b->tinted = 1;
            }
            b->lit = 0;
        }
    }
    for (int k = 0; k < 4; k++)
        b->mcol[k] = to_u8(mat[k]);
    return 1;
}

static void tl_uniforms(void)
{
    Batch *b = &s_batch;
    int dual = g_gx.xf_regs[XF_DUALTEX] & 1;
    tl_projection();
    for (int u = 0; u < 3; u++) {
        int proj = 0, dl = 0, nrm = 0;
        if (b->mode[u] == 1) {
            proj = (int)BITS(b->gen[u], 1, 1);
            if (dual) {
                uint32_t post = g_gx.xf_regs[XF_POSTMTX0 + b->ds.unit_coord[u]];
                dl = 1;
                nrm = (int)BITS(post, 8, 1);
                for (int r = 0; r < 3; r++)
                    unif4(s_tl.post + u * 3 + r, &g_gx.xf_memf[0x500 + BITS(post, 0, 6) * 4 + r * 4]);
            }
        }
        bool_unif(s_tl.b_proj + u, proj);
        bool_unif(s_tl.b_dual + u, dl);
        bool_unif(s_tl.b_norm + u, nrm);
        int flip = u < b->ds.nunits && b->ds.unit_flip[u];
        float t[4] = {b->scale[u][0], flip ? -b->scale[u][1] : b->scale[u][1], flip ? 1.0f : 0.0f, 0};
        unif4(s_tl.tcs + u, t);
    }
}

/* --------------------------------------------------- retained meshes
 * The GPU half of the retained display lists: gx.c decides which lists to
 * keep and whether a kept one is still what the guest has in memory. Here a
 * list's primitives become one vertex buffer, with the vertices strips share
 * stored once, and one index list per run between matrix loads. */

static TLVert *s_bv;              /* the mesh being built */
static uint32_t s_bnv, s_bvcap;
static u16 *s_bi;
static uint32_t s_bni, s_bicap;
static RLPart *s_bp;
static uint32_t s_bnp, s_bpcap, s_bprims;
static int s_bfail, s_bonemtx;
#define BHASH 0x20000
static uint16_t *s_bhash;         /* vertex number + 1; 0 empty */
uint32_t g_rl_bytes;              /* linear memory held by meshes */

static struct { void *p; uint32_t frame; } s_rl_retired[512];
static int s_rl_nretired;

static void rl_free_retired(void)
{
    int keep = 0;
    for (int i = 0; i < s_rl_nretired; i++) {
        if (s_rl_retired[i].frame + 3 <= s_frame)
            linearFree(s_rl_retired[i].p);
        else
            s_rl_retired[keep++] = s_rl_retired[i];
    }
    s_rl_nretired = keep;
}

/* The GPU may still be reading a mesh drawn this frame or the last. */
void gfx_rl_free(RLMesh *m)
{
    if (m->verts) {
        g_rl_bytes -= m->bytes;
        if (s_rl_nretired < (int)(sizeof s_rl_retired / sizeof s_rl_retired[0])) {
            s_rl_retired[s_rl_nretired].p = m->verts;
            s_rl_retired[s_rl_nretired++].frame = s_frame;
        }                          /* else leaked: 512 in three frames does not happen */
    }
    free(m->parts);
    memset(m, 0, sizeof *m);
}

int gfx_rl_setup(RLFormat *f)
{
    if (gfx_cpu_tl())
        return 0;
    begin_frame();
    if (!s_in_frame)
        return 0;
    batch_flush();
    ensure_space(0, 0);           /* room in the command buffer */
    if (!s_in_frame || !tl_modes())
        return 0;
    const Batch *b = &s_batch;
    if (b->crgb && b->lit)        /* lit on the CPU, with lights that move */
        return 0;
    memset(f, 0, sizeof *f);
    f->nunits = (uint32_t)b->ds.nunits;
    for (int u = 0; u < 3; u++) {
        if (b->mode[u] > 1)
            return 0;
        f->mode[u] = (uint32_t)b->mode[u];
        if (b->mode[u]) {
            f->gen[u] = b->gen[u];
            f->coord[u] = (uint32_t)b->ds.unit_coord[u];
        }
    }
    f->crgb = (uint32_t)b->crgb;
    if (b->crgb) {
        f->chan = (uint32_t)b->chan;
        f->vrgb = (uint32_t)b->vrgb;
        f->va = (uint32_t)b->va;
        if (!b->vrgb)
            f->mcol = b->mcol[0] | (uint32_t)b->mcol[1] << 8 | (uint32_t)b->mcol[2] << 16;
        if (!b->va)
            f->mcol |= (uint32_t)b->mcol[3] << 24;
        if (b->tinted)
            memcpy(&f->tint, b->tint, 4);
    }
    f->matidx_a = g_gx.cp_matidx_a;
    f->matidx_b = g_gx.cp_matidx_b;
    return 1;
}

void gfx_rl_build_begin(void)
{
    if (!s_bhash)
        s_bhash = malloc(BHASH * sizeof *s_bhash);
    if (s_bhash)
        memset(s_bhash, 0, BHASH * sizeof *s_bhash);
    s_bnv = s_bni = s_bnp = s_bprims = 0;
    s_bfail = !s_bhash;
    s_bonemtx = 1;
}

void gfx_rl_build_part(uint32_t cmd_off, uint32_t cmd_len)
{
    if (s_bnp == s_bpcap) {
        RLPart *n = realloc(s_bp, (s_bpcap + 64) * sizeof *s_bp);
        if (!n) { s_bfail = 1; return; }
        s_bp = n;
        s_bpcap += 64;
    }
    RLPart *p = &s_bp[s_bnp++];
    memset(p, 0, sizeof *p);
    p->cmd_off = cmd_off;
    p->cmd_len = cmd_len;
    p->ioff = s_bni;
}

int gfx_rl_build_prim(const GXRawVertex *v, uint32_t nverts, const uint32_t *idx, uint32_t nidx,
                      int mtx_per_vertex)
{
    static TLVert *tmp;
    static u16 *remap;
    static uint32_t cap;
    if (nverts > cap) {
        free(tmp);
        free(remap);
        cap = nverts + 256;
        tmp = malloc(cap * sizeof *tmp);
        remap = malloc(cap * sizeof *remap);
        if (!tmp || !remap) { cap = 0; s_bfail = 1; }
    }
    if (s_bfail || !s_bnp)
        return 0;
    if (s_bnv + nverts > s_bvcap) {
        uint32_t c = s_bnv + nverts + 4096;
        TLVert *n = realloc(s_bv, c * sizeof *s_bv);
        if (!n) { s_bfail = 1; return 0; }
        s_bv = n;
        s_bvcap = c;
    }
    if (s_bni + nidx > s_bicap) {
        uint32_t c = s_bni + nidx + 8192;
        u16 *n = realloc(s_bi, c * sizeof *s_bi);
        if (!n) { s_bfail = 1; return 0; }
        s_bi = n;
        s_bicap = c;
    }
    s_mtx_per_vertex = mtx_per_vertex;
    if (mtx_per_vertex)
        s_bonemtx = 0;
    tl_write_verts(tmp, v, nverts);
    for (uint32_t i = 0; i < nverts; i++) {
        const uint32_t *w = (const uint32_t *)&tmp[i];
        uint32_t h = 2166136261u;
        for (uint32_t k = 0; k < sizeof(TLVert) / 4; k++)
            h = (h ^ w[k]) * 16777619u;
        h ^= h >> 15;
        for (;; h++) {
            uint16_t *slot = &s_bhash[h & (BHASH - 1)];
            if (!*slot) {
                if (s_bnv >= 0xFFFE) { s_bfail = 1; return 0; }
                s_bv[s_bnv] = tmp[i];
                remap[i] = (u16)s_bnv++;
                *slot = (uint16_t)s_bnv;
                break;
            }
            if (!memcmp(&s_bv[*slot - 1], w, sizeof(TLVert))) {
                remap[i] = (u16)(*slot - 1);
                break;
            }
        }
    }
    RLPart *p = &s_bp[s_bnp - 1];
    for (uint32_t i = 0; i + 2 < nidx; i += 3) {
        u16 a = remap[idx[i]], b = remap[idx[i + 1]], c = remap[idx[i + 2]];
        if (a == b || b == c || a == c)
            continue;             /* a strip's stitching: no area, no pixels */
        s_bi[s_bni++] = a;
        s_bi[s_bni++] = b;
        s_bi[s_bni++] = c;
        p->nidx += 3;
    }
    uint64_t rows[2];
    rows_of(v, nverts, rows);
    p->rows[0] |= rows[0];
    p->rows[1] |= rows[1];
    s_bprims++;
    return 1;
}

#define RL_BUDGET  (6u << 20)
#define RL_RESERVE (1536u << 10)   /* linear memory left alone, for textures */

/* 0: failed; -1: no memory, worth trying again once something is freed */
int gfx_rl_build_end(RLMesh *m, const RLFormat *f)
{
    if (s_bfail || !s_bprims)
        return 0;
    uint32_t vb = s_bnv * sizeof(TLVert), bytes = vb + s_bni * sizeof(u16);
    if (!bytes)
        bytes = 4;
    if (g_rl_bytes + bytes > RL_BUDGET || linearSpaceFree() < bytes + RL_RESERVE)
        return -1;
    memset(m, 0, sizeof *m);
    m->verts = linearAlloc(bytes);
    m->parts = malloc(s_bnp * sizeof *m->parts);
    if (!m->verts || !m->parts) {
        if (m->verts) linearFree(m->verts);
        free(m->parts);
        memset(m, 0, sizeof *m);
        return -1;
    }
    memcpy(m->verts, s_bv, vb);
    m->idx = (uint16_t *)((uint8_t *)m->verts + vb);
    memcpy(m->idx, s_bi, s_bni * sizeof(u16));
    memcpy(m->parts, s_bp, s_bnp * sizeof *m->parts);
    GSPGPU_FlushDataCache(m->verts, bytes);
    m->nverts = s_bnv;
    m->bytes = bytes;
    m->nparts = s_bnp;
    m->nprims = s_bprims;
    m->fmt = *f;
    m->one_matrix = s_bonemtx && s_bnp == 1 && !s_bp[0].cmd_len;
    for (int k = 0; k < 3; k++) {
        float lo = s_bnv ? s_bv[0].pos[k] : 0, hi = lo;
        for (uint32_t i = 1; i < s_bnv; i++) {
            float x = s_bv[i].pos[k];
            if (x < lo) lo = x;
            if (x > hi) hi = x;
        }
        m->mid[k] = (lo + hi) * 0.5f;
        m->half[k] = (hi - lo) * 0.5f;
    }
    g_rl_bytes += bytes;
    return 1;
}

/* Is the mesh's bounding box wholly outside the view? Only for a perspective
 * view and a mesh under one matrix. Nothing it holds could reach the screen,
 * so skipping it changes no pixel. */
int gfx_rl_outside(const RLMesh *m)
{
    if (!m->one_matrix || g_gx.xf_regs[XF_PROJECTION + 6] != 0)
        return 0;
    const float *M = &g_gx.xf_memf[BITS(g_gx.cp_matidx_a, 0, 6) * 4];
    float P[4];
    for (int i = 0; i < 4; i++)
        P[i] = gx_xf_float(g_gx.xf_regs[XF_PROJECTION + i]);
    /* inside is >= 0; clip x = P0 x + P1 z, y = P2 y + P3 z, w = -z */
    const float pl[5][3] = {{-P[0], 0, -1 - P[1]}, {P[0], 0, -1 + P[1]},
                            {0, -P[2], -1 - P[3]}, {0, P[2], -1 + P[3]}, {0, 0, -1}};
    for (int i = 0; i < 5; i++) {
        const float *n = pl[i];
        float d = n[0] * M[3] + n[1] * M[7] + n[2] * M[11];
        for (int k = 0; k < 3; k++) {
            float a = n[0] * M[k] + n[1] * M[4 + k] + n[2] * M[8 + k];
            d += a * m->mid[k] + fabsf(a) * m->half[k];
        }
        if (d < 0)
            return 1;
    }
    return 0;
}

/* after gfx_rl_setup, and again if the list loads a matrix a uniform copies */
void gfx_rl_uniforms(void)
{
    tl_uniforms();
}

void gfx_rl_draw_part(const RLMesh *m, const RLPart *p)
{
    if (!p->nidx)
        return;
    ensure_space(0, 0);
    if (!s_in_frame)
        return;
    rows_upload(p->rows);
    use_program(1);
    if (p == m->parts) {
        apply_program(cached_program(&s_batch.ds));
        apply_fragment_ops();
        set_scissor();
    }
    C3D_BufInfo *bi = C3D_GetBufInfo();
    BufInfo_Init(bi);
    BufInfo_Add(bi, m->verts, sizeof(TLVert), 6, 0x543210);
    C3D_DrawElements(GPU_TRIANGLES, (int)p->nidx, C3D_UNSIGNED_SHORT, m->idx + p->ioff);
    s_tl_count[6]++;
}

void gfx_rl_done(const RLMesh *m)
{
    s_prims_cur += m->nprims;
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

static void simple_env(int textured)
{
    C3D_TexEnv *env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, textured ? GPU_TEXTURE0 : GPU_PRIMARY_COLOR, 0, 0);
    C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
    for (int i = 1; i < 6; i++)
        C3D_TexEnvInit(C3D_GetTexEnv(i));
    C3D_TexEnvBufUpdate(C3D_Both, 0);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    frag_forget();
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
    frag_forget();
    C3D_CullFace(GPU_CULL_NONE);
    frag_forget();
    C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 0, 0);
    frag_forget();
}

/* EFB rect -> RT texture coordinates */
static void efb_tc(int ex, int ey, float *s, float *t)
{
    *s = ex * RT_SCALE / RT_SIZE;
    *t = (EFB_H - ey) * RT_SCALE / RT_SIZE;
}

static void patch_textures(GpuTex *src, uint32_t dest, uint32_t copy_fmt);

static int s_rtt_missed;      /* a render-to-texture was wanted while skipping */
/* How long frames take, split by whether they were drawn. Skipping only
 * speeds the game up if a skipped frame is actually cheaper; where a scene
 * is held up by the game's own logic rather than by drawing it is not, and
 * skipping then costs smoothness for nothing. Measured, not assumed. */
static uint64_t s_dur_drawn, s_dur_skip;
static uint32_t s_n_drawn, s_n_skip;



static void copy_to_texture(int x0, int y0, int w, int h, int half, uint32_t copy_fmt)
{
    uint32_t dest = (g_gx.bp[BP_COPY_DEST] & 0xFFFFFF) << 5;
    int tw = half ? w / 2 : w, th = half ? h / 2 : h;
    if (tw < 1 || th < 1)
        return;
    GpuTex *g = find_efb_copy(dest, tw, th);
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
        g->rt = C3D_RenderTargetCreateFromTex(&g->tex, GPU_TEXFACE_2D, 0, -1);
        g->used = 1;
        g->efb_copy = 1;
        g->key = dest;
        g->w = (uint16_t)tw;
        g->h = (uint16_t)th;
        g->fx = g->fy = (uint8_t)sk;
        ghash_insert(g);
        s_gtex_bytes += g->tex.width * g->tex.height * 4;
    }
    g->last_use = s_frame;
    CVert *q = alloc_verts(6);
    if (!q || !g->rt)
        return;
    /* destination: texel row 0 (t = 0) receives the top EFB row */
    float sx0, st0, sx1, st1;
    efb_tc(x0, y0, &sx0, &st0);
    efb_tc(x0 + w, y0 + h, &sx1, &st1);
    float x1n = 2.0f * tw / g->fx / g->tex.width - 1.0f, y1n = 2.0f * th / g->fy / g->tex.height - 1.0f;
    static const float white[4] = {1, 1, 1, 1};
    quad(q, -1, -1, x1n, y1n, -0.5f, sx0, st0, sx1, st1, white);
    C3D_FrameDrawOn(g->rt);
    frag_forget();
    simple_env(1);
    if (copy_fmt >= 7 && copy_fmt <= 10) {
        /* one channel of the EFB, which reads back in all four */
        static const GPU_TEVOP_RGB rgb[4] = {GPU_TEVOP_RGB_SRC_ALPHA, GPU_TEVOP_RGB_SRC_R, GPU_TEVOP_RGB_SRC_G, GPU_TEVOP_RGB_SRC_B};
        static const GPU_TEVOP_A alpha[4] = {GPU_TEVOP_A_SRC_ALPHA, GPU_TEVOP_A_SRC_R, GPU_TEVOP_A_SRC_G, GPU_TEVOP_A_SRC_B};
        C3D_TexEnvOpRgb(C3D_GetTexEnv(0), rgb[copy_fmt - 7], 0, 0);
        C3D_TexEnvOpAlpha(C3D_GetTexEnv(0), alpha[copy_fmt - 7], 0, 0);
    }
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    frag_forget();
    C3D_TexBind(0, &s_efb_tex);
    draw_verts(q, 6);
    C3D_FrameDrawOn(s_efb_rt);
    frag_forget();
    patch_textures(g, dest, copy_fmt);
}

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
static void patch_textures(GpuTex *src, uint32_t dest, uint32_t copy_fmt)
{
    int cbw, cbh, cbytes;
    tex_block(copy_fmt == 7 || copy_fmt == 8 || copy_fmt == 9 || copy_fmt == 10 ? 1 :
              copy_fmt == 11 || copy_fmt == 12 ? 3 : copy_fmt, &cbw, &cbh, &cbytes);
    uint32_t row = (g_gx.bp[BP_COPY_STRIDE] & 0x3FF) * 32;
    if (!row)
        return;
    for (int i = 0; i < GPU_TEX_SLOTS; i++) {
        GpuTex *g = &s_gtex[i];
        if (!g->used || g->efb_copy || !g->gw || g->addr > dest)
            continue;
        int bw, bh, bytes;
        tex_block(g->fmt, &bw, &bh, &bytes);
        uint32_t trow = (uint32_t)((g->gw + bw - 1) / bw) * bytes;
        uint32_t off = dest - g->addr;
        if (off >= trow * ((g->gh + bh - 1) / bh) || trow != row || bw != cbw || bh != cbh || bytes != cbytes)
            continue;
        int x = (int)(off % row / bytes) * bw, y = (int)(off / row) * bh;
        if (x >= g->gw || y >= g->gh)
            continue;
        if (!g->rt && !(g->rt = C3D_RenderTargetCreateFromTex(&g->tex, GPU_TEXFACE_2D, 0, -1)))
            continue;
        CVert *q = alloc_verts(6);
        if (!q)
            return;
        float sx = (float)g->w / (g->fx ? g->fx : 1) / g->gw / g->tex.width;
        float sy = (float)g->h / (g->fy ? g->fy : 1) / g->gh / g->tex.height;
        float x0 = 2.0f * x * sx - 1.0f, x1 = 2.0f * (x + src->w) * sx - 1.0f;
        float ytop = 1.0f - 2.0f * y * sy, ybot = 1.0f - 2.0f * (y + src->h) * sy;
        static const float white[4] = {1, 1, 1, 1};
        quad(q, x0, ybot, x1, ytop, -0.5f, 0, (float)src->h / src->fy / src->tex.height, (float)src->w / src->fx / src->tex.width, 0, white);
        C3D_FrameDrawOn(g->rt);
        frag_forget();
        simple_env(1);
        C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
        frag_forget();
        C3D_TexSetFilter(&src->tex, g->w < g->gw ? GPU_LINEAR : GPU_NEAREST, GPU_NEAREST);
        C3D_TexBind(0, &src->tex);
        draw_verts(q, 6);
    }
    C3D_FrameDrawOn(s_efb_rt);
    frag_forget();
}

static void clear_rect(int x0, int y0, int w, int h)
{
    uint32_t ar = g_gx.bp[BP_CLEAR_AR], gb = g_gx.bp[BP_CLEAR_GB];
    float d = (g_gx.bp[BP_CLEAR_Z] & 0xFFFFFF) / 16777216.0f;
    float col[4] = {(ar & 255) / 255.0f, (gb >> 8) / 255.0f, (gb & 255) / 255.0f, ((ar >> 8) & 255) / 255.0f};
    CVert *q = alloc_verts(6);
    if (!q)
        return;
    float nx0 = x0 * RT_SCALE / (RT_SIZE / 2) - 1, nx1 = (x0 + w) * RT_SCALE / (RT_SIZE / 2) - 1;
    float ny1 = (EFB_H - y0) * RT_SCALE / (RT_SIZE / 2) - 1, ny0 = (EFB_H - y0 - h) * RT_SCALE / (RT_SIZE / 2) - 1;
    quad(q, nx0, ny0, nx1, ny1, d - 1.0f, 0, 0, 0, 0, col);
    simple_env(0);
    uint32_t cm = g_gx.bp[BP_CMODE0];
    int mask = 0;
    if (BITS(cm, 3, 1)) mask |= GPU_WRITE_RED | GPU_WRITE_GREEN | GPU_WRITE_BLUE;
    if (BITS(cm, 4, 1)) mask |= GPU_WRITE_ALPHA;
    if (BITS(g_gx.bp[BP_ZMODE], 4, 1)) mask |= GPU_WRITE_DEPTH;
    C3D_DepthTest(true, GPU_ALWAYS, (GPU_WRITEMASK)mask);
    frag_forget();
    draw_verts(q, 6);
}

void gfx_efb_copy(uint32_t trigger)
{
    batch_flush();
    g_gfx_stage = 8;              /* EFB copy */
    uint32_t tl = g_gx.bp[BP_EFB_TL], sz = g_gx.bp[BP_EFB_SIZE];
    int x0 = (int)BITS(tl, 0, 10), y0 = (int)BITS(tl, 10, 10);
    int w = (int)BITS(sz, 0, 10) + 1, h = (int)BITS(sz, 10, 10) + 1;
    begin_frame();
    if (BITS(trigger, 14, 1))
        gfx_present();
    else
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
 * The default is adaptive, which is the only setting that cannot make things
 * worse: a step is due every 16.683 ms, and a draw is skipped only when the
 * clock says we are already past the next step's deadline. Where the machine
 * keeps up -- menus, lighter levels -- nothing is ever skipped and the game
 * looks exactly as before. Two skips in a row is the limit, so the picture
 * always refreshes at least every third step however far behind we fall.
 * sdmc:/3ds/nsmbw/frameskip overrides: 1 disables skipping entirely, N > 1
 * forces a draw every Nth frame. */
#define SIM_STEP_US 16683             /* one 59.94 Hz simulation step */
#define SKIP_RUN_MAX 2                /* never skip more than this in a row */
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
/* "map_2d": draw no perspective geometry in a scene at or above s_flat_min
 * primitives, leaving only the orthographic quads -- the HUD, the score and
 * the world name. See the init below for why it is scoped by weight. */
static int s_flat;
static uint32_t s_flat_min = 3000;
/* How far the controller may thin. It stopped at 4/16 because below that the
 * map lost its castle, but 4/16 was also chosen against a 12 fps target that
 * it never had to work for. With a 20 fps target it needs the room: 2/16 is
 * sparse, 0/16 is map_2d and leaves nothing, so 2 is the floor and
 * thin_floor moves it. */
static int s_thin_floor = 2;
uint32_t g_gfx_prims_seen;            /* primitives offered this frame, dropped or not */
uint32_t g_gfx_prims_slow;            /* those not drawn from a retained list */
static uint32_t s_prims_seen_last, s_prims_slow_last;
uint32_t g_gfx_prims_offered;         /* s_prims_seen_last, for hle_input.c */

/* Only rates of 60/n exist on a retrace-locked game, so these are the real
 * rungs: 30 is 2 retraces, 20 is 3, 12 is 5.
 *
 * Scenes are told apart by how much they draw, which is the only signal
 * available this early, and by that measure the title screen and a level
 * look the same -- both a couple of thousand primitives. They therefore
 * share the 30 target; the title settles around 20 of its own accord. */
/* The world map's target. It was 83415 us -- 12 fps -- which was the rate the
 * map could hold with all its geometry, and which therefore told the thinning
 * controller it had already won: it never cut anything, because nothing was
 * ever late. With the write-gather pipe batched the guest can carry about 20
 * fps on this scene, so the target is what decides how much geometry has to
 * go, and asking for 12 asks for none. 50 ms is the 20 fps rung; map_target_us
 * moves it. */
static uint32_t s_map_target_us = 50000;

static uint32_t target_us(uint32_t prims)
{
    if (prims < 1000)  return 33366;  /* loading screens and menus: 30 */
    if (prims < 9000)  return 33366;  /* a level, and the title screen: 30 */
    return s_map_target_us;           /* the world map */
}
static uint64_t s_step_due;

/* "show_copies": the textures copied out of the EFB, over the picture. The
 * characters are lit through two of these each, so what is in them decides
 * whether Mario has any colour. */
static void show_copies(void)
{
    static int on = -1;
    if (on < 0)
        on = rt_debug_flag("show_copies");
    if (!on)
        return;
    int n = 0;
    for (int i = 0; i < GPU_TEX_SLOTS && n < 40; i++) {
        GpuTex *g = &s_gtex[i];
        if (!g->used || !g->efb_copy || g->last_use + 4 < s_frame)
            continue;
        CVert *q = alloc_verts(6);
        if (!q)
            return;
        static const float white[4] = {1, 1, 1, 1};
        float x0 = -0.98f + (n % 10) * 0.19f, y0 = 0.75f - (n / 10) * 0.3f, x1 = x0 + 0.17f, y1 = y0 - 0.27f;
        float s1 = (float)g->w / g->fx / g->tex.width, t1 = (float)g->h / g->fy / g->tex.height;
        quad(q, y1, -x0, y0, -x1, -0.5f, 0, 0, s1, t1, white);
        /* the screen is on its side: s runs along NDC y */
        float ss[6] = {0, 0, s1, 0, s1, s1}, ts[6] = {0, t1, t1, 0, t1, 0};
        for (int k = 0; k < 6; k++) {
            q[k].tc[0][0] = ss[k];
            q[k].tc[0][1] = ts[k];
        }
        C3D_TexBind(0, &g->tex);
        draw_verts(q, 6);
        n++;
    }
}

void gfx_present(void)
{
    g_gfx_prims_last = s_prims_cur;
    s_prims_cur = 0;
    plat_status(g_gfx_prims_last);
    if (s_skip_n < 0) {
        /* Adaptive by default: this is what keeps the game off slow motion.
         * A step is due every target_us(), and a draw is skipped only when
         * the clock is already past that deadline, at most twice running.
         * A scene already meeting its target never skips a frame.
         *
         * This used to blacken the screen. The cause was not the skipping
         * but the present: the EFB-copy path opens a GPU frame before it
         * asks to present, and ending a frame nothing was drawn into swaps
         * an empty buffer to the display. begin_frame() now refuses to open
         * one while a frame is being skipped. Set frameskip to 1 to switch
         * the pacing off, or N > 1 to force a draw every Nth frame. */
        s_skip_n = rt_debug_num("frameskip", 0);
        /* On by default now, which reverses the earlier call. It was off
         * because thinning fragments what it touches -- on the world map it
         * cost the castle and left holes in the terrain -- and a correct
         * picture was judged worth more than the rate.
         *
         * What changed is the price. With the write-gather pipe batched the
         * map holds 11.5 frames a second with every one of them drawn, where
         * at full detail it manages 8.4 logical frames of which a third reach
         * the screen: 2.9 fps. Four times the motion is no longer a trade
         * against detail, it is a different order of thing, and a map that
         * updates three times a second is not a correct picture of a game.
         * "full_detail" puts it back. */
        s_thin_auto = !rt_debug_flag("full_detail");
        /* Below this many primitives a scene is held to be limited by the
         * game's own logic rather than by drawing, and is left alone. It also
         * keeps gameplay out of it: a level is mostly ground the player
         * stands on, and punching holes in that is worse than a lower frame
         * rate. Lower it (sdmc:/3ds/nsmbw/thin_min_prims) to let levels thin
         * towards 30 as well. */
        s_thin_min = (uint32_t)rt_debug_num("thin_min_prims", 2000);
        s_map_target_us = (uint32_t)rt_debug_num("map_target_us", 50000);
        s_thin_floor = rt_debug_num("thin_floor", 2);
        if (s_thin_floor < 1) s_thin_floor = 1;   /* 0 would divide by zero below */
        if (s_thin_floor > 15) s_thin_floor = 15;
        /* "gx_keep" pins the sixteenths of 3D geometry drawn and switches the
         * controller off (the whole of it sits under s_thin_auto, including
         * the reset to 16 on a scene change, so nothing puts the value back).
         * 16 is everything; 0 draws no perspective geometry at all, leaving
         * only the orthographic quads -- the HUD, the score and the world
         * name -- over an empty background. 0 is also the bound on what any
         * "draw the map flat" scheme can buy, because exp_drop returns before
         * a vertex is loaded or a draw submitted, so nothing downstream of it
         * can be cheaper. */
        int keep = rt_debug_num("gx_keep", -1);
        if (keep >= 0) {
            g_gfx_keep = keep > 16 ? 16 : keep;
            s_thin_auto = 0;
            rt_log("gfx: 3D geometry pinned at %d/16 (gx_keep)", g_gfx_keep);
        }
        /* rt_debug_num folds a value of 0 into its default -- every other
         * caller reads 0 as "off" -- so keep = 0, the one setting worth
         * naming, cannot be written as a number and gets a flag of its own.
         *
         * Scoped by primitive count rather than applied outright: pinned at
         * 0 everywhere this deletes the perspective geometry of every scene,
         * which on the world map is the map and in a level is the level. The
         * threshold picks out scenes as heavy as the map (3,734 primitives a
         * frame) and leaves menus and loading screens, which already hold
         * their target, untouched. Autoplay has never reached a level, so
         * what a level draws is unmeasured and the number below is set from
         * the map alone; raise map_2d_min if a level turns out to cross it. */
        s_flat = rt_debug_flag("map_2d");
        s_flat_min = (uint32_t)rt_debug_num("map_2d_min", 3000);
        /* Thinning and skipping were each solving the same problem and
         * halving what the other won. Skipping protects the simulation's pace
         * by dropping pictures; thinning protects it by drawing less of each
         * one. Run together on the thinned map, the controller cut geometry
         * to 2/16 and the skipper then showed one frame in three of the
         * result: 15 logical frames a second delivered as 5. With skipping
         * off the same scene draws every frame at 11.5. So whichever is
         * adapting, only one of them does.
         *
         * After s_thin_auto is read, not before: an earlier version tested it
         * on the line above and got the initialiser rather than the setting,
         * so full_detail would have switched thinning off and left skipping
         * off with it. */
        if (s_thin_auto && s_skip_n == 0)
            s_skip_n = 1;                      /* 1: draw every frame */
        if (s_skip_n < 0)
            s_skip_n = 0;
    }
    int skipped = g_gfx_skip_frame;
    if (skipped) s_skipped++; else { s_drawn++; g_frames_drawn++; }
    if (!skipped)
        s_rtt_missed = 0;
    if (skipped) {
        /* begin_frame() refuses to open a GPU frame while this flag is set,
         * so there is nothing to close and nothing is presented: the display
         * holds the last complete picture. */
        goto frame_done;
    }
    batch_flush();
    begin_frame();
    uint32_t sz = g_gx.bp[BP_EFB_SIZE];
    int w = (int)BITS(sz, 0, 10) + 1, h = (int)BITS(sz, 10, 10) + 1;
    CVert *q = alloc_verts(6);
    if (q) {
        float s0, t0, s1, t1;
        efb_tc(0, 0, &s0, &t0);
        efb_tc(w, h, &s1, &t1);
        static const float white[4] = {1, 1, 1, 1};
        /* screen NDC (x right, y up), then the citro3d screen tilt: (x, y) -> (y, -x) */
        float xs[6] = {-1, 1, 1, -1, 1, -1}, ys[6] = {1, 1, -1, 1, -1, -1};
        float ss[6] = {s0, s1, s1, s0, s1, s0}, ts[6] = {t0, t0, t1, t0, t1, t1};
        for (int i = 0; i < 6; i++) {
            q[i].pos[0] = ys[i];
            q[i].pos[1] = -xs[i];
            q[i].pos[2] = -0.5f;
            q[i].pos[3] = 1.0f;
            memcpy(q[i].col, white, sizeof white);
            q[i].tc[0][0] = ss[i];
            q[i].tc[0][1] = ts[i];
            q[i].tc[1][0] = q[i].tc[1][1] = q[i].tc[2][0] = q[i].tc[2][1] = 0;
        }
        C3D_FrameDrawOn(s_screen);
        frag_forget();
        simple_env(1);
        C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
        frag_forget();
        C3D_TexBind(0, &s_efb_tex);
        draw_verts(q, 6);
        show_copies();
    }
    g_gfx_stage = 9;              /* present */
    if (s_in_frame) {
        flush_vertex_data();
        C3D_FrameEnd(0);
        s_in_frame = 0;
    }
frame_done:
    /* Decide before the next frame's drawing begins: exp_drop() in
     * gx_vertex.c reads the flag for every primitive. */
    s_prims_seen_last = g_gfx_prims_offered = g_gfx_prims_seen;
    g_gfx_prims_seen = 0;
    s_prims_slow_last = g_gfx_prims_slow;
    g_gfx_prims_slow = 0;
    /* Decided on the count just finished, so a scene change costs one frame
     * at the wrong setting and no more. */
    if (s_flat) {
        g_gfx_keep = s_prims_seen_last >= s_flat_min ? 0 : 16;
        s_thin_auto = 0;
    }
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
            /* Only primitives that take the ordinary path can be thinned, or
             * are worth it. Where retained lists carry the scene there is
             * nothing left to cut, however late the frame is. */
            if (s_prims_slow_last < s_thin_min && g_gfx_keep < 16) {
                g_gfx_keep = 16;
                grace = 0;
                rt_log("[q] retained lists carry the scene: keeping 16/16");
            }
            if (took > want && g_gfx_keep > s_thin_floor && s_prims_slow_last >= s_thin_min) {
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
            /* Halve both once either side has 64 samples, so the comparison
             * below is a moving average rather than the scene's whole
             * history. Without this the evidence never aged: the thinning
             * controller spends the first seconds of the world map cutting
             * geometry, and the expensive frames from before it had finished
             * outvoted every cheap one after, so the map went on dropping two
             * frames in three long after drawing had stopped being what held
             * it back -- 15 fps of logical frames shown as 5. */
            if (s_n_drawn >= 64 || s_n_skip >= 64) {
                s_dur_drawn /= 2; s_n_drawn /= 2;
                s_dur_skip  /= 2; s_n_skip  /= 2;
            }
        }
        prev_any = now;
        if (!s_step_due || now > s_step_due + 40 * (uint64_t)step)
            s_step_due = now;                  /* first step, or hopelessly adrift */
        s_step_due += step;
        int behind = (int64_t)(now - s_step_due) > 0;
        /* A copy the game asked for while we were skipping produced an
         * empty texture. Draw the next frame whatever the clock says, so it
         * is filled in rather than left black. */
        /* Once there is evidence, stop skipping in a scene where a skipped
         * frame costs nearly as much as a drawn one: the drawing is not what
         * is holding it back, so dropping the picture gains nothing. */
        if (behind && s_n_skip >= 8 && s_n_drawn >= 8 &&
            (s_dur_skip / s_n_skip) * 4 > (s_dur_drawn / s_n_drawn) * 3)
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
    s_frame++;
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
        rt_log("[tl] %lu vertices per frame, %lu with an indirect lookup", (unsigned long)(s_tl_verts[0] / nf),
               (unsigned long)(s_tl_verts[1] / nf));
        if (s_tl_verify > 0) {
            rt_log("[tl] verify: %lu of %lu vertices differ between the fast and general writers",
                   (unsigned long)s_tl_mismatch, (unsigned long)s_tl_checked);
            s_tl_mismatch = s_tl_checked = 0;
        }
        if (s_drawn + s_skipped) {
            rt_log("[skip] %lu of %lu frames drawn (%lu%%); geometry %d/16",
                   (unsigned long)s_drawn, (unsigned long)(s_drawn + s_skipped),
                   (unsigned long)(s_drawn * 100 / (s_drawn + s_skipped)), g_gfx_keep);
            s_drawn = s_skipped = 0;
        }
        gx_rlist_report(nf);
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
        rt_log("[tl] batch state per frame: %lu matched by generation, %lu by comparing "
               "%lu words, %lu real state changes",
               (unsigned long)(s_sig_path[0] / nf), (unsigned long)(s_sig_path[1] / nf),
               (unsigned long)(gfx_cpu_tl() ? s_nsig_regs : s_nsig),
               (unsigned long)(s_sig_path[2] / nf));
        if (s_subprof > 0) {
            static const char *nm[7] = {"draw call", "textures", "uniforms", "vertex write",
                                        "program+frag+scissor", "new batch total", "append"};
            char line[512];
            int o = snprintf(line, sizeof line, "[sub] per frame:");
            for (int k = 0; k < 7; k++)
                o += snprintf(line + o, sizeof line - o, " %s %.1f ms/%lu", nm[k],
                              s_sub_us[k] / 1000.0 / nf, (unsigned long)(s_sub_n[k] / nf));
            rt_log("%s", line);
            extern uint32_t g_tex_stats[4];
            rt_log("[sub] textures per frame: %lu lookups, %lu content hashes over %lu KiB, "
                   "%lu mid-frame invalidations",
                   (unsigned long)(g_tex_stats[0] / nf), (unsigned long)(g_tex_stats[1] / nf),
                   (unsigned long)(g_tex_stats[2] / nf >> 10), (unsigned long)(g_tex_stats[3] / nf));
            memset(g_tex_stats, 0, sizeof g_tex_stats);
            memset(s_sub_us, 0, sizeof s_sub_us);
            memset(s_sub_n, 0, sizeof s_sub_n);
        }
        memset(s_sig_path, 0, sizeof s_sig_path);
        memset(g_gx_tl_stats, 0, sizeof g_gx_tl_stats);
        memset(s_tl_verts, 0, sizeof s_tl_verts);
        struct mallinfo mi = mallinfo();
        rt_log("[mem] GPU %.1f ms drawing per frame, heap %lu/%lu KiB used, linear free %lu KiB, VRAM free %lu KiB, "
               "GPU textures %lu KiB",
               C3D_GetDrawingTime(), (unsigned long)(mi.uordblks >> 10), (unsigned long)(__ctru_heap_size >> 10),
               (unsigned long)(linearSpaceFree() >> 10), (unsigned long)(vramSpaceFree() >> 10),
               (unsigned long)(s_gtex_bytes >> 10));
        memset(s_tl_count, 0, sizeof s_tl_count);
        s_tl_gentype = 0;
    }
    free_retired(0);
    rl_free_retired();
    gx_texture_frame();
}
#endif
