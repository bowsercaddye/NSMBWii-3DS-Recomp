/* The scenery of the lower screen, and how it is read from the player's disc.
 *
 * The game has no flat picture of its backgrounds: they are models, some
 * layers of hills and clouds. What is here is a list for each kind of place of
 * which of their pictures go where, so that the lower screen shows the same
 * place as the upper one. None of the pictures is in this repository. */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "runtime.h"
#include "hud_scene.h"

/* ------------------------------------------------- files of the disc */

static uint8_t *s_fst;
static uint32_t s_fst_size;

uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
uint32_t be16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }

static int disc_open(void)
{
    uint8_t h[12];
    if (iso_read_aside(0x424, h, sizeof h))
        return 0;
    s_fst_size = be32(h + 4) << 2;
    if (!(s_fst = malloc(s_fst_size)))
        return 0;
    return !iso_read_aside((uint64_t)be32(h) << 2, s_fst, s_fst_size);
}

/* the disc's table of files: entries {is a folder, name, offset / 4, length} */
DiscFile disc_file(const char *name)
{
    DiscFile f = {0, 0};
    uint32_t n = s_fst ? be32(s_fst + 8) : 0;
    for (uint32_t i = 1; i < n && n * 12 < s_fst_size; i++) {
        const uint8_t *e = s_fst + 12 * i;
        uint32_t s = n * 12 + (be32(e) & 0xFFFFFF);
        if (!e[0] && s < s_fst_size && !strcmp((const char *)s_fst + s, name)) {
            f.at = (uint64_t)be32(e + 4) << 2;
            f.len = be32(e + 8);
            break;                        /* English comes first */
        }
    }
    return f;
}

/* a file in an archive: the same kind of table, offsets in bytes */
static DiscFile in_archive(DiscFile a, const char *name)
{
    DiscFile f = {0, 0};
    uint8_t h[16], *t = NULL;
    if (!a.len || iso_read_aside(a.at, h, 16) || be32(h) != 0x55AA382D)
        return f;
    uint32_t size = be32(h + 8);
    if (size > 0x10000 || !(t = malloc(size)) || iso_read_aside(a.at + be32(h + 4), t, size))
        return free(t), f;
    uint32_t n = be32(t + 8);
    for (uint32_t i = 1; i < n; i++) {
        const uint8_t *e = t + 12 * i;
        uint32_t s = n * 12 + (be32(e) & 0xFFFFFF), len = (uint32_t)strlen(name);
        const char *is = (const char *)t + s;
        /* a name that starts with a dot is an ending */
        if (e[0] || s >= size || (name[0] == '.' ? strlen(is) < len || strcmp(is + strlen(is) - len, name) : strcmp(is, name)))
            continue;
        f.at = a.at + be32(e + 4);
        f.len = be32(e + 8);
        break;
    }
    free(t);
    return f;
}

/* ----------------------------------------------------------- pictures */

typedef struct { uint64_t at; uint32_t w, h, format; } Picture;

/* A model file's tables are at its start and the names at its end; what is
 * between may be half a megabyte, more than an Old 3DS has to spare. */
enum { HEAD = 6144, TAIL = 3072 };
typedef struct { uint8_t b[HEAD + TAIL + 1]; uint32_t head, tail, size; } Ends;

static const uint8_t *ends(const Ends *d, uint32_t at, uint32_t len)
{
    static const uint8_t none[16];
    return at + len <= d->head ? d->b + at : at >= d->size - d->tail && at + len <= d->size ? d->b + HEAD + (at - (d->size - d->tail)) : none;
}

/* one entry of a table of names: where its data is, or 0 */
static uint32_t entry(const Ends *d, uint32_t at, const char *name)
{
    uint32_t n = be32(ends(d, at + 4, 4));
    for (uint32_t i = 1; i <= n && i < 512; i++) {
        const uint8_t *e = ends(d, at + 8 + 16 * i, 16);
        if (!strcmp((const char *)ends(d, at + be32(e + 8), 1), name))
            return at + be32(e + 12);
    }
    return 0;
}

