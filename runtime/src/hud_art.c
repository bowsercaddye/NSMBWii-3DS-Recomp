/* The pictures of the lower screen.
 *
 * Everything drawn comes from the player's own disc: the game has a photo of
 * every course (for choosing them with several players), a strip of scenery
 * for each world, icons of the items, and its fonts. Only colours and boxes
 * are the port's.
 *
 * A still picture of the page is kept (s_back); the numbers and the item are
 * drawn over a copy of it, and only where they changed. So a picture of the
 * game costs nothing here, most of the time. */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "runtime.h"
#include "hud_art.h"
#include "menu.h"

/* ------------------------------------------------- files of the disc */

typedef struct { uint64_t at; uint32_t len; } File;

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint32_t be16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }

/* the disc's table of files: entries {is a folder, name, offset / 4, length} */
static File disc_file(const uint8_t *t, uint32_t size, const char *name)
{
    File f = {0, 0};
    uint32_t n = be32(t + 8);
    for (uint32_t i = 1; i < n && n * 12 < size; i++) {
        const uint8_t *e = t + 12 * i;
        uint32_t s = n * 12 + (be32(e) & 0xFFFFFF);
        if (!e[0] && s < size && !strcmp((const char *)t + s, name)) {
            f.at = (uint64_t)be32(e + 4) << 2;
            f.len = be32(e + 8);
            break;                        /* English comes first */
        }
    }
    return f;
}

/* an archive: the same kind of table, offsets in bytes */
typedef struct { File f; uint8_t *t; uint32_t size; } Arc;

static int arc_open(Arc *a, File f)
{
    uint8_t h[16];
    a->f = f;
    if (!f.len || iso_read(f.at, h, 16) || be32(h) != 0x55AA382D)
        return 0;
    a->size = be32(h + 8);
    if (a->size > 0x10000 || !(a->t = malloc(a->size)))
        return 0;
    return !iso_read(f.at + be32(h + 4), a->t, a->size);
}

/* where a picture's pixels are in the disc; 0 without it */
static uint64_t arc_picture(const Arc *a, const char *name, uint32_t w, uint32_t h, uint32_t format)
{
    uint32_t n = a->t ? be32(a->t + 8) : 0;
    for (uint32_t i = 1; i < n; i++) {
        const uint8_t *e = a->t + 12 * i;
        uint32_t s = n * 12 + (be32(e) & 0xFFFFFF);
        if (e[0] || s >= a->size || strcmp((const char *)a->t + s, name))
            continue;
        uint64_t at = a->f.at + be32(e + 4);
        uint8_t p[64];
        if (iso_read(at, p, sizeof p))
            return 0;
        uint32_t im = be32(p + 12);       /* its first image's header */
        if (im > 48 || be16(p + im) != h || be16(p + im + 2) != w || be32(p + im + 4) != format)
            return 0;
        return at + be32(p + im + 8);
    }
    return 0;
}

/* ----------------------------------------------------------- pictures */

#define PHOTO_W 100
#define PHOTO_H 123
#define STRIP_H 42
#define BIG_W 30                          /* a letter of the big font, at half its size */
#define BIG_H 32
#define SMALL_W 18
#define SMALL_H 19
#define BIG_FROM ' '                      /* up to '_' */
#define BIG_N 64
#define SMALL_N 95

typedef struct { int w, h; uint16_t *p; } Icon;        /* RGB5A3 */
enum { I_LIFE = POWERS, I_COIN, I_STAR, I_GHOST, I_TOWER, I_CASTLE, I_SHIP, I_CANNON, ICONS };

static int s_ready;                       /* 1 once hud_art_load has worked */
static uint16_t *s_back, *s_screen;
static uint8_t *s_big, *s_small;          /* alpha, then brightness: 4 bits each */
static uint8_t s_big_w[BIG_N], s_small_w[SMALL_N];
static Icon s_icon[ICONS];
static Arc s_photos, s_strips;
static uint16_t *s_photo, *s_strip;       /* RGB565, by rows */
static volatile uint32_t s_pictures;      /* counts their changes; odd while they are read */
static int s_photo_ok, s_strip_ok;

