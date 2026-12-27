/* Where every joint of a model is: nw4r::g3d's animation tracks and the walk
 * down the skeleton (detail::CalcWorld), an eighth of the 3DS's time in a
 * course and a fifth of it on the world map.
 *
 * As the game has it, each joint takes some thirty calls: the animation object,
 * the kind of track, a curve for each of three angles, the model's callback,
 * the player's own one behind that, and matrices that go out to the game's
 * memory and back, big-endian, between one and the next. Here a joint's pose
 * and its matrix stay in the host's floats until the end. The formulas are the
 * game's, in single precision.
 *
 * What is not known here is still called: another kind of animation, a blend of
 * several, a callback of a class that is not listed below. With those the
 * matrices are where such a function expects them while it runs. */
#include <math.h>
#include <string.h>
#define RT_GUEST_CODE              /* every address here comes from the game */
#include "runtime.h"
#include "ppc_funcs.h"

typedef void (*orig_t)(PPCContext *c);
#ifdef __GNUC__
typedef uint32_t __attribute__((may_alias)) bits_t;
#else
typedef uint32_t bits_t;
#endif

/* ---- the game's memory */
RT_INLINE uint32_t be32(const uint8_t *p) { return bswap32(RD(uint32_t, p)); }
RT_INLINE uint32_t be16(const uint8_t *p) { return bswap16(RD(uint16_t, p)); }
RT_INLINE int32_t be16s(const uint8_t *p) { return (int16_t)bswap16(RD(uint16_t, p)); }

RT_INLINE float bef(const uint8_t *p)
{
    uint32_t v = be32(p);
    float f;
    memcpy(&f, &v, 4);
    return f;
}

/* n words, either way */
RT_INLINE void words(void *to, const void *from, int n)
{
    bits_t *o = (bits_t *)to;
    const bits_t *i = (const bits_t *)from;
    for (int k = 0; k < n; k++)
        o[k] = bswap32(i[k]);
}

/* ---- a joint's pose (ChrAnmResult) */
typedef struct {
    uint32_t flags;
    float s[3], r[3], m[12];       /* scale, angles, rotation and place */
} Pose;
enum {
    WORDS = 19,
    NOTHING = 0x0002, STILL = 0x0004,                 /* no change at all; neither turned nor moved */
    SCALE_1 = 0x0008, SCALE_U = 0x0010, TURN_0 = 0x0020, MOVE_0 = 0x0040,
    NODE_S = 0x0080, NODE_R = 0x0100, NODE_T = 0x0200, SSC = 0x0400, SSC_PARENT = 0x0800,
};
#define HAS_ANGLES 0x80000000u
#define DEGREES (256.0f / 360.0f)                     /* 0.7111111 */

static const uint8_t *s_sincos;

RT_INLINE void sincos_deg(float f, float *s, float *k)
{
    f *= DEGREES;
    float a = fabsf(f);
    if (a >= 65536.0f)
        a = fmodf(a, 65536.0f);
    uint32_t i = (uint32_t)a;
    float t = a - (float)i;
    const uint8_t *e = s_sincos + (i & 0xFF) * 16;
    float v = bef(e) + bef(e + 8) * t;
    *s = f < 0 ? -v : v;
    *k = bef(e + 4) + bef(e + 12) * t;
}

/* the rotation; the place is 0 */
static void turn(float *o, const float *r)
{
    float sx, cx, sy, cy, sz, cz;
    sincos_deg(r[0], &sx, &cx);
    sincos_deg(r[1], &sy, &cy);
    sincos_deg(r[2], &sz, &cz);
    float a = cx * sz, b = sx * cz, d = cx * cz, e = sx * sz;
    o[0] = cz * cy; o[1] = b * sy - a; o[2] = d * sy + e;  o[3] = 0;
    o[4] = sz * cy; o[5] = e * sy + d; o[6] = a * sy - b;  o[7] = 0;
    o[8] = -sy;     o[9] = sx * cy;    o[10] = cx * cy;    o[11] = 0;
}

