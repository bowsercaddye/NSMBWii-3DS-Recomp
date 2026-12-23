/* The sound library's two bus effects (AXFX reverb and delay), in C.
 *
 * The recompiled originals work through every sample in double precision,
 * rounding to single after each operation and swapping the bytes of every
 * value they keep: half of all processor time with the sound on. These do the
 * same arithmetic in single precision, one channel at a time.
 *
 * The delay lines are the effect's own: nothing but the effect reads them, and
 * the game only ever clears them to zero. So they are kept in our byte order.
 * Everything else in the effect's record stays as the game wrote it. */
#include "runtime.h"

#define N 96                      /* samples in a block */

static float *line(uint32_t a) { return (float *)host_ptr(a); }

static inline uint32_t step(uint32_t pos, uint32_t len) { return ++pos < len ? pos : 0; }

static uint32_t advance(uint32_t pos, uint32_t len, uint32_t n)
{
    while (n--)
        pos = step(pos, len);
    return pos;
}

static inline void put_int(uint32_t *out, int i, float v) { out[i] = bswap32((uint32_t)(int32_t)v); }

static float s_k_undamp, s_k_late, s_k_cross;    /* the original's constants */

void aud_reverb(const uint32_t buf[3], uint32_t fx)
{
    uint32_t off = ld32(fx + 268);
    if (off) {
        st32(fx + 268, off & ~2u);
        return;
    }
    static float wet[3][N];
    uint32_t in2 = ld32(fx + 312), out2 = ld32(fx + 316);
    float damp = ldf32(fx + 264), undamp = s_k_undamp - damp;
    float ap = ldf32(fx + 248);
    float late = s_k_late * (float)ldf32(fx + 308);
    float cross = s_k_cross * (float)ldf32(fx + 300);
    uint32_t early_len = ld32(fx + 24), pre_len = ld32(fx + 60);
    float e0 = ldf32(fx + 32), e1 = ldf32(fx + 36), e2 = ldf32(fx + 40);
    uint32_t cl0 = ld32(fx + 116), cl1 = ld32(fx + 120), cl2 = ld32(fx + 124);
    float g0 = ldf32(fx + 140), g1 = ldf32(fx + 144), g2 = ldf32(fx + 148);
    uint32_t al0 = ld32(fx + 184), al1 = ld32(fx + 188);

    for (uint32_t ch = 0; ch < 3; ch++) {
        const uint32_t *in = (const uint32_t *)host_ptr(buf[ch]);
        const uint32_t *add = in2 ? (const uint32_t *)host_ptr(ld32(in2 + ch * 4)) : NULL;
        float *early = line(ld32(fx + ch * 4));
        float *pre = pre_len ? line(ld32(fx + 44 + ch * 4)) : NULL;
        float *c0 = line(ld32(fx + 68 + ch * 12)), *c1 = line(ld32(fx + 72 + ch * 12)),
              *c2 = line(ld32(fx + 76 + ch * 12));
        float *a0 = line(ld32(fx + 152 + ch * 8)), *a1 = line(ld32(fx + 156 + ch * 8));
        float *a2 = line(ld32(fx + 200 + ch * 4));
        uint32_t ep0 = ld32(fx + 12), ep1 = ld32(fx + 16), ep2 = ld32(fx + 20), pp = ld32(fx + 56);
        uint32_t cp0 = ld32(fx + 104), cp1 = ld32(fx + 108), cp2 = ld32(fx + 112);
        uint32_t ap0 = ld32(fx + 176), ap1 = ld32(fx + 180);
        uint32_t ap2 = ld32(fx + 212 + ch * 4), al2 = ld32(fx + 224 + ch * 4);
        float lp = ldf32(fx + 252 + ch * 4);
        float *out = wet[ch];

        for (int i = 0; i < N; i++) {
            uint32_t w = bswap32(in[i]);
            if (add)
                w += bswap32(add[i]);
            float x = (float)(int32_t)w;
            /* early reflections: three taps of one line */
            float e = early[ep0] * e0 + early[ep1] * e1 + early[ep2] * e2;
            early[ep2] = x;
            ep0 = step(ep0, early_len);
            ep1 = step(ep1, early_len);
            ep2 = step(ep2, early_len);
            if (pre) {
                float t = pre[pp];
                pre[pp] = x;
                x = t;
                pp = step(pp, pre_len);
            }
            /* three combs side by side */
            float t0 = c0[cp0], t1 = c1[cp1], t2 = c2[cp2];
            c0[cp0] = x + t0 * g0;
            c1[cp1] = x + t1 * g1;
            c2[cp2] = x + t2 * g2;
            cp0 = step(cp0, cl0);
            cp1 = step(cp1, cl1);
            cp2 = step(cp2, cl2);
            /* two all-passes, a low-pass, one more all-pass */
            float s = t0 + t1 + t2, d = a0[ap0];
            float v = s + d * ap;
            a0[ap0] = v;
            ap0 = step(ap0, al0);
            s = d - v * ap;
            d = a1[ap1];
            v = s + d * ap;
            a1[ap1] = v;
            ap1 = step(ap1, al1);
            lp = undamp * (d - v * ap) + damp * lp;
            d = a2[ap2];
            v = lp + d * ap;
            a2[ap2] = v;
            ap2 = step(ap2, al2);
            out[i] = (d - v * ap) * late + e;
        }
        st32(fx + 212 + ch * 4, ap2);
        stf32(fx + 252 + ch * 4, lp);
    }
    static const struct { uint16_t pos, len; } k_shared[] = {
        {12, 24}, {16, 24}, {20, 24}, {104, 116}, {108, 120}, {112, 124}, {176, 184}, {180, 188},
    };
    for (unsigned i = 0; i < sizeof k_shared / sizeof k_shared[0]; i++)
        st32(fx + k_shared[i].pos, advance(ld32(fx + k_shared[i].pos), ld32(fx + k_shared[i].len), N));
    if (pre_len)
        st32(fx + 56, advance(ld32(fx + 56), pre_len, N));

    /* each channel hears a little of the other two */
    float gain = ldf32(fx + 320), send = ldf32(fx + 324);
    uint32_t *o0 = (uint32_t *)host_ptr(buf[0]), *o1 = (uint32_t *)host_ptr(buf[1]),
             *o2 = (uint32_t *)host_ptr(buf[2]);
    uint32_t *s0 = NULL, *s1 = NULL, *s2 = NULL;
    if (out2) {
        s0 = (uint32_t *)host_ptr(ld32(out2));
        s1 = (uint32_t *)host_ptr(ld32(out2 + 4));
        s2 = (uint32_t *)host_ptr(ld32(out2 + 8));
    }
    for (int i = 0; i < N; i++) {
        float l = wet[0][i], r = wet[1][i], s = wet[2][i];
        float ol = l + (r + s) * cross, or_ = r + (l + s) * cross, os = s + (l + r) * cross;
        put_int(o0, i, ol * gain);
        put_int(o1, i, or_ * gain);
        put_int(o2, i, os * gain);
        if (out2) {
            put_int(s0, i, ol * send);
            put_int(s1, i, or_ * send);
            put_int(s2, i, os * send);
        }
    }
}