/* A letter made smaller: every pixel is the mean of the ones it covers. */
static void shrink(const uint8_t *src, int sw, int sh, int stride, uint8_t *dst, int dw, int dh, int num, int den)
{
    for (int y = 0; y < dh; y++)
        for (int x = 0; x < dw; x++) {
            uint32_t a = 0, i = 0, n = 0;
            for (int v = y * den / num; v < ((y + 1) * den + num - 1) / num && v < sh; v++)
                for (int u = x * den / num; u < ((x + 1) * den + num - 1) / num && u < sw; u++) {
                    uint32_t p = src[v * stride + u], k = p >> 4;
                    a += k;
                    i += k * (p & 15);
                    n++;
                }
            dst[y * dw + x] = n ? (uint8_t)(((a + n / 2) / n) << 4 | (a ? (i + a / 2) / a : 0)) : 0;
        }
}

/* tiles of 8x4 bytes into rows */
static void untile8(const uint8_t *s, int w, int h, uint8_t *d)
{
    for (int y = 0; y < h; y += 4)
        for (int x = 0; x < w; x += 8)
            for (int v = 0; v < 4; v++, s += 8)
                memcpy(d + (y + v) * w + x, s, 8);
}

static int load_big(File f)
{
    enum { SHEETS = 96, WIDTHS = 1179744 + 16 };
    if (f.len != 1180732)                 /* the disc of another version */
        return 0;
    uint8_t *raw = malloc(8192), w[3 * BIG_N];
    if (!raw || iso_read(f.at + WIDTHS, w, sizeof w))
        return free(raw), 0;
    for (int i = 0; i < BIG_N; i++) {     /* one letter is one row of 64 x 64 */
        s_big_w[i] = (uint8_t)((w[3 * i + 2] + 1) / 2);
        if (iso_read(f.at + SHEETS + 4096 * (uint32_t)i, raw, 4096))
            return free(raw), 0;
        untile8(raw, 64, 64, raw + 4096);
        shrink(raw + 4096 + 64 + 1, 60, 63, 64, s_big + i * BIG_W * BIG_H, BIG_W, BIG_H, 1, 2);
    }
    free(raw);
    return 1;
}

static int load_small(File f)
{
    enum { SHEETS = 96, WIDTHS = 262240 + 16, ROW = 35 };
    if (f.len != 263236)
        return 0;
    uint8_t *raw = malloc(65536), w[3 * SMALL_N];
    if (!raw || iso_read(f.at + WIDTHS, w, sizeof w))
        return free(raw), 0;
    for (int i = 0; i < SMALL_N; i++) {
        if (i % ROW == 0) {
            if (iso_read(f.at + SHEETS + 32768 * (uint32_t)(i / ROW), raw, 32768))
                return free(raw), 0;
            untile8(raw, 1024, 32, raw + 32768);
        }
        s_small_w[i] = (uint8_t)((w[3 * i + 2] * 5 + 4) / 8);
        shrink(raw + 32768 + 1024 + 1 + 29 * (i % ROW), 28, 30, 1024, s_small + i * SMALL_W * SMALL_H, SMALL_W, SMALL_H, 5, 8);
    }
    free(raw);
    return 1;
}

static int load_icon(Icon *ic, const Arc *a, const char *name, int w, int h)
{
    uint64_t at = arc_picture(a, name, (uint32_t)w, (uint32_t)h, 5);
    uint32_t len = (uint32_t)(w * h * 2);
    uint8_t *raw = malloc(len);
    ic->p = malloc(len);
    if (!at || !raw || !ic->p || iso_read(at, raw, len)) {
        free(raw);
        free(ic->p);
        ic->p = NULL;
        return 0;
    }
    ic->w = w;
    ic->h = h;
    const uint8_t *s = raw;
    for (int y = 0; y < h; y += 4)
        for (int x = 0; x < w; x += 4)
            for (int k = 0; k < 16; k++, s += 2)
                ic->p[(y + (k >> 2)) * w + x + (k & 3)] = (uint16_t)be16(s);
    free(raw);
    return 1;
}