static Picture find(const char *arc, const char *name)
{
    Picture p = {0, 0, 0, 0};
    uint8_t h[64];
    DiscFile a = disc_file(arc);
    if (strstr(name, ".tpl")) {
        DiscFile f = in_archive(a, name);
        if (!f.len || iso_read_aside(f.at, h, sizeof h))
            return p;
        uint32_t im = be32(h + 12);       /* its first image's header */
        if (im > 48)
            return p;
        p.h = be16(h + im);
        p.w = be16(h + im + 2);
        p.format = be32(h + im + 4);
        p.at = f.at + be32(h + im + 8);
        return p;
    }
    /* a file of models: tables of names, the pictures, and at the end the names */
    DiscFile f = in_archive(a, ".brres");
    if (!f.len || iso_read_aside(f.at, h, 16) || memcmp(h, "bres", 4))
        return p;
    Ends *d = calloc(1, sizeof *d);
    if (!d)
        return p;
    d->size = f.len;
    d->head = f.len < HEAD ? f.len : HEAD;
    d->tail = f.len < TAIL ? f.len : TAIL;
    if (iso_read_aside(f.at, d->b, d->head) || iso_read_aside(f.at + f.len - d->tail, d->b + HEAD, d->tail))
        return free(d), p;
    uint32_t t = entry(d, be16(h + 12) + 8u, "Textures(NW4R)");
    t = t ? entry(d, t, name) : 0;
    if (t && !iso_read_aside(f.at + t, h, 48) && !memcmp(h, "TEX0", 4)) {
        p.w = be16(h + 28);
        p.h = be16(h + 30);
        p.format = be32(h + 32);
        p.at = f.at + t + be32(h + 16);
    }
    free(d);
    return p;
}

static uint32_t c565(uint32_t v)
{
    uint32_t r = v >> 11, g = v >> 5 & 63, b = v & 31;
    return (r << 3 | r >> 2) << 24 | (g << 2 | g >> 4) << 16 | (b << 3 | b >> 2) << 8 | 255;
}

uint32_t rgb5a3(uint32_t v)
{
    if (v & 0x8000) {
        uint32_t r = v >> 10 & 31, g = v >> 5 & 31, b = v & 31;
        return (r << 3 | r >> 2) << 24 | (g << 3 | g >> 2) << 16 | (b << 3 | b >> 2) << 8 | 255;
    }
    uint32_t a = v >> 12 & 7;
    return (v >> 8 & 15) * 17 << 24 | (v >> 4 & 15) * 17 << 16 | (v & 15) * 17 << 8 | (a << 5 | a << 2 | a >> 1);
}

/* pixels by rows: red, green, blue, alpha. What has only brightness is white, with that for alpha */
typedef struct { Picture p; int bw, bh, tw; uint32_t row; } Blocks;       /* its blocks: size, and bytes in a row of them */
static const struct { uint8_t bits, w, h; } k_format[15] = {
    [0] = {4, 8, 8}, [1] = {8, 8, 4}, [2] = {8, 8, 4}, [3] = {16, 4, 4}, [4] = {16, 4, 4}, [5] = {16, 4, 4}, [6] = {32, 4, 4}, [14] = {4, 8, 8},
};

static int blocks(Blocks *b, const char *arc, const char *name)
{
    b->p = find(arc, name);
    if (!b->p.at || b->p.format > 14 || !k_format[b->p.format].bits || b->p.w > 1024 || b->p.h > 1024)
        return rt_log("[hud] no picture %s in %s", name, arc), 0;
    b->bw = k_format[b->p.format].w;
    b->bh = k_format[b->p.format].h;
    b->tw = ((int)b->p.w + b->bw - 1) & -b->bw;
    b->row = (uint32_t)(b->tw * b->bh * k_format[b->p.format].bits / 8);
    return 1;
}

/* one row of blocks, to `bh` rows of pixels (or `rows`, if it has no more) */
static void unpack(const Blocks *b, const uint8_t *s, uint32_t *to, int rows)
{
    int f = (int)b->p.format, w = (int)b->p.w;
    for (int x0 = 0; x0 < b->tw; x0 += b->bw) {
        uint32_t px[64];
        if (f == 14) {
            for (int q = 0; q < 4; q++, s += 8) {
                uint32_t a = be16(s), d = be16(s + 2), bits = be32(s + 4), c[4] = {c565(a), c565(d), 0, 0};
                uint32_t A = c[0], B = c[1];
#define BLEND(n, m, d) (((A >> 24) * n + (B >> 24) * m) / d << 24 | ((A >> 16 & 255) * n + (B >> 16 & 255) * m) / d << 16 | \
                        ((A >> 8 & 255) * n + (B >> 8 & 255) * m) / d << 8 | 255)
                c[2] = a > d ? BLEND(2, 1, 3) : BLEND(1, 1, 2);
                c[3] = a > d ? BLEND(1, 2, 3) : c[2] & ~255u;
                for (int j = 0; j < 16; j++)
                    px[((q >> 1) * 4 + (j >> 2)) * 8 + (q & 1) * 4 + (j & 3)] = c[bits >> (30 - 2 * j) & 3];
            }
        } else {
            for (int j = 0; j < b->bw * b->bh; j++) {
                uint32_t v, c;
                switch (f) {
                case 0: v = (s[j >> 1] >> (j & 1 ? 0 : 4) & 15) * 17; c = 0xFFFFFF00u | v; break;
                case 1: c = 0xFFFFFF00u | s[j]; break;
                case 2: v = (s[j] & 15) * 17; c = v * 0x01010100u | (uint32_t)(s[j] >> 4) * 17; break;
                case 3: c = s[2 * j + 1] * 0x01010100u | s[2 * j]; break;
                case 4: c = c565(be16(s + 2 * j)); break;
                case 5: c = rgb5a3(be16(s + 2 * j)); break;
                default: c = (uint32_t)s[2 * j + 1] << 24 | (uint32_t)s[32 + 2 * j] << 16 | (uint32_t)s[33 + 2 * j] << 8 | s[2 * j];
                }
                px[j] = c;
            }
            s += b->bw * b->bh * k_format[f].bits / 8;
        }
        for (int y = 0, n = w - x0 < b->bw ? w - x0 : b->bw; y < b->bh && y < rows; y++)
            memcpy(to + y * w + x0, px + y * b->bw, (size_t)n * 4);
    }
}

