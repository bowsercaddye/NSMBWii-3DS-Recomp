/* Property test for the "needed outputs" optimization in gx_vertex.c.
 *
 * transform() skips the texgens and the color channel a draw is not sampled
 * with (gfx_cpu_need reports them). For that to be safe, every output the
 * backend does read must come out exactly as the full transform produced it.
 * This drives the real transform() over randomized GX state and vertices,
 * once with the need mask and once with everything enabled, and compares.
 *
 * It includes gx_vertex.c to reach its static functions, so build it as:
 *
 *   gcc -O2 -std=gnu11 -D__3DS__ -I runtime/include -I runtime/src \
 *       tools/test_transform.c -o /tmp/test_transform -lm && /tmp/test_transform
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "runtime.h"
#include "gx_state.h"

/* ---- stubs for what gx_vertex.c calls under __3DS__ ---- */
uint64_t plat_time_us(void) { return 0; }
uint64_t g_prof_us[PROF_SLOTS];
uint32_t g_prof_tick;
int rt_debug_flag(const char *n) { (void)n; return 0; }
int gfx_cpu_tl(void) { return 1; }
void rt_log(const char *f, ...) { (void)f; }
void rt_fatal(const char *f, ...) { (void)f; exit(2); }
uintptr_t g_membias[65536];
static uint32_t g_need_tex, g_need_chan;

GXState g_gx;
uint32_t g_gx_state_gen, g_gx_xfmem_gen;
void gfx_cpu_need(GXCpuNeed *need) { need->tex = g_need_tex; need->chan = g_need_chan; }
int gfx_draw_raw(const GXRawVertex *v, uint32_t n, const uint32_t *i, uint32_t ni, int t)
{ (void)v; (void)n; (void)i; (void)ni; (void)t; return 0; }
void gfx_draw_indexed(const GXVertex *v, uint32_t n, const uint32_t *i, uint32_t ni)
{ (void)v; (void)n; (void)i; (void)ni; }

#include "gx_vertex.c"

/* The lighting routine exactly as it was before it was split into a shared
 * per-light factor and a combined colour+alpha pass. transform() must still
 * produce what this produces, whichever path it takes. */
static void light_channel_ref(const ChanComp *c, const float *vcol, const float *pos, const float *nrm, int alpha, float *out)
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
        acc[0] += k * l->col[0];
        acc[1] += k * l->col[1];
        acc[2] += k * l->col[2];
        acc[3] += k * l->col[3];
    }
    if (alpha) out[3] = mat[3] * clamp01(acc[3]);
    else for (int i = 0; i < 3; i++) out[i] = mat[i] * clamp01(acc[i]);
}


/* ---- randomized GX state ---- */
static uint32_t rs = 123456789;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
static float rndf(void) { return (float)((int32_t)rnd() % 2000) / 97.0f; }

static void randomize_state(void)
{
    for (uint32_t i = 0; i < 0x1000; i++) {
        float f = rndf();
        memcpy(&g_gx.xf_mem[i], &f, 4);
        g_gx.xf_memf[i] = f;
    }
    for (int i = 0; i < 6; i++) {
        float f = rndf();
        memcpy(&g_gx.xf_regs[XF_PROJECTION + i], &f, 4);
    }
    g_gx.xf_regs[XF_PROJECTION + 6] = rnd() & 1;
    g_gx.xf_regs[XF_NUM_COLORS] = rnd() % 3;
    g_gx.xf_regs[XF_NUM_TEXGENS] = rnd() % 9;
    g_gx.xf_regs[XF_DUALTEX] = rnd() & 1;
    for (int i = 0; i < 2; i++) {
        g_gx.xf_regs[XF_AMBIENT0 + i] = rnd();
        g_gx.xf_regs[XF_MATERIAL0 + i] = rnd();
        g_gx.xf_regs[XF_COLOR0_CNTRL + i] = rnd() & 0x7FFF;
        /* half the time give the alpha component the same lights and functions
         * as the colour component, which is how the game usually sets a channel
         * up and is the case transform() takes in one pass */
        g_gx.xf_regs[XF_ALPHA0_CNTRL + i] = (rnd() & 1) ? g_gx.xf_regs[XF_COLOR0_CNTRL + i]
                                                        : (rnd() & 0x7FFF);
    }
    for (int i = 0; i < 8; i++) {
        /* texgen: keep the type field in range, any source row */
        uint32_t type = rnd() % 4, row = rnd() % 13, emboss_src = rnd() % 8;
        g_gx.xf_regs[XF_TEXGEN0 + i] = (rnd() & 1) << 1 | (rnd() & 1) << 2 |
                                       type << 4 | row << 7 | emboss_src << 12;
        g_gx.xf_regs[XF_POSTMTX0 + i] = (rnd() % 64) | (rnd() & 1) << 8;
    }
    g_gx.cp_matidx_a = rnd();
    g_gx.cp_matidx_b = rnd();
}