/* the kinds of course, from the font of small pictures: its third row */
static void load_signs(File f)
{
    enum { ROW = 256 * 4 * 2, FIRST = 16, ROWS = 9 };
    static const uint8_t col[5] = {2, 1, 0, 4, 3};     /* I_GHOST and on */
    uint8_t *raw = malloc(ROW * ROWS);
    if (raw && f.len == 262568 && !iso_read(f.at + 96 + ROW * FIRST, raw, ROW * ROWS))
        for (int i = 0; i < 5; i++) {
            Icon *ic = &s_icon[I_GHOST + i];
            if (!(ic->p = malloc(32 * 32 * 2)))
                break;
            ic->w = ic->h = 32;
            for (int y = 0; y < 32; y++)
                for (int x = 0; x < 32; x++) {
                    int u = x + 1 + 33 * col[i], v = y + 3;    /* the row starts at 67 */
                    ic->p[y * 32 + x] = (uint16_t)be16(raw + ((v >> 2) * 64 + (u >> 2)) * 32 + ((v & 3) * 4 + (u & 3)) * 2);
                }
        }
    free(raw);
}

int hud_art_load(void)
{
    uint8_t h[12], *t = NULL;
    Arc items = {0}, scene = {0};
    static const struct { uint8_t icon, size; const char *name; } k_items[] = {
        {POWER_SUPER, 64, "im_kinoko_02.tpl"}, {POWER_FIRE, 64, "im_fireFlower_02.tpl"}, {POWER_MINI, 64, "im_mameKinoko_02.tpl"},
        {POWER_PROPELLER, 64, "im_propeller_02.tpl"}, {POWER_PENGUIN, 64, "im_penguin_02.tpl"}, {POWER_ICE, 64, "im_iceFlower_02.tpl"},
    };
    s_back = malloc(HUD_W * HUD_H * 2);
    s_screen = malloc(HUD_W * HUD_H * 2);
    s_big = malloc(BIG_N * BIG_W * BIG_H);
    s_small = malloc(SMALL_N * SMALL_W * SMALL_H);
    s_photo = malloc(PHOTO_W * PHOTO_H * 2);
    s_strip = malloc(HUD_W * STRIP_H * 2);
    if (!s_back || !s_screen || !s_big || !s_small || !s_photo || !s_strip || iso_read(0x424, h, sizeof h))
        return 0;
    uint32_t size = be32(h + 4) << 2;
    if (!(t = malloc(size)) || iso_read((uint64_t)be32(h) << 2, t, size))
        return free(t), 0;
    int ok = load_big(disc_file(t, size, "mj2d01_marioFont_64_IA4.brfnt")) && load_small(disc_file(t, size, "mj2d00_MessageFont_32_I4.brfnt"));
    if (ok) {
        load_signs(disc_file(t, size, "mj2d00_PictureFont_32_RGBA8.brfnt"));
        if (arc_open(&items, disc_file(t, size, "stockItem.arc")))
            for (unsigned i = 0; i < sizeof k_items / sizeof *k_items; i++)
                load_icon(&s_icon[k_items[i].icon], &items, k_items[i].name, k_items[i].size, k_items[i].size);
        if (arc_open(&scene, disc_file(t, size, "gameScene.arc"))) {
            load_icon(&s_icon[I_LIFE], &scene, "im_marioIcon_01.tpl", 48, 48);
            load_icon(&s_icon[I_COIN], &scene, "im_coin_01.tpl", 40, 40);
            load_icon(&s_icon[I_STAR], &scene, "im_collectionCoin_01.tpl", 64, 64);
        }
        arc_open(&s_photos, disc_file(t, size, "MultiCorseSelectTexture.arc"));
        arc_open(&s_strips, disc_file(t, size, "preGame.arc"));
    }
    free(items.t);
    free(scene.t);
    free(t);
    s_ready = ok;
    return ok;
}

/* the sign of a course that has no number, and the end of its photo's name */
static int kind_of(int level, const char **name)
{
    static const struct { uint8_t file, icon; const char *name; } k[] = {
        {21, I_GHOST, "obake"}, {22, I_TOWER, "toride"}, {24, I_CASTLE, "shiro"}, {36, I_CANNON, "1"}, {38, I_SHIP, "hikousen"},
    };
    for (unsigned i = 0; i < sizeof k / sizeof *k; i++)
        if (k[i].file == level + 1) {
            *name = k[i].name;
            return k[i].icon;
        }
    return 0;
}

