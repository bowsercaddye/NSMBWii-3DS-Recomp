/* Native versions of the small SDK and nw4r leaves the game spends most of its
 * per-frame time in: matrix products, matrix uploads, the animation curve.
 *
 * Recompiled, each of these is a paired-single routine carried out in doubles
 * with a context store per instruction; written directly it is a few dozen
 * single-precision operations. The results agree with the originals to the
 * rounding of the last bit. Every output is computed before it is stored,
 * because the callers freely pass the same matrix as input and output. */
#include <math.h>
#include "runtime.h"

void gx_fifo_write_block(const uint8_t *b, uint32_t n);
int dsp_audio_off(void);
void f_801A3880(PPCContext *c);

#define A(n) (c->r[n])

RT_INLINE float rdf(const uint8_t *p)
{
    uint32_t v = bswap32(RD(uint32_t, p));
    float f;
    memcpy(&f, &v, 4);
    return f;
}

RT_INLINE void wrf(uint8_t *p, float f)
{
    uint32_t v;
    memcpy(&v, &f, 4);
    WR(uint32_t, p, bswap32(v));
}

RT_INLINE void rdn(float *f, uint32_t a, int n)
{
    const uint8_t *p = host_ptr(a);
    for (int i = 0; i < n; i++)
        f[i] = rdf(p + 4 * i);
}

RT_INLINE void wrn(uint32_t a, const float *f, int n)
{
    uint8_t *p = host_ptr(a);
    for (int i = 0; i < n; i++)
        wrf(p + 4 * i, f[i]);
}

/* ------------------------------------------------------------- matrices */

void hle_PSMTXConcat(PPCContext *c)
{
    float a[12], b[12];
    rdn(a, A(3), 12);
    rdn(b, A(4), 12);
    uint8_t *o = host_ptr(A(5));
    for (int r = 0; r < 12; r += 4) {
        float x = a[r], y = a[r + 1], z = a[r + 2], w = a[r + 3];
        wrf(o + r * 4 + 0, x * b[0] + y * b[4] + z * b[8]);
        wrf(o + r * 4 + 4, x * b[1] + y * b[5] + z * b[9]);
        wrf(o + r * 4 + 8, x * b[2] + y * b[6] + z * b[10]);
        wrf(o + r * 4 + 12, x * b[3] + y * b[7] + z * b[11] + w);
    }
}

void hle_PSMTXCopy(PPCContext *c) { memmove(host_ptr(A(4)), host_ptr(A(3)), 48); }