int main(void)
{
    static uint8_t mem[0x10000];
    for (int i = 0; i < 65536; i++)
        g_membias[i] = (uintptr_t)mem - ((uintptr_t)i << 16);

    long poison_fields = 0;
    long checked = 0, skipped_outputs = 0, proved_skipped = 0, expansions = 0,
         lit_checked = 0, combined_path = 0, chan_checked = 0;
    for (int iter = 0; iter < 200000; iter++) {
        randomize_state();
        g_gx_state_gen++;
        g_gx_xfmem_gen++;
        g_gx_vtx_dirty = 1;

        g_need_tex = rnd() & 0xFF;
        g_need_chan = 1u << (rnd() & 1);

        /* a vertex with every source populated */
        RawVertex raw;
        memset(&raw, 0, sizeof raw);
        raw.pnmtx = rnd() % 64;
        for (int k = 0; k < 8; k++)
            raw.texmtx[k] = rnd() % 64;
        for (int k = 0; k < 3; k++) raw.pos[k] = rndf();
        for (int a = 0; a < 3; a++) for (int k = 0; k < 3; k++) raw.nrm[a][k] = rndf();
        for (int a = 0; a < 2; a++) {
            for (int k = 0; k < 4; k++) raw.col[a][k] = rndf();
            for (int k = 0; k < 4; k++) raw.col8[a][k] = (uint8_t)rnd();
        }
        for (int a = 0; a < 8; a++) for (int k = 0; k < 2; k++) raw.tex[a][k] = rndf();

        draw_setup(0);
        prep_lights_cached();

        GXVertex full, masked;
        memset(&full, 0xAA, sizeof full);
        memset(&masked, 0x55, sizeof masked);

        set_need(0xFF, 3);
        transform(&raw, &full);

        /* gx_chan_color must be the same channel colour transform() writes:
         * the GPU transform path feeds a colour texgen's coordinate from it,
         * so any difference is a rendering difference on that path. */
        for (int ch = 0; ch < 2; ch++) {
            float c[4];
            memset(c, 0x5A, sizeof c);
            gx_chan_color(&raw, ch, c);
            if (memcmp(c, full.color[ch], sizeof c)) {
                printf("iter %d: gx_chan_color(%d) %g %g %g %g != transform %g %g %g %g\n",
                       iter, ch, c[0], c[1], c[2], c[3], full.color[ch][0],
                       full.color[ch][1], full.color[ch][2], full.color[ch][3]);
                return 1;
            }
            chan_checked++;
        }

        set_need(g_need_tex, g_need_chan);
        /* the set after expansion: a requested texgen can pull in another one
         * (emboss) or a color channel (color texgen), and those are computed
         * too, so they are not expected to be cleared */
        uint32_t expanded_tex = s_need_tex, expanded_chan = s_need_chan;
        transform(&raw, &masked);
        if ((g_need_tex & ~expanded_tex) || (g_need_chan & ~expanded_chan)) {
            printf("iter %d: expansion dropped a requested output\n", iter);
            return 1;
        }
        expansions += __builtin_popcount(expanded_tex & ~g_need_tex) +
                      __builtin_popcount(expanded_chan & ~g_need_chan);

        if (memcmp(full.pos, masked.pos, sizeof full.pos)) {
            printf("iter %d: position differs\n", iter);
            return 1;
        }
        /* the colour of a needed channel, against light_channel itself: the
         * unlit case is taken inline in transform() and must agree with the
         * function it replaced */
        for (int ch = 0; ch < 2; ch++) {
            if (!((expanded_chan >> ch) & 1) || ch >= s_xp.nchan)
                continue;
            float p4[4] = {raw.pos[0], raw.pos[1], raw.pos[2], 1.0f}, view[3], nrm[3] = {0, 0, 0};
            mul34(raw.pnmtx * 4, p4, view);
            if (s_xp.need_normal) {
                mul33n(raw.pnmtx, raw.nrm[0], nrm);
                normalize3(nrm);
            }
            float ref[4];
            memset(ref, 0, sizeof ref);
            light_channel_ref(&s_comp[ch][0], raw.col[ch], view, nrm, 0, ref);
            light_channel_ref(&s_comp[ch][1], raw.col[ch], view, nrm, 1, ref);
            if (memcmp(ref, masked.color[ch], sizeof ref)) {
                printf("iter %d: channel %d disagrees with light_channel: "
                       "%g %g %g %g vs %g %g %g %g\n", iter, ch,
                       ref[0], ref[1], ref[2], ref[3], masked.color[ch][0],
                       masked.color[ch][1], masked.color[ch][2], masked.color[ch][3]);
                return 1;
            }
            lit_checked++;
            if (s_comp_alike[ch] && s_comp[ch][0].lit)
                combined_path++;
        }
        for (int ch = 0; ch < 2; ch++) {
            if (!((g_need_chan >> ch) & 1)) { skipped_outputs++; continue; }
            if (memcmp(full.color[ch], masked.color[ch], sizeof full.color[ch])) {
                printf("iter %d: color channel %d differs\n", iter, ch);
                return 1;
            }
            checked++;
        }
        for (int i = 0; i < 8; i++) {
            if (!((g_need_tex >> i) & 1)) {
                skipped_outputs++;
                /* not asked for: it must have been left at the cleared value,
                 * and the full transform usually computed something else --
                 * that difference is what proves the mask is doing anything */
                if ((expanded_tex >> i) & 1)
                    continue;              /* pulled in by the expansion */
                if (masked.tex[i][0] != 0 || masked.tex[i][1] != 0 || masked.tex[i][2] != 1) {
                    printf("iter %d: unrequested texgen %d was not cleared\n", iter, i);
                    return 1;
                }
                if (memcmp(full.tex[i], masked.tex[i], sizeof full.tex[i]))
                    proved_skipped++;
                continue;
            }
            if (memcmp(full.tex[i], masked.tex[i], sizeof full.tex[i])) {
                printf("iter %d: texgen %d differs: full %g %g %g masked %g %g %g\n", iter, i,
                       full.tex[i][0], full.tex[i][1], full.tex[i][2],
                       masked.tex[i][0], masked.tex[i][1], masked.tex[i][2]);
                return 1;
            }
            checked++;
        }

        /* The second claim: load_vertex only fills in what transform() reads,
         * namely s_xp.src_tex / s_xp.src_nrm / texmtx[0..ngen). Poison every
         * raw field outside that set -- which is what a narrowed load leaves
         * stale -- and the full transform must come out bit-identical. */
        RawVertex poison = raw;
        int poisoned = 0;
        for (int i = 0; i < 8; i++) {
            if ((s_xp.src_tex >> i) & 1) continue;
            poison.tex[i][0] = -1234.5f; poison.tex[i][1] = 9876.5f;
            poisoned++;
        }
        if (!s_xp.src_nrm) {
            for (int a = 0; a < 3; a++) for (int k = 0; k < 3; k++) poison.nrm[a][k] = -4321.5f;
            poisoned++;
        }
        for (int i = s_xp.ngen; i < 8; i++) {
            poison.texmtx[i] = (uint32_t)(rnd() & 63);
            poisoned++;
        }
        set_need(0xFF, 3);
        GXVertex poisoned_out;
        memset(&poisoned_out, 0x33, sizeof poisoned_out);
        transform(&poison, &poisoned_out);
        if (memcmp(&poisoned_out, &full, sizeof full)) {
            printf("iter %d: transform read a raw field the narrowed loader "
                   "does not fill (src_tex %02lx src_nrm %d ngen %d)\n", iter,
                   (unsigned long)s_xp.src_tex, s_xp.src_nrm, s_xp.ngen);
            return 1;
        }
        poison_fields += poisoned;
    }
    printf("OK: %ld needed outputs bit-identical, %ld skipped, of which %ld\n"
           "    provably would have been computed before (the mask is active);\n"
           "    %ld outputs pulled back in by the dependency expansion;\n"
           "    %ld channel colours agree with the original light_channel,\n"
           "    %ld of them computed by the combined colour+alpha pass,\n"
           "    %ld raw fields poisoned without changing a transform output\n"
           "    (so the narrowed vertex loader may leave them unwritten),\n"
           "    %ld gx_chan_color results identical to transform's channel\n",
           checked, skipped_outputs, proved_skipped, expansions, lit_checked, combined_path,
           poison_fields, chan_checked);
    if (poison_fields < 100000) {
        printf("FAIL: barely any raw field was poisoned; the narrowing is untested\n");
        return 1;
    }
    if (combined_path < 1000) {
        printf("FAIL: the combined lighting pass was barely exercised\n");
        return 1;
    }
    if (proved_skipped < 1000) {
        printf("FAIL: the mask barely skipped anything; the test is not exercising it\n");
        return 1;
    }
    return 0;
}