void hud_art_course(int world, int level)
{
    static int w0 = -1, l0 = -1;
    if (!s_ready || (world == w0 && level == l0))
        return;
    s_pictures++;
    __sync_synchronize();
    if (level != l0 || world != w0) {
        char name[48], number[12];
        const char *end = number;
        snprintf(number, sizeof number, "%d", level + 1);
        kind_of(level, &end);
        snprintf(name, sizeof name, "im_W%d_%s.tpl", world + 1, end);
        uint64_t at = arc_picture(&s_photos, name, PHOTO_W, PHOTO_H, 4);
        if (!at) {
            snprintf(name, sizeof name, "im_W%d_1.tpl", world + 1);
            at = arc_picture(&s_photos, name, PHOTO_W, PHOTO_H, 4);
        }
        enum { LEN = PHOTO_W * (PHOTO_H + 1) * 2 };
        uint8_t *raw = malloc(LEN), *s = raw;
        s_photo_ok = at && raw && !iso_read(at, raw, LEN);
        for (int y = 0; s_photo_ok && y < PHOTO_H; y += 4)
            for (int x = 0; x < PHOTO_W; x += 4)
                for (int i = 0; i < 16; i++, s += 2)
                    if (y + (i >> 2) < PHOTO_H)
                        s_photo[(y + (i >> 2)) * PHOTO_W + x + (i & 3)] = (uint16_t)be16(s);
        free(raw);
    }
    if (world != w0) {
        /* 798 x 42, RGBA8 in tiles of 4x4: 200 of them to a row, 80 fill the screen */
        static const uint8_t version[9] = {0, 1, 2, 1, 0, 0, 0, 1, 0};
        enum { ROW = 200 * 64, LEN = HUD_W / 4 * 64 };
        char name[48];
        snprintf(name, sizeof name, "im_worldBase_%d_%02d.tpl", world + 1, version[world]);
        uint64_t at = arc_picture(&s_strips, name, 798, STRIP_H, 6);
        uint8_t *raw = malloc(LEN);
        s_strip_ok = at && raw;
        for (int y = 0; s_strip_ok && y < STRIP_H; y += 4) {
            if (iso_read(at + (uint32_t)(y / 4) * ROW, raw, LEN))
                s_strip_ok = 0;
            for (int x = 0; x < HUD_W; x++)
                for (int v = 0; v < 4 && y + v < STRIP_H; v++) {
                    const uint8_t *p = raw + (x >> 2) * 64 + (v * 4 + (x & 3)) * 2;
                    s_strip[(y + v) * HUD_W + x] = (uint16_t)((p[1] >> 3) << 11 | (p[32] >> 2) << 5 | p[33] >> 3);
                }
        }
        free(raw);
    }
    w0 = world;
    l0 = level;
    __sync_synchronize();
    s_pictures++;
}

/* ------------------------------------------------------------ drawing */

#define RGB(r, g, b) (uint16_t)((r) >> 3 << 11 | (g) >> 2 << 5 | (b) >> 3)

static uint16_t *s_to;                    /* the picture being drawn on */

const uint16_t *hud_art_pixels(void) { return s_screen; }

/* a: 0 - 32 */
static uint16_t mix(uint16_t d, uint16_t s, uint32_t a)
{
    uint32_t dd = (d | (uint32_t)d << 16) & 0x07E0F81Fu, ss = (s | (uint32_t)s << 16) & 0x07E0F81Fu;
    dd = (dd + (((ss - dd) * a) >> 5)) & 0x07E0F81Fu;
    return (uint16_t)(dd | dd >> 16);
}

static void dot(int x, int y, uint16_t color, uint32_t a)
{
    if (a && (unsigned)x < HUD_W && (unsigned)y < HUD_H) {
        uint16_t *p = s_to + x * HUD_H + HUD_H - 1 - y;
        *p = a >= 32 ? color : mix(*p, color, a);
    }
}

/* how much of a pixel is inside a circle: 0 - 32 */
static uint32_t inside(int dx2, int dy2, int r2)       /* all in halves of a pixel */
{
    int d = dx2 * dx2 + dy2 * dy2, in = (r2 - 1) * (r2 - 1), out = (r2 + 1) * (r2 + 1);
    return r2 <= 0 || d >= out ? 0 : d <= in ? 32 : (uint32_t)(32 * (out - d) / (out - in));
}

static void box(int x, int y, int w, int h, int r, uint16_t color, uint32_t a)
{
    for (int i = 0; i < w; i++)
        for (int j = 0; j < h; j++) {
            int cx = i < r ? r - i : i >= w - r ? i - (w - r) + 1 : 0, cy = j < r ? r - j : j >= h - r ? j - (h - r) + 1 : 0;
            dot(x + i, y + j, color, cx && cy ? inside(2 * cx - 1, 2 * cy - 1, 2 * r) * a / 32 : a);
        }
}