/* All of a picture in memory, for the small ones that are kept. */
int tex_load(Tex *t, const char *arc, const char *name)
{
    Blocks b;
    t->p = NULL;
    if (!blocks(&b, arc, name))
        return 0;
    t->w = (int)b.p.w;
    t->h = (int)b.p.h;
    int n = (t->h + b.bh - 1) / b.bh;
    uint8_t *raw = malloc(b.row * (uint32_t)n);
    t->p = malloc((size_t)(t->w * t->h) * 4);
    if (!raw || !t->p || iso_read_aside(b.p.at, raw, b.row * (uint32_t)n)) {
        rt_log("[hud] cannot load %s, %dx%d", name, t->w, t->h);
        return free(raw), tex_free(t), 0;
    }
    for (int i = 0; i < n; i++)
        unpack(&b, raw + b.row * (uint32_t)i, t->p + i * b.bh * t->w, t->h - i * b.bh);
    free(raw);
    return 1;
}

void tex_free(Tex *t)
{
    free(t->p);
    t->p = NULL;
}

/* The rows j0 to j1 of one; the pixels begin with the picture's row `first`. */
static void draw(uint16_t *to, const Tex *t, const Spot *s, int first, int j0, int j1)
{
    int sx = s->sx, sy = s->sy - first, x = s->x, y = s->y, w = s->w, h = s->h, flip = s->flip;
    uint16_t tint = s->tint;
    uint32_t a = s->a;
    uint32_t tr = tint ? (tint >> 11) * 33 / 4 : 256, tg = tint ? (tint >> 5 & 63) * 65 / 16 : 256, tb = tint ? (tint & 31) * 33 / 4 : 256;
    int du = (s->sw << 10) / w, dv = (s->sh << 10) / h;
    int i0 = x < 0 ? -x : 0, i1 = x + w > HUD_W ? HUD_W - x : w;
    j0 = j0 < -y ? -y : j0;
    j1 = j1 > HUD_H - y ? HUD_H - y : j1;
    for (int i = i0; i < i1; i++) {
        int ii = flip ? w - 1 - i : i;
        int u0 = sx + ((ii * du + du / 4) >> 10), u1 = sx + ((ii * du + 3 * du / 4) >> 10);
        uint16_t *q = to + (x + i) * HUD_H + HUD_H - 1 - y;
        for (int j = j0; j < j1; j++) {
            const uint32_t *r0 = t->p + (sy + ((j * dv + dv / 4) >> 10)) * t->w, *r1 = t->p + (sy + ((j * dv + 3 * dv / 4) >> 10)) * t->w;
            uint32_t p[4] = {r0[u0], r0[u1], r1[u0], r1[u1]}, r = 0, g = 0, b = 0, m = 0;
            uint16_t c;
            if ((p[0] & p[1] & p[2] & p[3] & 255) == 255) {       /* most of them, and there is no divider */
                r = (p[0] >> 24) + (p[1] >> 24) + (p[2] >> 24) + (p[3] >> 24);
                g = (p[0] >> 16 & 255) + (p[1] >> 16 & 255) + (p[2] >> 16 & 255) + (p[3] >> 16 & 255);
                b = (p[0] >> 8 & 255) + (p[1] >> 8 & 255) + (p[2] >> 8 & 255) + (p[3] >> 8 & 255);
                m = 1020;
                c = (uint16_t)((r * tr >> 13) << 11 | (g * tg >> 12) << 5 | b * tb >> 13);
            } else {
                for (int n = 0; n < 4; n++) {
                    uint32_t k = p[n] & 255;
                    r += (p[n] >> 24) * k;
                    g += (p[n] >> 16 & 255) * k;
                    b += (p[n] >> 8 & 255) * k;
                    m += k;
                }
                if (m < 16)
                    continue;
                uint32_t by = (1u << 20) / m;
                r = (uint32_t)((uint64_t)r * by >> 20);
                g = (uint32_t)((uint64_t)g * by >> 20);
                b = (uint32_t)((uint64_t)b * by >> 20);
                c = (uint16_t)((r * tr >> 11) << 11 | (g * tg >> 10) << 5 | b * tb >> 11);
            }
            uint32_t al = (m * a + 510) / 1020;
            q[-j] = al >= 32 ? c : hud_mix(q[-j], c, al);
        }
    }
}