/* whole numbers throughout */
void aud_delay(const uint32_t bufs[3], uint32_t fx)
{
    uint32_t off = ld32(fx + 52);
    if (off) {
        st32(fx + 52, off & ~2u);
        return;
    }
    uint32_t in2 = ld32(fx + 72), out2 = ld32(fx + 76), len = ld32(fx + 16);
    int32_t feedback = (int32_t)ld32(fx + 24), keep = (int32_t)ld32(fx + 40), take = 128 - keep;
    int32_t gain = (int32_t)ld32(fx + 44), send = (int32_t)ld32(fx + 48);
    uint32_t pos = ld32(fx + 12);
    for (uint32_t ch = 0; ch < 3; ch++) {
        uint32_t *buf = (uint32_t *)host_ptr(bufs[ch]);
        const uint32_t *add = in2 ? (const uint32_t *)host_ptr(ld32(in2 + ch * 4)) : NULL;
        uint32_t *snd = out2 ? (uint32_t *)host_ptr(ld32(out2 + ch * 4)) : NULL;
        int32_t *dl = (int32_t *)host_ptr(ld32(fx + ch * 4));
        uint32_t lp = ld32(fx + 28 + ch * 4);
        pos = ld32(fx + 12);
        for (int i = 0; i < N; i++) {
            uint32_t d = (uint32_t)dl[pos], x = bswap32(buf[i]);
            if (add)
                x += bswap32(add[i]);
            lp = (uint32_t)((int32_t)((uint32_t)take * x + (uint32_t)keep * lp) >> 7);
            dl[pos] = (int32_t)(lp + (uint32_t)((int32_t)(d * (uint32_t)feedback) >> 7));
            pos = step(pos, len);
            buf[i] = bswap32((uint32_t)((int32_t)(d * (uint32_t)gain) >> 7));
            if (snd)
                snd[i] = bswap32((uint32_t)((int32_t)(d * (uint32_t)send) >> 7));
        }
        st32(fx + 28 + ch * 4, lp);
    }
    st32(fx + 12, pos);
}

static void give(PPCContext *c, int kind)
{
    uint32_t buf[3];
    for (uint32_t i = 0; i < 3; i++)
        buf[i] = ld32(c->r[3] + i * 4);
    aud_give(kind, c->r[4], buf);
}

/* AXFXReverbHiCallback's work: r3 = three buffers, r4 = the effect */
void hle_ReverbProcess(PPCContext *c)
{
    s_k_undamp = ldf32(c->r[2] - 20800);
    s_k_late = ldf32(c->r[2] - 20796);
    s_k_cross = ldf32(c->r[2] - 20792);
    give(c, AUD_REVERB);
}

/* AXFXDelay's: the same arguments */
void hle_DelayProcess(PPCContext *c) { give(c, AUD_DELAY); }