static int letters(int x, int y, const char *s, uint16_t color, const uint8_t *font, const uint8_t *wide, int n, int gw, int gh)
{
    uint32_t cr = color >> 11, cg = color >> 5 & 63, cb = color & 31;
    for (; *s; s++) {
        int g = *s - ' ';
        if (g < 0 || g >= n)
            continue;
        if (font)
            for (int v = 0; v < gh; v++)
                for (int u = 0; u < gw; u++) {
                    uint32_t p = font[(g * gh + v) * gw + u], i = p & 15;
                    if (p >> 4)
                        dot(x + u, y + v, (uint16_t)(cr * i / 15 << 11 | cg * i / 15 << 5 | cb * i / 15), ((p >> 4) * 32 + 7) / 15);
                }
        x += wide[g];
    }
    return x;
}

static int big(int x, int y, const char *s, uint16_t color) { return letters(x, y, s, color, s_big, s_big_w, BIG_N, BIG_W, BIG_H); }
static int big_wide(const char *s) { return letters(0, 0, s, 0, NULL, s_big_w, BIG_N, 0, 0); }
static int small(int x, int y, const char *s, uint16_t color) { return letters(x, y, s, color, s_small, s_small_w, SMALL_N, SMALL_W, SMALL_H); }
static int small_wide(const char *s) { return letters(0, 0, s, 0, NULL, s_small_w, SMALL_N, 0, 0); }

/* an icon at any size, in one colour if that is not 0 */
static void icon(int x, int y, int w, int h, const Icon *ic, uint16_t color, uint32_t a)
{
    if (!ic->p || w <= 0 || h <= 0)
        return;
    int du = (ic->w << 8) / w, dv = (ic->h << 8) / h;
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            /* four points of what the pixel covers */
            uint32_t r = 0, g = 0, b = 0, t = 0;
            for (int k = 0; k < 4; k++) {
                int u = (i * du + (k & 1 ? 3 * du : du) / 4) >> 8, v = (j * dv + (k & 2 ? 3 * dv : dv) / 4) >> 8;
                uint32_t p = ic->p[v * ic->w + u], m = p & 0x8000 ? 8 : p >> 12;
                if (p & 0x8000)
                    r += m * (p >> 10 & 31), g += m * (p >> 5 & 31), b += m * (p & 31);
                else
                    r += m * (p >> 8 & 15) * 2, g += m * (p >> 4 & 15) * 2, b += m * (p & 15) * 2;
                t += m;
            }
            if (t)
                dot(x + i, y + j, color ? color : (uint16_t)((r / t) << 11 | (g / t) << 6 | (b / t)), t * a / 32);
        }
}

/* the colours of the worlds: the top of the page, its bottom, the frames; and the title's */
static const struct { uint16_t top, bottom, frame; } k_theme[10] = {
    {RGB(58, 160, 248), RGB(184, 236, 255), RGB(40, 150, 40)},       /* grass */
    {RGB(248, 160, 56), RGB(255, 232, 160), RGB(200, 96, 24)},       /* desert */
    {RGB(104, 168, 232), RGB(232, 248, 255), RGB(56, 120, 208)},     /* ice */
    {RGB(0, 136, 216), RGB(128, 240, 232), RGB(0, 128, 168)},        /* sea */
    {RGB(24, 112, 72), RGB(176, 224, 96), RGB(112, 56, 168)},        /* jungle */
    {RGB(120, 96, 80), RGB(224, 200, 160), RGB(128, 72, 32)},        /* mountains */
    {RGB(88, 136, 248), RGB(255, 224, 240), RGB(232, 96, 160)},      /* sky */
    {RGB(48, 8, 16), RGB(216, 64, 16), RGB(120, 16, 16)},            /* lava */
    {RGB(80, 56, 192), RGB(255, 160, 224), RGB(120, 72, 216)},       /* rainbow */
    {RGB(40, 120, 232), RGB(144, 216, 255), RGB(216, 32, 32)},
};
#define WHITE  RGB(255, 255, 255)
#define YELLOW RGB(255, 224, 48)
#define BLACK  0

static int s_theme = 9;                   /* of the page drawn last: the menu takes it too */