/* A part of a picture at any size, multiplied by a colour if that is not 0.
 * a: 0 - 32. */
void tex_draw(uint16_t *to, const Tex *t, int sx, int sy, int sw, int sh, int x, int y, int w, int h, int flip, uint16_t tint, uint32_t a)
{
    Spot s = {sx, sy, sw, sh, x, y, w, h, flip, tint, a};
    if (t->p && w > 0 && h > 0)
        draw(to, t, &s, 0, 0, h);
}

/* A large picture straight from the disc, at one or more places. Only a band of
 * it is in memory at a time: the heap of an Old 3DS soon has no large block. */
#define RAW_SIZE 32768
#define BAND_SIZE 20480                   /* pixels */
#define SPOTS 16
enum { KEEP = 6 };                        /* rows of the band before: a row of the screen may need both */
static uint8_t *s_raw;
static uint32_t *s_band;

int tex_paint(uint16_t *to, const char *arc, const char *name, int glow, Spot *s, int n)
{
    Blocks b;
    int done[SPOTS] = {0};
    if (!s_raw || !s_band || n > SPOTS || !blocks(&b, arc, name))
        return 0;
    int w = (int)b.p.w, h = (int)b.p.h, band = (BAND_SIZE / w - KEEP) / b.bh, count = (h + b.bh - 1) / b.bh;
    if (band > RAW_SIZE / (int)b.row)
        band = RAW_SIZE / (int)b.row;
    if (band < 1)
        return 0;
    for (int k = 0; k < n; k++)
        s[k].sx = s[k].sy = 0, s[k].sw = w, s[k].sh = h;
    Tex t = {w, KEEP + band * b.bh, s_band};
    for (int i = 0; i < count; i += band) {
        int m = count - i < band ? count - i : band, end = (i + m) * b.bh < h ? (i + m) * b.bh : h;
        if (iso_read_aside(b.p.at + (uint64_t)b.row * (uint32_t)i, s_raw, b.row * (uint32_t)m))
            return 0;
        if (i)
            memmove(s_band, s_band + band * b.bh * w, (size_t)(KEEP * w) * 4);
        for (int k = 0; k < m; k++)
            unpack(&b, s_raw + b.row * (uint32_t)k, s_band + (KEEP + k * b.bh) * w, h - (i + k) * b.bh);
        for (int q = KEEP * w; glow && q < (KEEP + m * b.bh) * w; q++)       /* the game adds it to what is behind */
            s_band[q] = 0xFFFFFF00u | (s_band[q] >> 24) * (s_band[q] & 255) / 255;
        for (int k = 0; k < n; k++) {
            int j = done[k], dv = (h << 10) / s[k].h;
            while (j < s[k].h && (j * dv + 3 * dv / 4) >> 10 < end)
                j++;
            draw(to, &t, &s[k], i * b.bh - KEEP, done[k], j);
            done[k] = j;
        }
    }
    return 1;
}

int tex_begin(void)
{
    s_raw = malloc(RAW_SIZE);
    s_band = malloc(BAND_SIZE * 4);
    return s_raw && s_band && disc_open();
}