void hle_PSMTXIdentity(PPCContext *c)
{
    static const float id[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    wrn(A(3), id, 12);
}

static void rot_trig(uint32_t m, uint32_t axis, float s, float k)
{
    float o[12] = {0};
    switch (axis | 0x20) {
    case 'x': o[0] = 1; o[5] = k; o[6] = -s; o[9] = s; o[10] = k; break;
    case 'y': o[0] = k; o[2] = s; o[5] = 1; o[8] = -s; o[10] = k; break;
    case 'z': o[0] = k; o[1] = -s; o[4] = s; o[5] = k; o[10] = 1; break;
    default: return;
    }
    wrn(m, o, 12);
}

void hle_PSMTXRotTrig(PPCContext *c)
{
    rot_trig(A(3), A(4), (float)c->f[1].d, (float)c->f[2].d);
}

void hle_PSMTXRotRad(PPCContext *c)
{
    float r = (float)c->f[1].d;
    rot_trig(A(3), A(4), sinf(r), cosf(r));
}

void hle_PSMTXTrans(PPCContext *c)
{
    float o[12] = {1, 0, 0, (float)c->f[1].d, 0, 1, 0, (float)c->f[2].d, 0, 0, 1, (float)c->f[3].d};
    wrn(A(3), o, 12);
}

void hle_PSMTXTransApply(PPCContext *c)
{
    float m[12];
    rdn(m, A(3), 12);
    m[3] += (float)c->f[1].d;
    m[7] += (float)c->f[2].d;
    m[11] += (float)c->f[3].d;
    wrn(A(4), m, 12);
}

void hle_PSMTXScale(PPCContext *c)
{
    float o[12] = {(float)c->f[1].d, 0, 0, 0, 0, (float)c->f[2].d, 0, 0, 0, 0, (float)c->f[3].d, 0};
    wrn(A(3), o, 12);
}

void hle_PSMTXScaleApply(PPCContext *c)
{
    float m[12];
    rdn(m, A(3), 12);
    for (int r = 0; r < 3; r++) {
        float s = (float)c->f[1 + r].d;
        for (int i = 0; i < 4; i++)
            m[r * 4 + i] *= s;
    }
    wrn(A(4), m, 12);
}

void hle_PSMTXMultVec(PPCContext *c)
{
    float m[12], v[3], o[3];
    rdn(m, A(3), 12);
    rdn(v, A(4), 3);
    for (int r = 0; r < 3; r++)
        o[r] = m[r * 4] * v[0] + m[r * 4 + 1] * v[1] + m[r * 4 + 2] * v[2] + m[r * 4 + 3];
    wrn(A(5), o, 3);
}

/* nw4r::math::MTX34Trans(out, mtx, vec): mtx with a translation applied on
 * the right, i.e. only the last column changes. */
void hle_MTX34MultTrans(PPCContext *c)
{
    float m[12], v[3];
    rdn(m, A(4), 12);
    rdn(v, A(5), 3);
    for (int r = 0; r < 12; r += 4)
        m[r + 3] += m[r] * v[0] + m[r + 1] * v[1] + m[r + 2] * v[2];
    wrn(A(3), m, 12);
}

/* Sine and cosine from nw4r's 256-step table, f being an angle in 1/256
 * turns: {sin, cos, sin step, cos step} per entry. */
static void sincos_fidx(float f, float *s, float *k)
{
    float a = fabsf(f);
    if (a >= 65536.0f)
        a = fmodf(a, 65536.0f);
    uint32_t i = (uint32_t)a;
    float t = a - (float)i, e[4];
    rdn(e, 0x802F74A0u + (i & 0xFF) * 16, 4);
    float v = e[0] + e[2] * t;
    *s = f < 0 ? -v : v;
    *k = e[1] + e[3] * t;
}

/* nw4r::math::MTX34RotXYZFIdx(out, x, y, z) */
void hle_MTX34RotXYZFIdx(PPCContext *c)
{
    float sx, cx, sy, cy, sz, cz;
    sincos_fidx((float)c->f[1].d, &sx, &cx);
    sincos_fidx((float)c->f[2].d, &sy, &cy);
    sincos_fidx((float)c->f[3].d, &sz, &cz);
    float o[12] = {
        cz * cy, sx * cz * sy - cx * sz, cx * cz * sy + sx * sz, 0,
        sz * cy, sx * sz * sy + cx * cz, cx * sz * sy - sx * cz, 0,
        -sy,     sx * cy,                cx * cy,                0,
    };
    wrn(A(3), o, 12);
}

/* ------------------------------------------------------ animation curves */

/* nw4r::g3d keyframe curve with packed keys: a word is frame:8, value:12,
 * slope:12 (signed). Header: key count (u16), frame scale, value scale and
 * offset (f32 at 4, 8, 12), keys from 16. The slope's fixed point comes from
 * GQR6, which the caller leaves loaded. */
void hle_AnmCurve12(PPCContext *c)
{
    const uint8_t *h = host_ptr(A(3)), *keys = h + 16;
    int n = bswap16(RD(uint16_t, h));
    float frame = (float)c->f[1].d, scale = rdf(h + 8), offset = rdf(h + 12);
    const uint8_t *k = keys;
    uint32_t w;
    float out;
#define KEY(p) bswap32(RD(uint32_t, (p)))
#define VAL(w) ((float)(((w) >> 12) & 0xFFF) * scale + offset)
    if (n < 2 || frame <= (float)keys[0]) {
        w = KEY(keys);
        out = VAL(w);
    } else if (frame >= (float)keys[(n - 1) * 4]) {
        w = KEY(keys + (n - 1) * 4);
        out = VAL(w);
    } else {
        /* guess from the average spacing, then walk */
        int i = (int)((frame - (float)keys[0]) * (float)n * rdf(h + 4));
        int f8 = (int)frame;
        i = i < 0 ? 0 : i > n - 2 ? n - 2 : i;
        while (i > 0 && f8 < keys[i * 4])
            i--;
        while (i < n - 2 && keys[(i + 1) * 4] <= f8)
            i++;
        k = keys + i * 4;
        w = KEY(k);
        float f0 = (float)k[0], v0 = VAL(w);
        if (frame == f0) {
            out = v0;
        } else {
            uint32_t w1 = KEY(k + 4);
            int sc = (int)((c->gqr[6] >> 24) & 63);
            float q = ldexpf(1.0f, sc >= 32 ? 64 - sc : -sc);
            float d0 = (float)((int32_t)(w << 20) >> 20) * q;
            float d1 = (float)((int32_t)(w1 << 20) >> 20) * q;
            float v1 = VAL(w1), dt = frame - f0;
            float t = dt / ((float)k[4] - f0), u = t - 1.0f;
            out = v0 + t * t * (2.0f * t - 3.0f) * (v0 - v1) + dt * u * (u * d0 + t * d1);
        }
    }
    c->f[1].d = c->ps1[1] = out;
}

/* -------------------------------------------------------- matrix uploads */

RT_INLINE void put32(uint8_t *p, uint32_t v) { WR(uint32_t, p, bswap32(v)); }

/* GXLoadTexMtxImm(mtx, id, type) */
void hle_GXLoadTexMtxImm(PPCContext *c)
{
    uint32_t id = A(4), n = A(5) == 1 ? 8 : 12;
    uint32_t addr = id < 0x40 ? id * 4 : (id - 0x40) * 4 + 0x500;
    uint32_t have = A(5) == 0 ? 12 : 8;
    uint8_t b[5 + 48];
    b[0] = 0x10;
    put32(b + 1, (n - 1) << 16 | addr);
    memcpy(b + 5, host_ptr(A(3)), have * 4);
    gx_fifo_write_block(b, 5 + have * 4);
}

/* GXLoadPosMtxImm(mtx, id) */
void hle_GXLoadPosMtxImm(PPCContext *c)
{
    uint8_t b[5 + 48];
    b[0] = 0x10;
    put32(b + 1, 0x000B0000u | A(4) * 4);
    memcpy(b + 5, host_ptr(A(3)), 48);
    gx_fifo_write_block(b, sizeof b);
}

/* GXLoadNrmMtxImm(mtx, id): the 3x3 part of a 3x4 matrix */
void hle_GXLoadNrmMtxImm(PPCContext *c)
{
    const uint8_t *m = host_ptr(A(3));
    uint8_t b[5 + 36];
    b[0] = 0x10;
    put32(b + 1, 0x00080000u | (A(4) * 3 + 0x400));
    for (int r = 0; r < 3; r++)
        memcpy(b + 5 + r * 12, m + r * 16, 12);
    gx_fifo_write_block(b, sizeof b);
}

/* ---------------------------------------------------------------- audio */

/* The sound library's reverb callback. With the sound off its input is
 * silence and nothing plays its output, yet it was the most expensive part of
 * the audio interrupt: skip it, and keep the original for enable_audio. */
void hle_AuxReverb(PPCContext *c)
{
    if (dsp_audio_off())
        return;
    uint32_t self = A(3), bufs = A(5), sp = A(1), lr = c->lr;
    if (ld8(self + 12) == 0 || A(8) == 2)
        return;
    st32(sp - 32, sp);
    A(1) = sp - 32;
    for (int i = 0; i < 3; i++)
        st32(A(1) + 8 + i * 4, ld32(bufs + i * 4));
    A(3) = A(1) + 8;
    A(4) = self + 0x44;
    f_801A3880(c);
    A(1) = sp;
    c->lr = lr;
}