static void backdrop(int theme, int dark)
{
    uint16_t top = k_theme[theme].top, bottom = k_theme[theme].bottom;
    uint16_t row[HUD_H], light[HUD_H];
    for (int y = 0; y < HUD_H; y++) {
        row[y] = mix(top, bottom, (uint32_t)(y * 32 / (HUD_H - 1)));
        if (dark)
            row[y] = mix(row[y], BLACK, 18);
        light[y] = mix(row[y], WHITE, 4);
    }
    for (int x = 0; x < HUD_W; x++)       /* large dots, every other row moved by half */
        for (int y = 0; y < HUD_H; y++) {
            int v = y % 40 - 20, u = (x + (y / 40 & 1 ? 20 : 0)) % 40 - 20;
            s_to[x * HUD_H + HUD_H - 1 - y] = mix(row[y], light[y], inside(2 * u + 1, 2 * v + 1, 26));
        }
}

static void strip(int dark)
{
    int y0 = HUD_H - STRIP_H;
    for (int x = 0; x < HUD_W; x++)
        for (int y = 0; y < STRIP_H; y++)
            dot(x, y0 + y, s_strip_ok ? mix(s_strip[y * HUD_W + x], BLACK, (uint32_t)dark) : BLACK, s_strip_ok ? 32 : 12);
    box(0, y0 - 3, HUD_W, 3, 0, WHITE, 32);
}

static void photo(int x, int y, uint16_t frame)
{
    box(x - 4, y - 3, PHOTO_W + 12, PHOTO_H + 12, 8, BLACK, 10);
    box(x - 7, y - 7, PHOTO_W + 14, PHOTO_H + 14, 9, frame, 32);
    box(x - 4, y - 4, PHOTO_W + 8, PHOTO_H + 8, 6, WHITE, 32);
    for (int v = 0; v < PHOTO_H; v++)
        for (int u = 0; u < PHOTO_W; u++)
            dot(x + u, y + v, s_photo_ok ? s_photo[v * PHOTO_W + u] : RGB(40, 40, 48), 32);
}

/* WORLD 4-1, or a sign for its last part */
static void plaque(const HudView *v, int number)
{
    char t[24];
    const char *end;
    int sign = number ? kind_of(v->level, &end) : 0;
    snprintf(t, sizeof t, !number ? "WORLD %d" : sign ? "WORLD %d-" : "WORLD %d-%d", v->world + 1, v->level + 1);
    box(6, 5, HUD_W - 12, 34, 14, BLACK, 15);
    int x = big(16, 6, t, WHITE);
    if (sign)
        icon(x + 2, 6, 32, 32, &s_icon[sign], 0, 32);
}

static void item_box(int theme)
{
    int x = HUD_ITEM_X, y = HUD_ITEM_Y, w = HUD_ITEM_W;
    box(x + 3, y + 4, w, w, 18, BLACK, 10);
    box(x, y, w, w, 18, WHITE, 32);
    box(x + 3, y + 3, w - 6, w - 6, 15, k_theme[theme].frame, 32);
    box(x + 8, y + 8, w - 16, w - 16, 11, mix(k_theme[theme].frame, BLACK, 16), 32);
    box(x + 12, y + 10, w - 24, 10, 5, WHITE, 4);      /* a shine */
}

/* a multiplication sign; the fonts have none of this look */
static void times(int x, int y)
{
    enum { R = 6 };
    for (int pass = 0; pass < 2; pass++)
        for (int j = -R - 2; j <= R + 2; j++)
            for (int i = -R - 2; i <= R + 2; i++) {
                int p = abs(i - j), q = abs(i + j), along = p < q ? q : p, off = p < q ? p : q;
                if (pass ? off <= 2 && along <= 2 * R - 2 : off <= 5 && along <= 2 * R + 1)
                    dot(x + i, y + j, pass ? WHITE : BLACK, 32);
            }
}

static void lines(int x, int y, const char *const *t, int n)
{
    for (int i = 0; i < n; i++, y += 15)
        small(x + 84, y, t[2 * i + 1], WHITE), small(x, y, t[2 * i], YELLOW);
}