/* from one colour to another, downwards */
void shade(uint16_t *to, int x, int y, int w, int h, uint16_t top, uint16_t bottom, uint32_t a0, uint32_t a1)
{
    static const uint8_t bayer[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
    for (int j = y < 0 ? -y : 0; j < h && y + j < HUD_H; j++) {
        /* 16 steps finer than the screen has, spread over neighbouring pixels */
        uint32_t f = (uint32_t)(j * 256 / (h > 1 ? h - 1 : 1)), al = (a0 * (256 - f) + a1 * f) >> 8;
        uint32_t r = ((top >> 11) * (256 - f) + (bottom >> 11) * f) >> 4, g = ((top >> 5 & 63) * (256 - f) + (bottom >> 5 & 63) * f) >> 4,
                 b = ((top & 31) * (256 - f) + (bottom & 31) * f) >> 4;
        for (int i = 0; i < w; i++) {
            uint32_t d = bayer[(j & 3) * 4 + (i & 3)];
            uint16_t c = (uint16_t)(((r + d) >> 4 > 31 ? 31 : (r + d) >> 4) << 11 | ((g + d) >> 4 > 63 ? 63 : (g + d) >> 4) << 5 | ((b + d) >> 4 > 31 ? 31 : (b + d) >> 4));
            uint16_t *q = to + (x + i) * HUD_H + HUD_H - 1 - (y + j);
            *q = al >= 32 ? c : hud_mix(*q, c, al);
        }
    }
}

/* ------------------------------------------------------------- places */

#define RGB HUD_RGB
#define WHITE RGB(255, 255, 255)
#define BLACK 1                           /* 0 is "as it is" */

enum { SHADE = 1, ONCE, FLIP, GLOW, ROW, COLUMN, TILES };
typedef struct { uint8_t how, a, b; const char *arc, *name; int16_t x, y, w, h; uint16_t c, d; } Layer;

#define SKY(c, d)                {SHADE, 32, 32, 0, 0, 0, 0, HUD_W, HUD_H, c, d}
#define FADE(y, h, c, a, b)      {SHADE, a, b, 0, 0, 0, y, HUD_W, h, c, c}
#define PIC(how, arc, name, x, y, w, h, tint) {how, 32, 0, arc, name, x, y, w, h, tint, 0}
#define SEQ "sequenceBGTexture.arc"

#define LAYERS 8
static const struct { uint16_t accent; Layer l[LAYERS]; } k_place[SCENES] = {
    [SCENE_GRASS] = {RGB(40, 150, 40), {
        SKY(RGB(48, 152, 248), RGB(200, 240, 255)),
        PIC(ROW, "bgB_0102.arc", "B_nohara_kumo_oku", -30, 134, 256, 64, 0),
        PIC(ONCE, "bgB_0102.arc", "B_nohara_yama_Y_boke", 206, 66, 84, 168, 0),
        PIC(ONCE, "bgB_0102.arc", "B_nohara_yama_G_boke", 12, 78, 84, 168, 0),
        PIC(ONCE, "bgB_0102.arc", "B_nohara_yama_R_boke", 252, 92, 84, 168, 0),
        PIC(ONCE, SEQ, "msk_BG20.tpl", -52, 104, 158, 131, 0),
        PIC(ONCE, SEQ, "msk_BG20.tpl", 250, 122, 158, 131, 0),
        PIC(ONCE, SEQ, "msk_BG00.tpl", 0, 188, 628, 54, 0),
    }},
    [SCENE_DESERT] = {RGB(208, 104, 24), {
        SKY(RGB(56, 160, 232), RGB(255, 232, 168)),
        PIC(ROW, "bgB_0402.arc", "B_sabaku_kumo1", -20, 40, 256, 64, WHITE),
        PIC(ONCE, "bgB_0402.arc", "B_sabaku_pyr2", 14, 128, 104, 52, 0),
        PIC(ONCE, "bgB_0402.arc", "B_sabaku_pyr1", 168, 84, 190, 96, 0),
        PIC(ROW, "bgB_0402.arc", "B_sabaku_sura_back", 0, 148, 160, 104, 0),
    }},
    [SCENE_SNOW] = {RGB(64, 112, 208), {
        SKY(RGB(88, 152, 232), RGB(232, 244, 255)),
        PIC(ONCE, "bgB_0702.arc", "B_yuki_yamaleft", 20, 84, 100, 200, 0),
        PIC(ONCE, "bgB_0702.arc", "B_yuki_yamaright", 238, 62, 110, 220, 0),
        PIC(ONCE, "bgB_0702.arc", "B_yuki_yamacenter", 194, 112, 84, 168, 0),
        PIC(ONCE, "bgB_0702.arc", "B_yuki_yamacenter", -34, 122, 84, 168, 0),
        {SHADE, 32, 32, 0, 0, 0, 198, HUD_W, 42, RGB(248, 252, 255), RGB(168, 200, 240)},
        {TILES, 14, 0, "bgA_0B02.arc", "kumoD", -20, -30, 150, 150, WHITE, 0},
    }},
    [SCENE_BEACH] = {RGB(0, 120, 176), {
        PIC(ONCE, "bgB_1002.arc", "B_kaigan_haikei", 0, -40, 320, 240, 0),
        PIC(ROW, "bgB_1002.arc", "B_kaigan_kumoA", -216, 66, 256, 200, 0),
        PIC(ROW, "bgB_1002.arc", "B_kishi_cap", 0, 158, 256, 128, 0),
        {SHADE, 24, 30, 0, 0, 0, 200, HUD_W, 40, RGB(56, 200, 232), RGB(0, 96, 184)},
    }},
    [SCENE_JUNGLE] = {RGB(104, 56, 160), {
        SKY(RGB(72, 184, 152), RGB(16, 88, 80)),
        PIC(ROW, "bgB_0602.arc", "B_daishizen_back", 0, 40, 200, 200, 0),
        PIC(ROW, "bgB_0602.arc", "B_daishizen_shodow", 0, 30, 256, 192, 0),
        PIC(ROW, "bgB_0602.arc", "B_bg_happa1", -60, -8, 512, 128, RGB(112, 255, 176)),
        PIC(ONCE, "bgA_0602.arc", "B_daishizen_tsuta", 0, 0, 64, 128, 0),
        PIC(FLIP, "bgA_0602.arc", "B_daishizen_tsuta", 262, -22, 64, 128, 0),
        PIC(ROW, "bgB_0602.arc", "B_bg_tree2", 0, 176, 512, 128, 0),
        FADE(176, 64, RGB(0, 40, 40), 0, 20),
    }},
    [SCENE_ROCK] = {RGB(136, 80, 40), {
        SKY(RGB(96, 160, 224), RGB(240, 232, 208)),
        PIC(ONCE, "bgB_0A02.arc", "B_iwaba_kaigan_kumo", -30, 34, 220, 56, WHITE),
        PIC(ONCE, "bgB_0A02.arc", "B_iwaba_kaigan_kumo", 170, 70, 200, 48, WHITE),
        PIC(ONCE, SEQ, "msk_BG10.tpl", -640, 88, 1000, 104, RGB(176, 176, 208)),
        PIC(ONCE, SEQ, "msk_BG10.tpl", -90, 116, 900, 94, 0),
        PIC(ONCE, SEQ, "msk_BG40.tpl", 0, 192, 628, 52, 0),
    }},
    [SCENE_SKY] = {RGB(224, 88, 152), {
        SKY(RGB(32, 120, 240), RGB(176, 228, 255)),
        PIC(ROW, "bgB_1002.arc", "B_kaigan_kumoA", -60, 40, 256, 230, RGB(216, 236, 255)),
        PIC(ROW, "bgB_1002.arc", "B_kaigan_kumoA", -190, 112, 256, 230, 0),
    }},
    [SCENE_LAVA] = {RGB(136, 24, 16), {
        SKY(RGB(32, 8, 24), RGB(240, 88, 16)),
        PIC(ONCE, "bgB_0A02.arc", "B_iwaba_kaigan_kumo", -60, 10, 260, 80, RGB(104, 24, 32)),
        PIC(ONCE, "bgB_0A02.arc", "B_iwaba_kaigan_kumo", 130, 52, 270, 70, RGB(128, 32, 32)),
        PIC(ROW, "bgB_3F02.arc", "B_obake_ki_cap", -40, 24, 420, 250, RGB(96, 24, 40)),
        {SHADE, 0, 26, 0, 0, 0, 150, HUD_W, 52, RGB(255, 96, 16), RGB(255, 96, 16)},
        {SHADE, 32, 32, 0, 0, 0, 202, HUD_W, 38, RGB(255, 208, 64), RGB(224, 56, 8)},
    }},
    [SCENE_HIGH] = {RGB(112, 72, 208), {
        PIC(ONCE, "bgB_5202.arc", "Hightest_backLong", 0, -60, 320, 420, 0),
        FADE(200, 40, RGB(40, 40, 160), 0, 12),
    }},
    [SCENE_CAVE] = {RGB(48, 96, 160), {
        PIC(TILES, "bgB_0302.arc", "B_chika_iwa2", 0, 0, 220, 220, 0),
        PIC(ONCE, "bgB_0302.arc", "B_chika_hashira1", 22, 0, 60, 240, 0),
        PIC(ONCE, "bgB_0302.arc", "B_chika_hashira1", 238, 0, 60, 240, 0),
        FADE(170, 70, RGB(0, 8, 32), 0, 24),
    }},
    [SCENE_CAVE_DESERT] = {RGB(168, 112, 32), {
        PIC(TILES, "bgB_0802.arc", "B_sabaku_chika_iwa2", 0, 0, 220, 220, 0),
        PIC(ONCE, "bgB_0802.arc", "B_sabaku_chika_hashira1", 22, 0, 60, 240, 0),
        PIC(ONCE, "bgB_0802.arc", "B_sabaku_chika_hashira1", 238, 0, 60, 240, 0),
        FADE(170, 70, RGB(32, 16, 0), 0, 24),
    }},
    [SCENE_CAVE_SNOW] = {RGB(32, 128, 144), {
        PIC(TILES, "bgB_0902.arc", "B_chika_iwa2", 0, 0, 220, 220, 0),
        PIC(ONCE, "bgB_0902.arc", "B_chika_hashira1", 22, 0, 60, 240, 0),
        PIC(ONCE, "bgB_0902.arc", "B_chika_hashira1", 238, 0, 60, 240, 0),
        FADE(170, 70, RGB(0, 24, 32), 0, 24),
    }},
    [SCENE_WATER] = {RGB(0, 104, 184), {
        PIC(ONCE, "bgB_0502.arc", "B_suicyu_haikei", 0, 0, 320, 240, 0),
        PIC(ROW, "bgB_0502.arc", "B_suicyu_cp", 0, 124, 256, 128, 0),
    }},
    [SCENE_TOWER] = {RGB(72, 104, 56), {
        PIC(TILES, "bgB_0202.arc", "B_toride_back_wall", 0, 0, 200, 200, 0),
        PIC(GLOW, "bgA_0202.arc", "B_toride_candlelight", -24, 18, 140, 140, RGB(255, 144, 40)),
        PIC(GLOW, "bgA_0202.arc", "B_toride_candlelight", 204, 18, 140, 140, RGB(255, 144, 40)),
        PIC(GLOW, "bgA_0202.arc", "B_toride_candlefire", 28, 66, 36, 42, RGB(255, 224, 112)),
        PIC(GLOW, "bgA_0202.arc", "B_toride_candlefire", 256, 66, 36, 42, RGB(255, 224, 112)),
        FADE(0, 50, BLACK, 16, 0),
        FADE(160, 80, BLACK, 0, 24),
    }},
    [SCENE_TOWER_DESERT] = {RGB(160, 104, 40), {
        PIC(TILES, "bgB_4F02.arc", "B_toride_sabaku_back_wall", 0, 0, 200, 200, 0),
        PIC(GLOW, "bgA_0202.arc", "B_toride_candlelight", -24, 18, 140, 140, RGB(255, 144, 40)),
        PIC(GLOW, "bgA_0202.arc", "B_toride_candlelight", 204, 18, 140, 140, RGB(255, 144, 40)),
        PIC(GLOW, "bgA_0202.arc", "B_toride_candlefire", 28, 66, 36, 42, RGB(255, 224, 112)),
        PIC(GLOW, "bgA_0202.arc", "B_toride_candlefire", 256, 66, 36, 42, RGB(255, 224, 112)),
        FADE(0, 50, BLACK, 16, 0),
        FADE(160, 80, BLACK, 0, 24),
    }},
    [SCENE_TOWER_LAVA] = {RGB(144, 40, 24), {
        PIC(TILES, "bgB_5102.arc", "B_toride_yogan_back_wall", 0, 0, 200, 200, 0),
        PIC(GLOW, "bgA_0202.arc", "B_toride_candlelight", -24, 18, 140, 140, RGB(255, 144, 40)),
        PIC(GLOW, "bgA_0202.arc", "B_toride_candlelight", 204, 18, 140, 140, RGB(255, 144, 40)),
        PIC(GLOW, "bgA_0202.arc", "B_toride_candlefire", 28, 66, 36, 42, RGB(255, 224, 112)),
        PIC(GLOW, "bgA_0202.arc", "B_toride_candlefire", 256, 66, 36, 42, RGB(255, 224, 112)),
        FADE(0, 50, BLACK, 16, 0),
        {SHADE, 0, 22, 0, 0, 0, 160, HUD_W, 80, RGB(224, 56, 8), RGB(224, 56, 8)},
    }},
    [SCENE_CASTLE] = {RGB(96, 80, 128), {
        PIC(TILES, "bgB_0E02.arc", "B_shiro_kabe", 0, 0, 220, 220, 0),
        PIC(COLUMN, "bgA_0E02.arc", "B_shiro_hashira", 6, 0, 80, 80, 0),
        PIC(COLUMN, "bgA_0E02.arc", "B_shiro_hashira", 234, 0, 80, 80, 0),
        PIC(GLOW, "bgA_0202.arc", "B_toride_candlelight", -24, 18, 140, 140, RGB(255, 144, 40)),
        PIC(GLOW, "bgA_0202.arc", "B_toride_candlelight", 204, 18, 140, 140, RGB(255, 144, 40)),
        PIC(GLOW, "bgA_0202.arc", "B_toride_candlefire", 28, 66, 36, 42, RGB(255, 224, 112)),
        PIC(GLOW, "bgA_0202.arc", "B_toride_candlefire", 256, 66, 36, 42, RGB(255, 224, 112)),
        FADE(150, 90, BLACK, 0, 24),
    }},
    [SCENE_CASTLE_LAVA] = {RGB(152, 40, 24), {
        PIC(TILES, "bgB_4002.arc", "B_shiro_yogan_kabe", 0, 0, 220, 220, 0),
        PIC(COLUMN, "bgA_4002.arc", "B_shiro_yogan_hashira", 6, 0, 80, 80, 0),
        PIC(COLUMN, "bgA_4002.arc", "B_shiro_yogan_hashira", 234, 0, 80, 80, 0),
        {SHADE, 0, 26, 0, 0, 0, 100, HUD_W, 104, RGB(232, 72, 8), RGB(232, 72, 8)},
        {SHADE, 32, 32, 0, 0, 0, 204, HUD_W, 36, RGB(255, 208, 64), RGB(224, 56, 8)},
    }},
    [SCENE_GHOST] = {RGB(96, 48, 144), {
        PIC(ONCE, "bgB_0F02.arc", "B_haikei", 0, -30, 320, 280, 0),
        PIC(ONCE, "bgB_0F02.arc", "B_ki", -70, 40, 200, 210, 0),
        PIC(FLIP, "bgB_0F02.arc", "B_ki", 190, 40, 200, 210, 0),
        FADE(170, 70, RGB(16, 0, 32), 0, 26),
    }},
};

static const uint8_t k_world[9] = {SCENE_GRASS, SCENE_DESERT, SCENE_SNOW, SCENE_BEACH, SCENE_JUNGLE, SCENE_ROCK, SCENE_SKY, SCENE_LAVA, SCENE_HIGH};

int scene_of_world(int world, int level)
{
    if (level == LEVEL_GHOST)
        return SCENE_GHOST;
    if (level == LEVEL_TOWER)
        return world == 1 ? SCENE_TOWER_DESERT : world == 7 ? SCENE_TOWER_LAVA : SCENE_TOWER;
    if (level == LEVEL_CASTLE)
        return world == 7 ? SCENE_CASTLE_LAVA : SCENE_CASTLE;
    return k_world[world >= 0 && world < 9 ? world : 0];
}

/* the place of a background, by the number in its file's name; -1: none of these */
int scene_of(uint32_t bg)
{
    static const struct { uint16_t bg; uint8_t scene; } k[] = {
        {0x0102, SCENE_GRASS}, {0x0104, SCENE_GRASS}, {0x0202, SCENE_TOWER}, {0x0302, SCENE_CAVE}, {0x0402, SCENE_DESERT}, {0x0502, SCENE_WATER},
        {0x0602, SCENE_JUNGLE}, {0x0702, SCENE_SNOW}, {0x0802, SCENE_CAVE_DESERT}, {0x0902, SCENE_CAVE_SNOW}, {0x0A02, SCENE_ROCK},
        {0x0B02, SCENE_SKY}, {0x0C02, SCENE_LAVA}, {0x0D02, SCENE_LAVA}, {0x0E02, SCENE_CASTLE}, {0x0F01, SCENE_GHOST}, {0x0F02, SCENE_GHOST},
        {0x1002, SCENE_BEACH}, {0x2202, SCENE_TOWER}, {0x2302, SCENE_TOWER_DESERT}, {0x2402, SCENE_TOWER}, {0x2502, SCENE_TOWER},
        {0x2602, SCENE_TOWER}, {0x2702, SCENE_TOWER_DESERT}, {0x2802, SCENE_TOWER}, {0x2902, SCENE_TOWER_LAVA}, {0x2A02, SCENE_CASTLE},
        {0x3102, SCENE_CASTLE_LAVA}, {0x3302, SCENE_CAVE}, {0x3402, SCENE_CASTLE}, {0x3F02, SCENE_GHOST}, {0x4002, SCENE_CASTLE_LAVA},
        {0x4102, SCENE_CASTLE}, {0x4202, SCENE_CASTLE}, {0x4302, SCENE_ROCK}, {0x4402, SCENE_CASTLE}, {0x4502, SCENE_SKY}, {0x4602, SCENE_DESERT},
        {0x4C02, SCENE_LAVA}, {0x4D02, SCENE_WATER}, {0x4E02, SCENE_JUNGLE}, {0x4F02, SCENE_TOWER_DESERT}, {0x5002, SCENE_TOWER},
        {0x5102, SCENE_TOWER_LAVA}, {0x5202, SCENE_HIGH}, {0x5302, SCENE_HIGH}, {0x5802, SCENE_SKY}, {0x5902, SCENE_CASTLE}, {0x5A02, SCENE_CASTLE},
        {0xA502, SCENE_CASTLE_LAVA},
    };
    for (unsigned i = 0; i < sizeof k / sizeof *k; i++)
        if (k[i].bg == bg)
            return k[i].scene;
    return -1;
}

uint16_t scene_accent(int scene) { return k_place[scene].accent; }

void scene_draw(uint16_t *to, int scene)
{
    const Layer *l = k_place[scene].l, *end = l + LAYERS;
    while (l < end && l->how) {
        if (l->how == SHADE) {
            shade(to, l->x, l->y, l->w, l->h, l->c == BLACK ? 0 : l->c, l->d == BLACK ? 0 : l->d, l->a, l->b);
            l++;
            continue;
        }
        Spot s[SPOTS];
        int n = 0;
        const Layer *f = l;               /* a picture used twice is read once, if they are apart */
        for (; l < end && l->how && l->how != SHADE && !strcmp(l->name, f->name) && (l == f || l->x >= l[-1].x + l[-1].w); l++)
            for (int y = l->y; y < HUD_H; y += l->h) {
                for (int x = l->x; x < HUD_W && n < SPOTS; x += l->w) {
                    if (x + l->w > 0)
                        s[n++] = (Spot){0, 0, 0, 0, x, y, l->w, l->h, l->how == FLIP, l->c, l->a};
                    if (l->how != ROW && l->how != TILES)
                        break;
                }
                if (l->how < COLUMN)
                    break;
            }
        tex_paint(to, f->arc, f->name, f->how == GLOW, s, n);
    }
}