RT_INLINE void no_turn(float *o)
{
    static const float id[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    memcpy(o, id, sizeof id);
}

/* ---- curves: keys of {frame, value, slope} */
RT_INLINE float between(float dx, float span, float v0, float d0, float v1, float d1)
{
    float inv = 1.0f / span, t = dx * inv, u = t - 1.0f;
    return dx * u * (u * d0 + t * d1) + (t * (t * ((2.0f * t - 3.0f) * (v0 - v1))) + v0);
}

/* 4 bytes: 8 bits, 12 bits, slope in 1/32; keys from 16 */
static float curve4(const uint8_t *h, float frame)
{
    int n = (int)be16(h);
    const uint8_t *k = h + 16;
    float scale = bef(h + 8), offset = bef(h + 12);
#define VAL(w) ((float)(((w) >> 12) & 0xFFF) * scale + offset)
    if (n < 2 || frame <= (float)k[0])
        return VAL(be32(k));
    if (frame >= (float)k[(n - 1) * 4])
        return VAL(be32(k + (n - 1) * 4));
    int i = (int)((frame - (float)k[0]) * (float)n * bef(h + 4)), at = (int)frame;
    i = i < 0 ? 0 : i > n - 2 ? n - 2 : i;
    while (i > 0 && at < k[i * 4])
        i--;
    while (i < n - 2 && k[(i + 1) * 4] <= at)
        i++;
    k += i * 4;
    uint32_t w0 = be32(k), w1 = be32(k + 4);
    float f0 = (float)k[0], v0 = VAL(w0);
    if (frame == f0)
        return v0;
    return between(frame - f0, (float)k[4] - f0, v0, (float)((int32_t)(w0 << 20) >> 20) * (1 / 32.0f),
                   VAL(w1), (float)((int32_t)(w1 << 20) >> 20) * (1 / 32.0f));
#undef VAL
}

/* 6 bytes: frame in 1/32, 16 bits, slope in 1/256; keys from 16 */
static float curve6(const uint8_t *h, float frame)
{
    int n = (int)be16(h);
    const uint8_t *k = h + 16, *e = k + (n - 1) * 6;
    float scale = bef(h + 8), offset = bef(h + 12), first = (float)be16s(k) * (1 / 32.0f);
#define VAL(k) (scale * (float)be16((k) + 2) + offset)
    if (frame <= first)
        return VAL(k);
    if (frame >= (float)be16s(e) * (1 / 32.0f))
        return VAL(e);
    int at = (int)(frame * 32.0f);
    k += (int)(bef(h + 4) * ((frame - first) * (float)n)) * 6;
    if (at < be16s(k)) {
        do
            k -= 6;
        while (at < be16s(k));
    } else {
        do
            k += 6;
        while (be16s(k) <= at);
        k -= 6;
    }
    float f0 = (float)be16s(k) * (1 / 32.0f), v0 = VAL(k);
    if (frame == f0)
        return v0;
    return between(frame - f0, (float)be16s(k + 6) * (1 / 32.0f) - f0, v0, (float)be16s(k + 4) * (1 / 256.0f),
                   VAL(k + 6), (float)be16s(k + 10) * (1 / 256.0f));
#undef VAL
}

/* 12 bytes: three floats; keys from 8 */
static float curve12(const uint8_t *h, float frame)
{
    int n = (int)be16(h);
    const uint8_t *k = h + 8, *e = k + (n - 1) * 12;
    float first = bef(k);
    if (frame <= first)
        return bef(k + 4);
    if (frame >= bef(e))
        return bef(e + 4);
    k += (int)(bef(h + 4) * ((frame - first) * (float)n)) * 12;
    if (frame < bef(k)) {
        do
            k -= 12;
        while (frame < bef(k));
    } else {
        do
            k += 12;
        while (bef(k) <= frame);
        k -= 12;
    }
    float f0 = bef(k), v0 = bef(k + 4);
    if (frame == f0)
        return v0;
    return between(frame - f0, bef(k + 12) - f0, v0, bef(k + 8), bef(k + 16), bef(k + 20));
}

/* a value for every frame: 8 or 16 bits with a scale and an offset, or floats */
RT_INLINE float each_at(const uint8_t *h, int kind, int i)
{
    return kind == 6 ? bef(h + 4 * i)
         : bef(h) * (float)(kind == 5 ? (int)be16(h + 8 + 2 * i) : h[8 + i]) + bef(h + 4);
}

static float each(const uint8_t *h, int kind, float frame, int n)
{
    if (frame <= 0)
        return each_at(h, kind, 0);
    int i = (int)frame;
    if (i >= n)
        return each_at(h, kind, n);
    float d = frame - (float)i, a = each_at(h, kind, i);
    return d == 0 ? a : d * (each_at(h, kind, i + 1) - a) + a;
}

/* One number of a joint, at *p in its data: itself, or where its curve is */
static float number(const uint8_t *node, const uint8_t **p, int kind, uint32_t constant, float frame, int n)
{
    const uint8_t *d = *p;
    *p = d + 4;
    if (constant)
        return bef(d);
    const uint8_t *h = node + be32(d);
    switch (kind) {
    case 1:  return curve4(h, frame);
    case 2:  return curve6(h, frame);
    case 3:  return curve12(h, frame);
    default: return each(h, kind, frame, n);
    }
}

RT_INLINE const uint8_t *in_dic(const uint8_t *dic, uint32_t i)
{
    return dic + be32(dic + ((i + 1) << 4) + 20);
}

/* ResAnmChr::GetAnmResult: joint i of the animation */
static void res_pose(const uint8_t *res, uint32_t i, float frame, Pose *p)
{
    const uint8_t *node = in_dic(res + be32(res + 16), i), *d = node + 8;
    uint32_t f = be32(node + 4);
    int n = (int)be16(res + 32);
    p->flags = f & 0x1FFF;
    if (f & 1u << 22) {
        int kind = f >> 25 & 3;
        if (!kind) {
            p->s[0] = bef(d);
            if (f & SCALE_U) {
                p->s[1] = p->s[2] = p->s[0];
                d += 4;
            } else {
                p->s[1] = bef(d + 4);
                p->s[2] = bef(d + 8);
                d += 12;
            }
        } else {
            p->s[0] = number(node, &d, kind, f & 1u << 13, frame, n);
            if (f & SCALE_U) {
                p->s[1] = p->s[2] = p->s[0];
            } else {
                p->s[1] = number(node, &d, kind, f & 1u << 14, frame, n);
                p->s[2] = number(node, &d, kind, f & 1u << 15, frame, n);
            }
        }
    } else {
        p->s[0] = p->s[1] = p->s[2] = 1.0f;
    }
    if (f & 1u << 23) {
        int kind = f >> 27 & 7;
        if (!kind) {
            words(p->r, d, 3);
            d += 12;
        } else {
            p->r[0] = number(node, &d, kind, f & 1u << 16, frame, n);
            p->r[1] = number(node, &d, kind, f & 1u << 17, frame, n);
            p->r[2] = number(node, &d, kind, f & 1u << 18, frame, n);
        }
        turn(p->m, p->r);
        p->flags |= HAS_ANGLES;
    } else {
        no_turn(p->m);
    }
    if (f & 1u << 24) {
        int kind = f >> 30;
        if (!kind) {
            p->m[3] = bef(d);
            p->m[7] = bef(d + 4);
            p->m[11] = bef(d + 8);
        } else {
            p->m[3] = number(node, &d, kind, f & 1u << 19, frame, n);
            p->m[7] = number(node, &d, kind, f & 1u << 20, frame, n);
            p->m[11] = number(node, &d, kind, f & 1u << 21, frame, n);
        }
    }
}

/* ---- the model's own pose (ResNode) */
RT_INLINE uint32_t still(uint32_t f)
{
    if ((f & (TURN_0 | MOVE_0)) == (TURN_0 | MOVE_0))
        f |= f & SCALE_1 ? STILL | NOTHING : STILL;
    return f;
}

static void model_pose(const uint8_t *node, Pose *p)
{
    uint32_t nf = be32(node + 20), f = 0;
    if (nf & 8) {
        f = SCALE_1 | SCALE_U;
        p->s[0] = p->s[1] = p->s[2] = 1.0f;
    } else {
        f = nf & 16 ? SCALE_U : 0;
        words(p->s, node + 32, 3);
    }
    if (nf & 4) {
        f |= TURN_0;
        no_turn(p->m);
    } else {
        words(p->r, node + 44, 3);
        turn(p->m, p->r);
    }
    if (nf & 2) {
        f |= MOVE_0;
    } else {
        p->m[3] = bef(node + 56);
        p->m[7] = bef(node + 60);
        p->m[11] = bef(node + 64);
    }
    p->flags = still(f) | HAS_ANGLES | 1 | (nf & 0x20 ? SSC : 0) | (nf & 0x40 ? SSC_PARENT : 0);
}

/* where the animation says "as the model has it" */
static void as_model(const uint8_t *node, Pose *p)
{
    uint32_t f = p->flags, nf = be32(node + 20);
    if (f & NODE_S) {
        if (nf & 8) {
            p->s[0] = p->s[1] = p->s[2] = 1.0f;
            f |= SCALE_1 | SCALE_U;
        } else {
            f = (nf & 16 ? f | SCALE_U : f & ~(uint32_t)SCALE_U) & ~(uint32_t)(SCALE_1 | NOTHING);
            words(p->s, node + 32, 3);
        }
    }
    if (f & NODE_R) {
        float t[3] = {p->m[3], p->m[7], p->m[11]};
        if (nf & 4) {
            no_turn(p->m);
            f |= TURN_0;
        } else {
            float r[3];
            words(r, node + 44, 3);
            turn(p->m, r);
            f &= ~(uint32_t)(TURN_0 | STILL | NOTHING);
        }
        p->m[3] = t[0];
        p->m[7] = t[1];
        p->m[11] = t[2];
        f |= HAS_ANGLES;
    }
    if (f & NODE_T) {
        if (nf & 2) {
            p->m[3] = p->m[7] = p->m[11] = 0;
            f |= MOVE_0;
        } else {
            p->m[3] = bef(node + 56);
            p->m[7] = bef(node + 60);
            p->m[11] = bef(node + 64);
            f &= ~(uint32_t)(MOVE_0 | STILL | NOTHING);
        }
    }
    p->flags = still(f) & ~(uint32_t)(NODE_S | NODE_R | NODE_T);
}

/* ChrAnmResult::SetTranslate */
static void set_place(Pose *p, float x, float y, float z)
{
    if (x == 0 && y == 0 && z == 0)
        p->flags = still(p->flags | MOVE_0);
    else
        p->flags &= ~(uint32_t)(MOVE_0 | STILL | NOTHING);
    p->m[3] = x;
    p->m[7] = y;
    p->m[11] = z;
}

/* ---- the matrices */
#define MOST 256
static float s_mtx[MOST][12], s_scale[MOST][3];
static uint32_t s_of;              /* the matrices s_mtx has: as in the game's memory there */
static int s_busy;

#define A_1       0x40000000u      /* a joint's attributes: its scale is 1, */
#define A_ALL_1   0x80000000u      /* ..and all of them down to it, */
#define A_UNIFORM 0x10000000u      /* it is the same in all directions */

/* how many a model has: its joints', and those between several */
RT_INLINE uint32_t matrices(uint32_t mdl) { return ld32(mdl + 0x4C + ld32(mdl + 0x4C + 36)); }

/* o = b * m, m's place at t */
RT_INLINE void joined(float *o, const float *b, const float *m, const float *t)
{
    for (int r = 0; r < 12; r += 4) {
        float x = b[r], y = b[r + 1], z = b[r + 2], w = b[r + 3];
        o[r] = x * m[0] + y * m[4] + z * m[8];
        o[r + 1] = x * m[1] + y * m[5] + z * m[9];
        o[r + 2] = x * m[2] + y * m[6] + z * m[10];
        o[r + 3] = x * t[0] + y * t[1] + z * t[2] + w;
    }
}

RT_INLINE void moved(float *o, const float *b, const float *t)
{
    for (int r = 0; r < 12; r += 4) {
        float x = b[r], y = b[r + 1], z = b[r + 2], w = b[r + 3];
        o[r] = x;
        o[r + 1] = y;
        o[r + 2] = z;
        o[r + 3] = x * t[0] + y * t[1] + z * t[2] + w;
    }
}

RT_INLINE void scaled(float *o, const float *b, const float *s)
{
    float x = s[0], y = s[1], z = s[2];
    for (int r = 0; r < 12; r += 4) {
        o[r] = b[r] * x;
        o[r + 1] = b[r + 1] * y;
        o[r + 2] = b[r + 2] * z;
        o[r + 3] = b[r + 3];
    }
}

/* A joint from the one above it. How that one's scale goes on is the model's
 * choice: with everything (0), not at all but for the place (Maya, 1), or down
 * the whole line in the end (Softimage, 2). */
static uint32_t place(int id, int up, uint32_t a, const Pose *p, int rule)
{
    const float *b = s_mtx[up], *bs = s_scale[up];
    float *o = s_mtx[id], *os = s_scale[id], tmp[12];
    float t[3] = {p->m[3], p->m[7], p->m[11]};
    uint32_t f = p->flags;
    if (!(a & (rule == 2 ? A_ALL_1 : A_1))) {
        if (rule) {
            t[0] *= bs[0];
            t[1] *= bs[1];
            t[2] *= bs[2];
        } else {
            scaled(tmp, b, bs);
            b = tmp;
        }
    }
    if (f & (NOTHING | STILL))
        memmove(o, b, 48);
    else if (f & TURN_0)
        moved(o, b, t);
    else
        joined(o, b, p->m, t);
    float x = bs[0], y = bs[1], z = bs[2];
    if (rule != 2) {
        x = y = z = 1.0f;
    }
    if (f & SCALE_1) {
        a |= A_1;
    } else {
        a &= 0x3FFFFFFFu;
        x *= p->s[0];
        y *= p->s[1];
        z *= p->s[2];
    }
    os[0] = x;
    os[1] = y;
    os[2] = z;
    return f & SCALE_U ? a | A_UNIFORM : a & 0x0FFFFFFFu;
}

/* ---- who is asked for a pose, and who may change it */
enum {
    GetResult_Res = 0x802492E0u, GetResult_Blend = 0x80248330u,      /* AnmObjChrRes, AnmObjChrBlend */
    BLEND_CALLBACK = 0x80329658u,  /* the library's callback: from one animation to the next */
    BODY_A = 0x800D4E90u, BODY_B = 0x800D4EF0u, BODY_POSE = 0x800D4D80u,      /* the player's body */
    HEAD_A = 0x800D5060u, HEAD_B = 0x800D5070u,                      /* and head: only joint 1 */
    BG_A = 0x8002A220u, BG_B = 0x80118A20u,                          /* the scenery: "Rotate..", "Scroll.." */
    NO_C = 0x80026120u,
    FACE_1 = 0x8042F680u - 0x79C0u,                                  /* "face_1" */
};
enum { U_NONE, U_BODY, U_HEAD, U_BG, U_OTHER };

typedef struct { uint32_t obj; const uint8_t *res, *index; float frame; uint32_t kept; } Anm;

typedef struct {
    PPCContext *c;
    uint32_t mtx, attr, mdl, fn, frame, sp;
    uint32_t cb, user, player;
    int kind;
} World;

static void anm_open(Anm *a, uint32_t obj)
{
    a->obj = obj;
    a->index = host_ptr(ld32(obj + 20));
    a->res = host_ptr(ld32(obj + 44));
    a->frame = bef(host_ptr(obj + 24));
    a->kept = ld32(obj + 48);
}

static void anm_pose(const Anm *a, uint32_t i, Pose *p)
{
    if (a->kept)
        words(p, host_ptr(a->kept + i * 76), WORDS);
    else
        res_pose(a->res, i, a->frame, p);
}

/* a function of the game, with the registers r3.. */
static uint32_t ask(World *w, uint32_t fn, uint32_t a, uint32_t b, uint32_t d, uint32_t e)
{
    PPCContext *c = w->c;
    c->r[1] = w->frame;
    c->r[3] = a;
    c->r[4] = b;
    c->r[5] = d;
    c->r[6] = e;
    ppc_call_indirect(c, fn);
    c->r[1] = w->sp;
    return c->r[3];
}

#define F_MDL  8u                  /* in our frame: the model, a joint's three pointers, a pose */
#define F_ALL  24u
#define F_POSE 36u

static void joint_out(World *w, int id)
{
    words(host_ptr(w->mtx + (uint32_t)id * 48), s_mtx[id], 12);
    words(host_ptr(0x803E4500u + (uint32_t)id * 12), s_scale[id], 3);
}

static void joint_in(World *w, int id)
{
    words(s_mtx[id], host_ptr(w->mtx + (uint32_t)id * 48), 12);
    words(s_scale[id], host_ptr(0x803E4500u + (uint32_t)id * 12), 3);
}

/* the callback's word on a joint's pose */
static void before(World *w, uint32_t i, const uint8_t *node, Pose *p)
{
    uint8_t *shown = host_ptr(w->frame + F_POSE);
    if (w->kind == U_OTHER) {
        words(shown, p, WORDS);
        ask(w, ld32(ld32(w->cb) + 12), w->cb, w->frame + F_POSE, w->frame + F_MDL, w->fn);
        words(p, shown, WORDS);
        return;
    }
    uint8_t *kept = host_ptr(ld32(w->cb + 40) + i * 76);
    if (!ld8(w->cb + 32) || !(ld32(w->cb + 8) << 1)) {
        words(kept, p, WORDS);
    } else if (!ld8(w->cb + 33)) {
        words(p, kept, WORDS);
    } else {                                      /* part of the way from one animation to the next */
        words(shown, p, WORDS);
        st32(w->cb + 44, 0);
        ask(w, 0x80169600u, w->cb, w->frame + F_POSE, w->frame + F_MDL, w->fn);
        st32(w->cb + 44, w->user);
        words(p, shown, WORDS);
    }
    if (w->kind != U_BODY)
        return;
    uint32_t id = be32(node + 12);
    if (id == 1) {
        float k = p->flags & MOVE_0 ? 0 : bef(host_ptr(w->player + 1928));
        set_place(p, p->m[3] * k, p->m[7] * k, p->m[11] * k);
    } else if ((id == 11 || id == 14) && ld32(w->player + 1904) == 3 && !(ld32(w->player + 356) & 0x00800000u)) {
        words(shown, p, WORDS);
        ask(w, BODY_A, w->user, i, w->frame + F_POSE, w->frame + F_MDL);
        words(p, shown, WORDS);
    } else if (id) {
        set_place(p, bef(node + 56), bef(node + 60), bef(node + 64));
    }
}

/* and on where it has come to be */
static void after(World *w, uint32_t i, int id, const uint8_t *node)
{
    if (ld32(w->cb) == BLEND_CALLBACK) {
        const char *name = (const char *)node + be32(node + 8);
        switch (w->kind) {
        case U_NONE: return;
        case U_HEAD: if (i != 1) return; break;
        case U_BODY: if (strcmp(name, (const char *)host_ptr(FACE_1))) return; break;
        case U_BG:   if (strncmp(name, "Rotate", 6) && strncmp(name, "Scroll", 6)) return; break;
        default: break;
        }
    }
    uint32_t all = w->frame + F_ALL, at = w->attr + (uint32_t)id * 4;
    st32(all, w->mtx + (uint32_t)id * 48);
    st32(all + 4, 0x803E4500u + (uint32_t)id * 12);
    st32(all + 8, at);
    joint_out(w, id);
    if (w->kind != U_OTHER)
        ask(w, ld32(ld32(w->user) + 16), w->user, i, all, w->frame + F_MDL);
    else
        ask(w, ld32(ld32(w->cb) + 16), w->cb, all, w->frame + F_MDL, w->fn);
    joint_in(w, id);
}

/* detail::CalcWorld(matrices, attributes, code, root, model, animation, callback, attributes of the root) */
void g3d_World(PPCContext *c, orig_t orig)
{
    static uint8_t order[2 * MOST];
    uint32_t code = c->r[5], anm = c->r[8], opt = c->r[10];
    World w = {c, c->r[3], c->r[4], ld32(c->r[7]), c->r[9], c->r[1] - 208, c->r[1], 0, 0, 0, U_NONE};
    s_of = 0;
    if (!code || s_busy || matrices(w.mdl) > MOST) {
        orig(c);
        return;
    }
    s_busy = 1;
    s_sincos = host_ptr(0x802F74A0u);

    /* the animation */
    Anm part[8];
    int parts = 0, known = 1;
    uint32_t get = anm ? ld32(ld32(anm) + 56) : 0;
    if (get == GetResult_Res) {
        anm_open(&part[parts++], anm);
    } else if (get == GetResult_Blend) {
        uint32_t n = ld32(anm + 24), list = ld32(anm + 28), much = ld32(anm + 32);
        for (uint32_t i = 0; i < n && known; i++) {
            uint32_t a = ld32(list + 4 * i);
            if (!a || !(ld32(much + 4 * i) << 1))
                continue;
            if (parts == 8 || ld32(ld32(a) + 56) != GetResult_Res)
                known = 0;
            else
                anm_open(&part[parts++], a);
        }
    } else if (anm) {
        known = 0;
    }

    /* the callback */
    int loud = 0;                                 /* someone unknown looks on */
    if (w.fn) {
        w.cb = ld32(w.fn);
        w.kind = U_OTHER;
        if (ld32(w.cb) == BLEND_CALLBACK && !(w.user = ld32(w.cb + 44))) {
            w.kind = U_NONE;
        } else if (w.user) {
            uint32_t v = ld32(w.user), a = ld32(v + 12), b = ld32(v + 16);
            if (ld32(v + 20) != NO_C) {
                w.kind = U_OTHER;
            } else if (a == BODY_A && b == BODY_B) {
                w.player = ld32(w.user + 4);
                if (ld32(ld32(w.player) + 180) == BODY_POSE)
                    w.kind = U_BODY;
            } else if (a == HEAD_A && b == HEAD_B) {
                w.kind = U_HEAD;
            } else if (a == BG_A && b == BG_B) {
                w.kind = U_BG;
            }
        }
        loud = w.kind == U_OTHER;
    }
    if (w.fn || !known || parts > 1) {
        st32(w.frame, w.sp);
        st32(w.frame + F_MDL, w.mdl);
    }

    int rule = 0, n = 0;
    if (ld32(w.mdl + 0x4C + 8) == 1)              /* the model's scaling rule: Softimage's */
        rule = 2;
    words(s_mtx[0], host_ptr(c->r[6]), 12);
    s_scale[0][0] = s_scale[0][1] = s_scale[0][2] = 1.0f;
    st32(w.attr, opt);
    if (loud)
        joint_out(&w, 0);
    const uint8_t *nodes = host_ptr(w.mdl);
    nodes += be32(nodes + 20);
    uint32_t count = be32(nodes + 4);

    for (const uint8_t *p = host_ptr(code); *p != 1; p += 5) {
        uint32_t to = be16(p + 1), up = be16(p + 3);
        if (*p != 2) {                            /* a second name for the same */
            memcpy(s_mtx[to], s_mtx[up], 48);
            memcpy(s_scale[to], s_scale[up], 12);
            st32(w.attr + 4 * to, ld32(w.attr + 4 * up));
            if (loud)
                joint_out(&w, (int)to);
            order[n++] = (uint8_t)to;
            continue;
        }
        const uint8_t *node = in_dic(nodes, to);
        uint32_t joint = be32(node + 12), id = be32(node + 16);
        order[n++] = (uint8_t)id;
        Pose pose;
        pose.flags = 0;
        pose.r[0] = pose.r[1] = pose.r[2] = 0;
        if (known) {
            const Anm *one = NULL;
            int many = 0;
            for (int k = 0; k < parts; k++)
                if (!(be16(part[k].index + 2 * joint) & 0xC000)) {
                    many++;
                    one = one ? one : &part[k];
                }
            if (many == 1 || (many && get == GetResult_Res))
                anm_pose(one, be16(one->index + 2 * joint), &pose);
            else if (many)
                words(&pose, host_ptr(ask(&w, get, anm, w.frame + F_POSE, joint, 0)), WORDS);
        } else {
            words(&pose, host_ptr(ask(&w, get, anm, w.frame + F_POSE, joint, 0)), WORDS);
        }
        if (!pose.flags)
            model_pose(node, &pose);
        if (to && opt & 0x08000000u) {            /* the animation does not move the joints */
            pose.flags |= NODE_T;
            as_model(node, &pose);
        }
        if (w.fn && to == ld16(w.fn + 6) && ld8(w.fn + 4) & 1)
            before(&w, to, node, &pose);
        uint32_t a = place((int)id, (int)up, ld32(w.attr + 4 * up), &pose, rule ? rule : pose.flags & SSC ? 1 : 0);
        st32(w.attr + 4 * id, (a & 0xFFFFFF00u) | be32(node + 24));
        if (loud)
            joint_out(&w, (int)id);
        if (w.fn && to == ld16(w.fn + 6) && ld8(w.fn + 4) & 2) {
            after(&w, to, (int)id, node);
            if (ld32(w.cb) == BLEND_CALLBACK && w.kind != U_OTHER)   /* that one goes from joint to joint */
                st16(w.fn + 6, (uint16_t)((to + 1) % count));
        }
    }

    for (int i = 0; i < n; i++) {
        float *m = s_mtx[order[i]];
        const float *s = s_scale[order[i]];
        if (s[0] != 1.0f || s[1] != 1.0f || s[2] != 1.0f)
            scaled(m, m, s);
        words(host_ptr(w.mtx + order[i] * 48u), m, 12);
    }
    if (w.fn && ld8(w.fn + 4) & 4) {
        if (loud) {
            ask(&w, ld32(ld32(w.cb) + 20), w.cb, w.mtx, w.frame + F_MDL, w.fn);
        } else {
            st8(w.cb + 32, 1);
            st8(w.cb + 33, 0);
        }
    }
    s_of = loud ? 0 : w.mtx;
    s_busy = 0;
}

/* detail::CalcSkinning(matrices, attributes, model, code): the matrices of
 * vertices that hang on several joints */
void g3d_Skin(PPCContext *c, orig_t orig)
{
    static float at[MOST][12];
    uint32_t mtx = c->r[3], attr = c->r[4], mdl = ld32(c->r[5]), code = c->r[6];
    if (!code || s_busy || matrices(mdl) > MOST) {
        orig(c);
        return;
    }
    const uint8_t *nodes = host_ptr(mdl), *p = host_ptr(code);
    nodes += be32(nodes + 20);
    int have = s_of == mtx;
    while (*p != 1) {
        uint32_t to = be16(p + 1);
        if (*p != 3) {
            const uint8_t *node = in_dic(nodes, be16(p + 3));
            float back[12], own[12];
            const float *m = s_mtx[to];
            words(back, node + 0xA0, 12);
            if (!have) {
                words(own, host_ptr(mtx + to * 48), 12);
                m = own;
            }
            const float t[3] = {back[3], back[7], back[11]};
            joined(at[to], m, back, t);
            p += 5;
            continue;
        }
        int n = p[3];
        uint32_t a = 0xF0000000u;
        float o[12] = {0};
        for (p += 4; n--; p += 6) {
            uint32_t from = be16(p), v = be16(p + 2) << 16 | be16(p + 4);
            const float *m = at[from];
            float k;
            memcpy(&k, &v, 4);
            a &= ld32(attr + 4 * from);
            for (int i = 0; i < 12; i++)
                o[i] += m[i] * k;
        }
        st32(attr + 4 * to, a);
        words(host_ptr(mtx + to * 48), o, 12);
    }
    uint32_t how = ld8(mdl + 0x4C + 35);          /* the model's envelope matrices */
    if (how == 1 || how == 2) {
        uint32_t info = mdl + 0x4C, all = ld32(info + 28), n = matrices(mdl) - be32(nodes + 4);
        for (uint32_t i = all - n; i < all; i++) {
            uint32_t v = ld32(attr + 4 * i);
            st32(attr + 4 * i, how == 1 ? v | 0x30000000u : v & 0xDFFFFFFFu);
        }
    }
    s_of = 0;
}