static void page(const HudView *v)
{
    static const char *const keys[] = {
        "Pad", "Move", "A / B", "Jump", "Y", "Run, fire", "X / L / R", "Spin", "START", "Pause", "SELECT", "Hold it for the menu",
    };
    int theme = v->page == HUD_TITLE ? 9 : v->world;
    s_theme = theme;
    s_to = s_back;
    backdrop(theme, v->page == HUD_LOADING);
    switch (v->page) {
    case HUD_TITLE: {
        const char *a = "for Nintendo 3DS", *b = "by cadster/bowsercaddy and spa";
        box(6, 4, HUD_W - 12, 84, 14, BLACK, 14);
        big((HUD_W - big_wide("NEW SUPER")) / 2, 3, "NEW SUPER", WHITE);
        big((HUD_W - big_wide("MARIO BROS. WII")) / 2, 28, "MARIO BROS. WII", YELLOW);
        small((HUD_W - small_wide(a)) / 2, 55, a, WHITE);
        small((HUD_W - small_wide(b)) / 2, 69, b, WHITE);
        box(20, 93, HUD_W - 40, 98, 14, BLACK, 14);
        lines(32, 97, keys, 6);
        strip(0);
        if (v->note)
            small((HUD_W - small_wide(v->note)) / 2, 208, v->note, YELLOW);
        break;
    }
    case HUD_LOADING:
        plaque(v, 1);
        photo(110, 52, k_theme[theme].frame);
        strip(10);
        big((HUD_W - big_wide("LOADING...")) / 2, 204, "LOADING...", WHITE);
        break;
    default:
        plaque(v, v->page == HUD_COURSE);
        photo(24, 57, k_theme[theme].frame);
        item_box(theme);
        strip(4);
        icon(8, 203, 34, 34, &s_icon[I_LIFE], 0, 32);
        icon(112, 205, 30, 30, &s_icon[I_COIN], 0, 32);
        small(HUD_W - 6 - small_wide("Hold SELECT:"), 201, "Hold SELECT:", WHITE);
        small(HUD_W - 6 - small_wide("menu"), 217, "menu", YELLOW);
        if (v->page == HUD_MAP) {
            const char *t = "X: view the map";
            small(HUD_ITEM_X + (HUD_ITEM_W - small_wide(t)) / 2, 152, t, WHITE);
            t = "A: play";
            small(HUD_ITEM_X + (HUD_ITEM_W - small_wide(t)) / 2, 168, t, WHITE);
        }
    }
}

int hud_art_draw(const HudView *v, int again, HudRect *r, int max)
{
    static HudView was;
    static uint32_t pictures = ~0u;
    static int moving, icon_of;           /* the item coming in (1 ..) or going (-1 ..) */
    int n = 0;
    if (!s_ready || max < 8)
        return 0;
    uint32_t now = s_pictures;
    if (now & 1)                          /* the course's pictures are being read */
        return 0;
    int all = again || now != pictures || v->page != was.page || (v->page != HUD_TITLE && (v->world != was.world || v->level != was.level));
    if (all) {
        page(v);
        memcpy(s_screen, s_back, HUD_W * HUD_H * 2);
        pictures = now;
        moving = 0;
        icon_of = v->item;
        r[n++] = (HudRect){0, 0, HUD_W, HUD_H};
    }
    s_to = s_screen;
#define PART(changed, x0, y0, w0, h0)                                                               \
    if (all || (changed)) {                                                                         \
        for (int x_ = (x0); !all && x_ < (x0) + (w0); x_++)                                         \
            memcpy(s_screen + x_ * HUD_H + HUD_H - (y0) - (h0), s_back + x_ * HUD_H + HUD_H - (y0) - (h0), (size_t)(h0) * 2); \
        if (!all)                                                                                   \
            r[n++] = (HudRect){x0, y0, w0, h0};
    char t[16];
    if (v->page != HUD_LOADING) {
        PART(v->fps10 != was.fps10, 236, 12, 74, 20)
            if (v->page != HUD_TITLE && v->fps10 > 0) {
                snprintf(t, sizeof t, "%d.%d fps", v->fps10 / 10, v->fps10 % 10);
                small(306 - small_wide(t), 12, t, WHITE);
            }
        }
    }
    if (v->page == HUD_COURSE || v->page == HUD_MAP) {
        PART(v->lives != was.lives, 42, 202, 68, 34)
            snprintf(t, sizeof t, "%d", v->lives);
            times(51, 222);
            big(60, 203, t, WHITE);
        }
        PART(v->coins != was.coins, 142, 202, 62, 34)
            snprintf(t, sizeof t, "%d", v->coins);
            times(150, 222);
            big(159, 203, t, WHITE);
        }
        if (v->page == HUD_COURSE)
            PART(memcmp(v->star, was.star, sizeof v->star), HUD_ITEM_X, 154, HUD_ITEM_W, 32)
                for (int i = 0; i < 3; i++) {
                    int x = HUD_ITEM_X + 1 + 32 * i;
                    if (v->star[i])
                        icon(x, 155, 30, 30, &s_icon[I_STAR], 0, 32);
                    else
                        icon(x, 155, 30, 30, &s_icon[I_STAR], BLACK, 12);
                }
            }
        if (!all && v->item != was.item) {
            moving = v->item ? 1 : -1;
            icon_of = v->item ? v->item : was.item;
        }
        enum { ROOM = HUD_ITEM_W - 16 };
        PART(moving, HUD_ITEM_X + 8, HUD_ITEM_Y + 8, ROOM, ROOM)
            static const uint8_t in[] = {30, 60, 78, 74, 66, 64}, out[] = {70, 60, 40, 20, 0};
            int s = 64;
            if (moving > 0) {
                s = in[moving - 1];
                moving = moving < (int)sizeof in ? moving + 1 : 0;
            } else if (moving < 0) {
                s = out[-moving - 1];
                moving = -moving < (int)sizeof out ? moving - 1 : 0;
            } else if (!v->item) {
                s = 0;
            }
            if (s)
                icon(HUD_ITEM_X + (HUD_ITEM_W - s) / 2, HUD_ITEM_Y + (HUD_ITEM_W - s) / 2, s, s, &s_icon[icon_of], 0, 32);
        }
    }
    was = *v;
    return n;
}

/* The menu: the same letters and buttons the text screen has, drawn with the
 * colours of the page it was opened over. */
int hud_art_menu(const MenuScreen *m, int again)
{
    static MenuScreen was;
    if (!s_ready || (!again && !memcmp(&was, m, sizeof was)))
        return 0;
    was = *m;
    s_to = s_screen;
    backdrop(s_theme, 1);
    uint16_t frame = k_theme[s_theme].frame;
    for (int r = 0; r < 30; r++)
        for (int c = 0, e; c < 40; c = e) {
            int color = m->color[r][c];
            char t[44];
            if (color == MC_BUTTON || color == MC_ON || color == MC_FOCUS) {
                for (e = c; e < 40 && m->color[r][e] == color; e++) {}
                if (r % 30 == 0 || r > 27 || m->color[r - 1][c] == color)
                    continue;             /* its other rows */
                int a = c, b = e, x = c * 8, w = (e - c) * 8, y = r * 8;
                while (a < b && m->ch[r + 1][a] == ' ') a++;
                while (b > a && m->ch[r + 1][b - 1] == ' ') b--;
                snprintf(t, sizeof t, "%.*s", b - a, &m->ch[r + 1][a]);
                if (small_wide(t) > w - 8)
                    x -= 4, w += 8;
                box(x, y, w, 24, 8, WHITE, 32);
                box(x + 2, y + 2, w - 4, 20, 6, color == MC_FOCUS ? YELLOW : color == MC_ON ? RGB(24, 168, 56) : mix(frame, BLACK, 8), 32);
                small(x + (w - small_wide(t)) / 2, y + 3, t, color == MC_FOCUS ? BLACK : WHITE);
                continue;
            }
            if (m->ch[r][c] == ' ') {
                e = c + 1;
                continue;
            }
            /* a line, or in the table of numbers a column of it */
            int gap = color == MC_TEXT ? 2 : 40, n = 0;
            for (e = c; e < 40 && m->color[r][e] == color; e++)
                if (m->ch[r][e] != ' ')
                    n = e + 1 - c;
                else if (e + 1 - c - n >= gap)
                    break;
            snprintf(t, sizeof t, "%.*s", n, &m->ch[r][c]);
            int w = small_wide(t), y = r * 8 - 5 + (r < 2 ? -3 : r == 17 ? 3 : r == 28 ? 2 : 0);
            int x = color == MC_TITLE ? c * 8 + (n * 8 - w) / 2 : color == MC_TEXT && c > 16 ? 296 - w : c * 8 + 2;
            small(x, y, t, color == MC_TITLE ? YELLOW : color == MC_NOTE ? RGB(160, 232, 255) : WHITE);
        }
    return 1;
}
