/* The pictures of the lower screen, laid out as in New Super Mario Bros. 2.
 *
 * The icons, the letters and the scenery (hud_scene.c) come from the player's
 * own disc; the paper, the frames and the bars are drawn here.
 *
 * What stands still on a page is kept (s_back). Over a copy of it goes the
 * rest, drawn again only where it changed, so most pictures of the game cost
 * nothing here. */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "runtime.h"
#include "hud_art.h"
#include "hud_scene.h"

#define BIG_W 30                          /* a letter of the big font, at half its size */
#define BIG_H 32
#define SMALL_W 18
#define SMALL_H 19
#define NUM_W 24                          /* the figures of the big font, at 3/8 */
#define NUM_H 24
#define BIG_FROM ' '                      /* up to '_' */
#define BIG_N 64
#define SMALL_N 95

enum { I_COIN = POWERS, I_STAR, I_GOAL, I_FLAG, I_GHOST, I_TOWER, I_CASTLE, I_SHIP, I_CANNON,
       I_WHO, I_BUTTON = I_WHO + 4, ICONS };

static int s_ready;                       /* 1 once hud_art_load has worked */
static uint16_t *s_back, *s_screen;
static uint8_t *s_big, *s_small;          /* alpha, then brightness: 4 bits each */
static uint8_t s_big_w[BIG_N], s_small_w[SMALL_N];
static uint8_t s_num[10 * NUM_W * NUM_H];
static Tex s_icon[ICONS];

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

static int load_big(DiscFile f)
{
    enum { SHEETS = 96, WIDTHS = 1179744 + 16 };
    if (f.len != 1180732)                 /* the disc of another version */
        return 0;
    uint8_t *raw = malloc(8192), w[3 * BIG_N];
    if (!raw || iso_read_aside(f.at + WIDTHS, w, sizeof w))
        return free(raw), 0;
    for (int i = 0; i < BIG_N; i++) {     /* one letter is one row of 64 x 64 */
        s_big_w[i] = (uint8_t)((w[3 * i + 2] + 1) / 2);
        if (iso_read_aside(f.at + SHEETS + 4096 * (uint32_t)i, raw, 4096))
            return free(raw), 0;
        untile8(raw, 64, 64, raw + 4096);
        shrink(raw + 4096 + 64 + 1, 60, 63, 64, s_big + i * BIG_W * BIG_H, BIG_W, BIG_H, 1, 2);
        int d = i + BIG_FROM - '0';
        if (d >= 0 && d < 10)
            shrink(raw + 4096 + 64 + 1, 60, 63, 64, s_num + d * NUM_W * NUM_H, NUM_W, NUM_H, 3, 8);
    }
    free(raw);
    return 1;
}

static int load_small(DiscFile f)
{
    enum { SHEETS = 96, WIDTHS = 262240 + 16, ROW = 35 };
    if (f.len != 263236)
        return 0;
    uint8_t *raw = malloc(65536), w[3 * SMALL_N];
    if (!raw || iso_read_aside(f.at + WIDTHS, w, sizeof w))
        return free(raw), 0;
    for (int i = 0; i < SMALL_N; i++) {
        if (i % ROW == 0) {
            if (iso_read_aside(f.at + SHEETS + 32768 * (uint32_t)(i / ROW), raw, 32768))
                return free(raw), 0;
            untile8(raw, 1024, 32, raw + 32768);
        }
        s_small_w[i] = (uint8_t)((w[3 * i + 2] * 5 + 4) / 8);
        shrink(raw + 32768 + 1024 + 1 + 29 * (i % ROW), 28, 30, 1024, s_small + i * SMALL_W * SMALL_H, SMALL_W, SMALL_H, 5, 8);
    }
    free(raw);
    return 1;
}

/* made smaller: each pixel the mean of those it covers */
static void smaller(Tex *t, int w, int h)
{
    Tex n = {w, h, malloc((size_t)(w * h) * 4)};
    if (!t->p || !n.p)
    {
        free(n.p);
        return;
    }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int u0 = x * t->w / w, u1 = (x + 1) * t->w / w, v0 = y * t->h / h, v1 = (y + 1) * t->h / h;
            uint32_t r = 0, g = 0, b = 0, a = 0, k = (uint32_t)((u1 - u0) * (v1 - v0));
            for (int v = v0; v < v1; v++)
                for (int u = u0; u < u1; u++) {
                    uint32_t p = t->p[v * t->w + u], m = p & 255;
                    r += (p >> 24) * m;
                    g += (p >> 16 & 255) * m;
                    b += (p >> 8 & 255) * m;
                    a += m;
                }
            n.p[y * w + x] = a ? r / a << 24 | g / a << 16 | b / a << 8 | a / k : 0;
        }
    tex_free(t);
    *t = n;
}

/* the kinds of course, from the font of small pictures: its third row */
static void load_signs(DiscFile f)
{
    enum { ROW = 256 * 4 * 2, FIRST = 16, ROWS = 9 };
    static const uint8_t col[5] = {2, 1, 0, 4, 3};     /* I_GHOST and on */
    uint8_t *raw = malloc(ROW * ROWS);
    if (raw && f.len == 262568 && !iso_read_aside(f.at + 96 + ROW * FIRST, raw, ROW * ROWS))
        for (int i = 0; i < 5; i++) {
            Tex *ic = &s_icon[I_GHOST + i];
            if (!(ic->p = malloc(32 * 32 * 4)))
                break;
            ic->w = ic->h = 32;
            for (int y = 0; y < 32; y++)
                for (int x = 0; x < 32; x++) {
                    int u = x + 1 + 33 * col[i], v = y + 3;    /* the row starts at 67 */
                    ic->p[y * 32 + x] = rgb5a3(be16(raw + ((v >> 2) * 64 + (u >> 2)) * 32 + ((v & 3) * 4 + (u & 3)) * 2));
                }
        }
    free(raw);
}

int hud_art_load(void)
{
    static const struct { uint8_t icon, w, h; const char *arc, *name; } k[] = {
        {POWER_SUPER, 64, 64, "stockItem.arc", "im_kinoko_02.tpl"}, {POWER_FIRE, 64, 64, "stockItem.arc", "im_fireFlower_02.tpl"},
        {POWER_MINI, 64, 64, "stockItem.arc", "im_mameKinoko_02.tpl"}, {POWER_PROPELLER, 64, 64, "stockItem.arc", "im_propeller_02.tpl"},
        {POWER_PENGUIN, 64, 64, "stockItem.arc", "im_penguin_02.tpl"}, {POWER_ICE, 64, 64, "stockItem.arc", "im_iceFlower_02.tpl"},
        {I_COIN, 30, 30, "gameScene.arc", "im_coin_01.tpl"}, {I_STAR, 36, 36, "gameScene.arc", "im_collectionCoin_01.tpl"},
        {I_GOAL, 26, 26, "miniGameWire.arc", "im_koopaMark_00.tpl"}, {I_FLAG, 25, 18, "corseSelectUIGuide.arc", "im_middleFlagSkull_05.tpl"},
        {I_WHO, 34, 34, "gameScene.arc", "im_marioIcon_01.tpl"}, {I_WHO + 1, 30, 36, "gameScene.arc", "im_luijiIcon_01.tpl"},
        {I_WHO + 2, 34, 34, "gameScene.arc", "im_kinopioIcon_Blue_01.tpl"}, {I_WHO + 3, 34, 34, "gameScene.arc", "im_kinopioIcon_Yellow_01.tpl"},
        {I_BUTTON, 84, 28, "fileSelectPlayer.arc", "im_graButton_350_120_00.tpl"},
    };
    s_back = malloc(HUD_W * HUD_H * 2);
    s_screen = calloc(1, HUD_W * HUD_H * 2);
    s_big = malloc(BIG_N * BIG_W * BIG_H);
    s_small = malloc(SMALL_N * SMALL_W * SMALL_H);
    if (!s_back || !s_screen || !s_big || !s_small || !tex_begin())
        return 0;
    if (!load_big(disc_file("mj2d01_marioFont_64_IA4.brfnt")) || !load_small(disc_file("mj2d00_MessageFont_32_I4.brfnt")))
        return 0;
    load_signs(disc_file("mj2d00_PictureFont_32_RGBA8.brfnt"));
    for (unsigned i = 0; i < sizeof k / sizeof *k; i++)
        if (tex_load(&s_icon[k[i].icon], k[i].arc, k[i].name))
            smaller(&s_icon[k[i].icon], k[i].w, k[i].h);
    s_ready = 1;
    return 1;
}

/* the sign of a course that has no number */
static int kind_of(int level)
{
    static const uint8_t k[][2] = {{21, I_GHOST}, {22, I_TOWER}, {24, I_CASTLE}, {36, I_CANNON}, {38, I_SHIP}};
    for (unsigned i = 0; i < sizeof k / sizeof *k; i++)
        if (k[i][0] == level + 1)
            return k[i][1];
    return 0;
}

/* ------------------------------------------------------------ drawing */

#define RGB HUD_RGB
#define mix hud_mix
#define WHITE  RGB(255, 255, 255)
#define YELLOW RGB(255, 224, 48)
#define BLACK  0

static uint16_t *s_to;                    /* the picture being drawn on */

const uint16_t *hud_art_pixels(void) { return s_screen; }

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

/* 24 bits of colour on a screen of 16: the rest is spread over the neighbours */
static uint16_t fine(int x, int y, uint32_t c)
{
    static const uint8_t k[16] = {0, 4, 1, 5, 6, 2, 7, 3, 1, 5, 0, 4, 7, 3, 6, 2};
    uint32_t d = k[(y & 3) * 4 + (x & 3)], r = (c >> 16) + d, g = (c >> 8 & 255) + d, b = (c & 255) + d;
    r = r > 255 ? 31 : r >> 3;
    g = g > 255 ? 31 : g >> 3;
    b = b > 255 ? 31 : b >> 3;
    return (uint16_t)(r << 11 | g << 6 | (g >> 4) << 5 | b);
}

static uint32_t between(uint32_t c, uint32_t d, int i, int n)      /* 0xRRGGBB */
{
    uint32_t r = 0;
    for (int k = 0; k < 24; k += 8)
        r |= (uint32_t)((int)(c >> k & 255) + ((int)(d >> k & 255) - (int)(c >> k & 255)) * i / n) << k;
    return r;
}

/* round corners, and from one colour above to another below */
static void plate(int x, int y, int w, int h, int r, uint32_t top, uint32_t low)
{
    for (int j = 0; j < h; j++) {
        uint32_t c = between(top, low, j, h);
        for (int i = 0; i < w; i++) {
            int cx = i < r ? r - i : i >= w - r ? i - (w - r) + 1 : 0, cy = j < r ? r - j : j >= h - r ? j - (h - r) + 1 : 0;
            dot(x + i, y + j, fine(x + i, y + j, c), cx && cy ? inside(2 * cx - 1, 2 * cy - 1, 2 * r) : 32);
        }
    }
}

/* `low`: the colour at the foot of the letters */
static int letters2(int x, int y, const char *s, uint16_t color, uint16_t low, const uint8_t *font, const uint8_t *wide, int n, int gw, int gh)
{
    for (; *s; s++) {
        int g = *s - ' ';
        if (g < 0 || g >= n)
            continue;
        if (font)
            for (int v = 0; v < gh; v++) {
                uint16_t c = low == color ? color : mix(color, low, (uint32_t)(v * 32 / gh));
                uint32_t cr = c >> 11, cg = c >> 5 & 63, cb = c & 31;
                for (int u = 0; u < gw; u++) {
                    uint32_t p = font[(g * gh + v) * gw + u], i = p & 15;
                    if (p >> 4)
                        dot(x + u, y + v, (uint16_t)(cr * i / 15 << 11 | cg * i / 15 << 5 | cb * i / 15), ((p >> 4) * 32 + 7) / 15);
                }
            }
        x += wide[g];
    }
    return x;
}

static int letters(int x, int y, const char *s, uint16_t color, const uint8_t *font, const uint8_t *wide, int n, int gw, int gh)
{
    return letters2(x, y, s, color, color, font, wide, n, gw, gh);
}

/* the small letters without their edge */
static void plain(int x, int y, const char *s, uint16_t color)
{
    for (; *s; s++) {
        const uint8_t *g = s_small + (*s - ' ') * SMALL_W * SMALL_H;
        for (int i = 0; i < SMALL_W * SMALL_H; i++)
            dot(x + i % SMALL_W, y + i / SMALL_W, color, ((uint32_t)(g[i] >> 4) * (g[i] & 15) * 32 + 112) / 225);
        x += s_small_w[*s - ' '];
    }
}

/* n figures, `step` apart */
static void figures(int x, int y, int value, int n, int step)
{
    for (int i = n - 1; i >= 0; i--, value /= 10) {
        const uint8_t *g = s_num + value % 10 * NUM_W * NUM_H;
        int at = x + i * step + (step - s_big_w[value % 10 + '0' - BIG_FROM] * 3 / 4) / 2;
        for (int k = 0; k < NUM_W * NUM_H; k++)
            if (g[k] >> 4)
                dot(at + k % NUM_W, y + k / NUM_W, mix(BLACK, WHITE, ((g[k] & 15) * 32u + 7) / 15), ((g[k] >> 4) * 32u + 7) / 15);
    }
}

static int big(int x, int y, const char *s, uint16_t color) { return letters(x, y, s, color, s_big, s_big_w, BIG_N, BIG_W, BIG_H); }
static int small(int x, int y, const char *s, uint16_t color) { return letters(x, y, s, color, s_small, s_small_w, SMALL_N, SMALL_W, SMALL_H); }
static int big_wide(const char *s) { return letters(0, 0, s, 0, NULL, s_big_w, BIG_N, 0, 0); }
static int small_wide(const char *s) { return letters(0, 0, s, 0, NULL, s_small_w, SMALL_N, 0, 0); }

static void icon(int x, int y, int w, int h, int i, uint16_t color, uint32_t a)
{
    tex_draw(s_to, &s_icon[i], 0, 0, s_icon[i].w, s_icon[i].h, x, y, w, h, 0, color, a);
}

/* a frame of the game's windows, its corners as they are */
static void frame(int i, int e, int x, int y, int w, int h, uint16_t color)
{
    const Tex *t = &s_icon[i];
    int sx[4] = {0, e, t->w - e, t->w}, sy[4] = {0, e, t->h - e, t->h}, dx[4] = {0, e, w - e, w}, dy[4] = {0, e, h - e, h};
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++)
            tex_draw(s_to, t, sx[c], sy[r], sx[c + 1] - sx[c], sy[r + 1] - sy[r], x + dx[c], y + dy[r], dx[c + 1] - dx[c], dy[r + 1] - dy[r], 0, color, 32);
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

/* -------------------------------------------------------------- pages */

#define MARGIN 8
#define HEAD_H 39                         /* the strip with the name and the lives */
#define TRACK_L 42                        /* the line that stands for the course: from here */
#define TRACK_R 276                       /* to here, in the middle of its bar */
#define TRACK_Y 69
#define TRACK_AT(k) (TRACK_L + (TRACK_R - 24 - TRACK_L) * (k) / 1000)
#define STAR_X(i) (45 + 52 * (i))         /* the star coins */
#define STAR_Y 118
#define SCORE_X 20
#define SCORE_Y 166
#define SCORE_W 157
#define SCORE_H 33
#define FOOT_Y 209
#define BEST_X 100
#define BEST_W 124
#define VIEW_X 19                         /* on the map: the world's scenery */
#define VIEW_Y 54
#define VIEW_W 152
#define VIEW_H 80
#define ITEM_AT(v) ((v)->page == HUD_MAP ? 70 : HUD_ITEM_Y)

static uint16_t s_accent;                 /* the colour of the page drawn last: the menu takes it too */

static void centre(int y, const char *t, uint16_t color) { small((HUD_W - small_wide(t)) / 2, y, t, color); }

/* The scenery out of focus and a little darker below, so that what is in front
 * of it stands out. Twice the mean of five pixels, in both directions; what a
 * colour of 16 bits cannot hold is spread over the neighbours. */
static void soften(uint16_t *p)
{
    static uint16_t line[HUD_W + 4];
    for (int pass = 0; pass < 4; pass++) {
        int along = pass & 1, n = along ? HUD_H : HUD_W, lines = along ? HUD_W : HUD_H, step = along ? 1 : HUD_H, next = along ? HUD_H : 1;
        for (int l = 0; l < lines; l++) {
            uint16_t *q = p + l * next;
            for (int i = 0; i < n + 4; i++)
                line[i] = q[(i < 2 ? 0 : i > n + 1 ? n - 1 : i - 2) * step];
            uint32_t rb = 0, g = 0;
            for (int i = 0; i < 4; i++)
                rb += (line[i] & 0xF800u) << 5 | (line[i] & 31), g += line[i] >> 5 & 63;
            for (int i = 0; i < n; i++) {
                rb += (line[i + 4] & 0xF800u) << 5 | (line[i + 4] & 31);
                g += line[i + 4] >> 5 & 63;
                uint32_t up = (uint32_t)(i * 2 + l) % 5;
                q[i * step] = (uint16_t)(((rb >> 16) + up) / 5 << 11 | (g + up) / 5 << 5 | ((rb & 0xFFFF) + up) / 5);
                rb -= (line[i] & 0xF800u) << 5 | (line[i] & 31);
                g -= line[i] >> 5 & 63;
            }
        }
    }
    shade(p, 0, 150, HUD_W, HUD_H - 150, BLACK, BLACK, 0, 11);
}

/* Every world has colours and a pattern of its own: stripes for the grass land,
 * then dunes, snow, waves, bubbles of the poisoned jungle, mountains, clouds,
 * flames and stars. What lies on the paper has the greys of the original,
 * multiplied by `on`. All 0xRRGGBB. */
typedef struct { uint32_t paper, mark, head, head_low, foot, foot_low, on; } Theme;
static const Theme k_theme[9] = {
    {0xE8F6D6, 0xD2EBB4, 0x62C04C, 0x2C8C34, 0x58B446, 0x1F7029, 0xF2FCEA},
    {0xFFEFC8, 0xF7DA9C, 0xDE9A48, 0xA45A1C, 0xE0A04C, 0x9A5016, 0xFFF6E2},
    {0xCDE4FA, 0xF4FAFF, 0x78B6F0, 0x3A72C6, 0x6CAAEA, 0x2C5CAC, 0xF2F8FF},
    {0xD2F4F1, 0xA6E2E2, 0x34C2CC, 0x087E9E, 0x2CB6C2, 0x066C8C, 0xEEFCFC},
    {0xE2D6F2, 0xC8B2E6, 0x9068C6, 0x54308C, 0x845CBA, 0x44247A, 0xF8F2FF},
    {0xF0E2CE, 0xDFC9A8, 0xBC8A5A, 0x7A4C28, 0xB07E50, 0x6A3E1E, 0xFCF4EA},
    {0xFFDCEB, 0xFFF6FA, 0xF490BE, 0xC84A86, 0xEC82B2, 0xB43C76, 0xFFF4F9},
    {0x5A2420, 0x8A3820, 0x4C1814, 0x240A08, 0xF07020, 0xA02408, 0xF4DACC},
    {0x2C2864, 0x6E66C0, 0x7450D8, 0x38248C, 0x6A48CC, 0x2E1C78, 0xE2DEFA},
};
static const Theme *s_theme = k_theme;

static uint32_t on(uint32_t c)
{
    uint32_t r = 0;
    for (int k = 0; k < 24; k += 8)
        r |= (c >> k & 255) * (s_theme->on >> k & 255) / 255 << k;
    return r;
}

/* is this point of the paper in the pattern? In halves of a pixel, from 0 up. */
static int marked(int world, int x, int y)
{
    int u, v, d;
    switch (world) {
    default:                              /* stripes */
        return (2 * x + y) % 32 < 15;
    case 1:                               /* dunes: every other hill of a wave is turned over */
        u = (x + y / 3) % 128, d = u % 64 - 32, v = (32 * 32 - d * d) * 12 / 1024;
        return (y + (u < 64 ? v : -v) + 512) % 48 < 22;
    case 2:                               /* flakes, large and small */
        v = y % 104, u = (x + (v < 52 ? 0 : 52)) % 104 - 52, v = v % 52 - 26;
        d = abs(u) < 26 ? u * u + v * v : 9999;
        return d < 110 || (abs(u) > 38 && (52 - abs(u)) * (52 - abs(u)) + v * v < 22);
    case 3:                               /* waves, one row of circles over the other */
        for (int row = y / 20, k = 0; k < 3; k++) {
            v = y - (row + 1 - k) * 20 - 20, u = (x + ((row + 1 - k) & 1) * 40) % 80 - 40;
            d = u * u + v * v;
            if (v <= 0 && d < 40 * 40)
                return d > 34 * 34 || (d < 25 * 25 && d > 19 * 19);
        }
        return 0;
    case 4:                               /* bubbles */
        v = y % 136, u = (x + (v < 68 ? 0 : 60)) % 120 - 60, v = v % 68 - 34;
        d = u * u + v * v;
        if (d < 26 * 26)
            return d > 20 * 20 || (u + 8) * (u + 8) + (v + 8) * (v + 8) < 20;
        u = abs(u) - 46, d = u * u + (v - 14) * (v - 14);
        return d < 9 * 9;
    case 5:                               /* mountains */
        return (y + abs(x % 72 - 36)) % 40 < 18;
    case 6:                               /* clouds */
        v = y % 112, u = (x + (v < 56 ? 0 : 76)) % 152 - 76, v = v % 56 - 32;
        return v < 12 && (u * u + v * v < 20 * 20 || (u + 24) * (u + 24) + (v - 2) * (v - 2) < 14 * 14 || (u - 25) * (u - 25) + (v - 1) * (v - 1) < 15 * 15);
    case 7:                               /* flames */
        u = x % 56 - 28, v = (28 - abs(u)) * (28 - abs(u)) / 22;
        return (y + v + (x / 56 & 1) * 14) % 72 < 32;
    case 8:                               /* stars */
        v = y % 128, u = (x + (v < 64 ? 0 : 58)) % 116 - 58, v = v % 64 - 32;
        if ((abs(u) + 3) * (abs(v) + 3) < 70 && abs(u) < 18 && abs(v) < 18)
            return 1;
        u = abs(u) - 42;
        return u * u + (v - 18) * (v - 18) < 12;
    }
}

/* paper with the world's pattern, a strip across the top and a bar along the foot */
static void paper(int world)
{
    s_theme = &k_theme[world >= 0 && world < 9 ? world : 0];
    const Theme *t = s_theme;
    for (int x = 0; x < HUD_W; x++)
        for (int y = 0; y < HUD_H; y++) {
            int in = 0, dark = 0, e = x < HUD_W - 1 - x ? x : HUD_W - 1 - x;
            for (int k = 0; k < 4; k++)
                in += marked(world, 2 * x + (k & 1), 2 * y + (k >> 1));
            uint32_t c;
            if (y < HEAD_H - 2) {         /* the pattern again, just to be seen */
                c = between(t->head, t->head_low, y, HEAD_H - 2);
                c = between(c, 0xFFFFFF, in, 40);
            } else if (y < HEAD_H) {
                c = between(t->head_low, 0, 1, 3);
            } else {                      /* the shadow of the strip, and of the edges */
                c = between(t->paper, t->mark, in, 4);
                dark = (y < HEAD_H + 7 ? 5 * (HEAD_H + 7 - y) : 0) + (e < 7 ? 2 * (7 - e) : 0);
            }
            s_to[x * HUD_H + HUD_H - 1 - y] = fine(x, y, between(c, 0, dark, 255));
        }
    plate(0, FOOT_Y - 1, HUD_W, 60, 22, between(t->foot, 0xFFFFFF, 1, 2), between(t->foot, 0xFFFFFF, 1, 2));
    plate(0, FOOT_Y, HUD_W, 60, 22, t->foot, t->foot_low);
}

/* something that lies on it */
static void raised(int x, int y, int w, int h, int r, uint32_t top, uint32_t low) { plate(x, y, w, h, r, on(top), on(low)); }

/* a hole in a raised frame */
static void frame_of(int x, int y, int w, int h, int r, int e, uint32_t floor)
{
    raised(x - 1, y, w + 2, h + 2, r + 1, 0xE4E4E8, 0xCFCFD5);
    raised(x, y, w, h, r, 0xC6C6CC, 0xAEAEB6);
    raised(x + 1, y + 1, w - 2, h - 2, r - 1, 0xEFEFF2, 0xC4C4CB);
    raised(x + e, y + e, w - 2 * e, h - 2 * e, r - e + 2, 0xACACB4, 0xDDDDE2);
    raised(x + e + 1, y + e + 2, w - 2 * e - 2, h - 2 * e - 3, r - e + 1, floor, floor);
}

static void circle(int x, int y, int r, uint32_t top, uint32_t low) { raised(x - r, y - r, 2 * r, 2 * r, r, top, low); }

/* the scenery of the world, small: read from the disc when it is another one */
static void view(int scene)
{
    static uint16_t kept[VIEW_W * VIEW_H];
    static int of = -1;
    if (of != scene) {
        of = scene;
        scene_draw(s_screen, scene);      /* it is drawn over next */
        enum { SKIP = HUD_H - HUD_W * VIEW_H / VIEW_W - 14 };
        for (int x = 0; x < VIEW_W; x++)
            for (int y = 0; y < VIEW_H; y++) {
                uint32_t r = 0, g = 0, b = 0;
                for (int k = 0; k < 4; k++) {
                    int u = (2 * x + (k & 1)) * HUD_W / (2 * VIEW_W), v = SKIP + (2 * y + (k >> 1)) * HUD_W / (2 * VIEW_W);
                    uint16_t p = s_screen[u * HUD_H + HUD_H - 1 - v];
                    r += p >> 11, g += p >> 5 & 63, b += p & 31;
                }
                kept[x * VIEW_H + y] = (uint16_t)(r / 4 << 11 | g / 4 << 5 | b / 4);
            }
    }
    for (int x = 0; x < VIEW_W; x++)
        for (int y = 0; y < VIEW_H; y++) {
            enum { R = 9 };
            int cx = x < R ? R - x : x >= VIEW_W - R ? x - (VIEW_W - R) + 1 : 0, cy = y < R ? R - y : y >= VIEW_H - R ? y - (VIEW_H - R) + 1 : 0;
            dot(VIEW_X + x, VIEW_Y + y, kept[x * VIEW_H + y], cx && cy ? inside(2 * cx - 1, 2 * cy - 1, 2 * R) : 32);
        }
}

static void page(const HudView *v)
{
    uint32_t at_foot = k_theme[v->world >= 0 && v->world < 9 ? v->world : 0].foot_low;
    s_accent = v->page == HUD_TITLE ? scene_accent(v->scene) : RGB(at_foot >> 16, at_foot >> 8 & 255, at_foot & 255);
    s_to = s_back;
    if (v->page == HUD_TITLE) {
        scene_draw(s_back, v->scene);
        soften(s_back);
        Spot at = {0, 0, 0, 0, 34, 10, 252, 104, 0, 0, 32};
        tex_paint(s_to, "openingTitle.arc", "wiiMario_Title_logo_local_00.tpl", 0, &at, 1);
        centre(118, "for Nintendo 3DS", WHITE);
        centre(134, "by cadster/bowsercaddy and spa", WHITE);
        centre(158, "A, B: jump    X, Y: run    L, R: spin", YELLOW);
        centre(174, "Hold SELECT: menu", YELLOW);
        if (v->note)
            centre(212, v->note, WHITE);
        return;
    }
    paper(v->world);
    char t[24];
    int sign = v->page == HUD_COURSE ? kind_of(v->level) : 0;
    snprintf(t, sizeof t, v->page != HUD_COURSE ? "WORLD %d" : sign ? "WORLD %d-" : "WORLD %d-%d", v->world + 1, v->level + 1);
    int x = letters2(12, 5, t, RGB(255, 246, 64), RGB(255, 176, 0), s_big, s_big_w, BIG_N, BIG_W, BIG_H);
    if (sign)
        icon(x + 2, 4, 32, 32, sign, 0, 32);
    int who = I_WHO + (v->who & 3);
    icon(236 - s_icon[who].w / 2, 19 - s_icon[who].h / 2, s_icon[who].w, s_icon[who].h, who, 0, 32);
    times(262, 23);
    if (v->page == HUD_MAP) {
        frame_of(VIEW_X - 6, VIEW_Y - 6, VIEW_W + 12, VIEW_H + 12, 15, 5, 0xFFFFFF);
        view(v->scene);
        for (int i = 0; i < 2 && v->hint[0]; i++)
            small(VIEW_X + (VIEW_W - small_wide(v->hint[i])) / 2, VIEW_Y + VIEW_H - 40 + 18 * i, v->hint[i], WHITE);
        s_to = s_back;
    } else {
        /* the way through the course */
        raised(13, TRACK_Y - 18, 294, 37, 18, 0xC0C0C6, 0xF2F2F5);
        raised(14, TRACK_Y - 17, 292, 35, 17, 0xDCDCE0, 0xE6E6EA);
        raised(17, TRACK_Y - 14, 286, 29, 14, 0xA9A9B1, 0xF4F4F7);
        raised(18, TRACK_Y - 12, 284, 27, 13, 0xC9C9D0, 0xF1F1F5);
        for (int i = TRACK_L; i < TRACK_R - 16; i += 18) {
            circle(i, TRACK_Y, 3, 0xA8A8B0, 0xB4B4BC);
            raised(i + 6, TRACK_Y - 1, 7, 2, 0, 0xBCBCC4, 0xBCBCC4);
        }
        if (v->track < 0 && sign == I_GHOST) {          /* it is for the player to find out */
            circle(160, TRACK_Y, 18, 0xE0E0E5, 0xEAEAEE);
            icon(144, TRACK_Y - 16, 32, 32, I_GHOST, 0, 32);
        }
        icon(TRACK_R - 1, TRACK_Y - 13, 26, 26, I_GOAL, RGB(232, 24, 16), 32);
        raised(STAR_X(0), STAR_Y - 15, STAR_X(2) - STAR_X(0), 31, 0, 0xEDEBD6, 0xDAD7B8);
        for (int i = 0; i < 3; i++) {
            circle(STAR_X(i), STAR_Y, 22, 0xEFE9BC, 0xB9AF74);
            circle(STAR_X(i), STAR_Y, 21, 0xE6DFA8, 0xC9BF85);
            circle(STAR_X(i), STAR_Y, 17, 0xB5AF90, 0xF4F1E0);
            circle(STAR_X(i), STAR_Y + 1, 16, 0xF6F5EE, 0xFFFFFF);
        }
    }
    raised(SCORE_X + 22, SCORE_Y - 21, SCORE_W - 44, 30, 9, 0xBEBEC5, 0xBEBEC5);
    raised(SCORE_X + 24, SCORE_Y - 19, SCORE_W - 48, 28, 8, 0xEEEEF1, 0xD0D0D6);
    plain(SCORE_X + (SCORE_W - small_wide("Score")) / 2, SCORE_Y - 19, "Score", RGB(112, 112, 120));
    raised(SCORE_X, SCORE_Y, SCORE_W, SCORE_H, 16, 0xC4C4CA, 0xACACB4);
    raised(SCORE_X + 3, SCORE_Y + 3, SCORE_W - 6, SCORE_H - 6, 13, 0xF2F2F5, 0xFFFFFF);
    frame_of(HUD_ITEM_X, ITEM_AT(v), HUD_ITEM_W, HUD_ITEM_H, 20, 9, 0xF3F1F6);
    icon(12, FOOT_Y + 3, 26, 26, I_COIN, 0, 32);
    if (v->page == HUD_COURSE) {
        plate(BEST_X, FOOT_Y + 5, BEST_W, 22, 11, between(s_theme->foot_low, 0, 1, 3), s_theme->foot_low);
        plain(BEST_X + 10, FOOT_Y + 6, "Best", RGB(236, 236, 240));
        icon(BEST_X + 49, FOOT_Y + 8, 16, 16, I_COIN, 0, 32);
    }
}

static HudView was;                       /* what is drawn */

int hud_art_other(const HudView *v)
{
    return v->page != was.page || (v->page != HUD_COURSE && v->scene != was.scene) || (v->page != HUD_TITLE && (v->world != was.world || v->level != was.level));
}

int hud_art_draw(const HudView *v, int again, HudRect *r, int max)
{
    static int moving, icon_of;           /* the item coming in (1 ..) or going (-1 ..) */
    int n = 0;
    if (!s_ready || max < 16)
        return 0;
    s_to = s_screen;
    int all = again || hud_art_other(v) || v->who != was.who || v->hint[0] != was.hint[0] || (v->track < 0) != (was.track < 0);
    if (all) {
        page(v);
        memcpy(s_screen, s_back, HUD_W * HUD_H * 2);
        s_to = s_screen;
        moving = 0;
        icon_of = v->item;
        r[n++] = (HudRect){0, 0, HUD_W, HUD_H};
    }
#define PART(changed, x0, y0, w0, h0)                                                               \
    if (all || (changed)) {                                                                         \
        for (int x_ = (x0); !all && x_ < (x0) + (w0); x_++)                                         \
            memcpy(s_screen + x_ * HUD_H + HUD_H - (y0) - (h0), s_back + x_ * HUD_H + HUD_H - (y0) - (h0), (size_t)(h0) * 2); \
        if (!all)                                                                                   \
            r[n++] = (HudRect){x0, y0, w0, h0};
    char t[16];
    if (v->page != HUD_TITLE) {
        PART(v->fps10 != was.fps10, 236, FOOT_Y + 6, 80, 20)
            if (v->fps10 > 0) {
                snprintf(t, sizeof t, "%d.%d fps", v->fps10 / 10, v->fps10 % 10);
                small(HUD_W - MARGIN - small_wide(t), FOOT_Y + 6, t, WHITE);
            }
        }
        PART(v->lives != was.lives, 270, 5, 50, 32)
            snprintf(t, sizeof t, "%02d", v->lives);
            big(271, 5, t, WHITE);
        }
        PART(v->score != was.score, SCORE_X + 4, SCORE_Y + 4, SCORE_W - 8, NUM_H)
            figures(SCORE_X + 13, SCORE_Y + 5, v->score, 9, 15);
        }
        int coins = v->page == HUD_MAP ? v->coins : v->got, had = was.page == HUD_MAP ? was.coins : was.got;
        PART(coins != had, 38, FOOT_Y + 3, 60, NUM_H)
            figures(38, FOOT_Y + 4, coins, 4, 14);
        }
        if (v->page == HUD_COURSE) {
            PART(v->best != was.best, BEST_X + 66, FOOT_Y + 3, 52, NUM_H)
                figures(BEST_X + 66, FOOT_Y + 4, v->best, 3, 14);
            }
            for (int i = 0; i < 3; i++) {
                PART(v->star[i] != was.star[i], STAR_X(i) - 18, STAR_Y - 18, 36, 36)
                    if (v->star[i])
                        icon(STAR_X(i) - 18, STAR_Y - 18, 36, 36, I_STAR, 0, 32);
                }
            }
        }
        if (v->track >= 0) {
            /* from the head's old place to the new one, and all of the flag if they reach it */
            int now = TRACK_AT(v->track), old = TRACK_AT(was.track), x0 = (now < old ? now : old) - 17, x1 = (now > old ? now : old) + 17;
            for (int k = 0; k < 2; k++) {
                int m = k ? v->mid : was.mid;
                if (m >= 0 && (v->mid != was.mid || (x0 < TRACK_AT(m) + 22 && x1 > TRACK_AT(m) - 2))) {
                    x0 = x0 < TRACK_AT(m) - 2 ? x0 : TRACK_AT(m) - 2;
                    x1 = x1 > TRACK_AT(m) + 22 ? x1 : TRACK_AT(m) + 22;
                }
            }
            PART(now != old || v->mid != was.mid, x0, TRACK_Y - 17, x1 - x0, 34)
                int who = I_WHO + (v->who & 3), w = s_icon[who].w * 30 / 34, h = s_icon[who].h * 30 / 34;
                if (v->mid >= 0 && (all || (x0 < TRACK_AT(v->mid) + 22 && x1 > TRACK_AT(v->mid) - 2))) {
                    int m = TRACK_AT(v->mid);
                    box(m - 1, TRACK_Y - 11, 3, 22, 1, RGB(72, 72, 80), 32);
                    icon(m + 1, TRACK_Y - 12, 20, 14, I_FLAG, 0, 32);
                }
                /* looking ahead, but for the letter on Luigi's cap */
                tex_draw(s_to, &s_icon[who], 0, 0, s_icon[who].w, s_icon[who].h, TRACK_AT(v->track) - w / 2, TRACK_Y - h / 2, w, h, who != I_WHO + 1, 0, 32);
            }
        }
        if (!all && v->item != was.item) {
            moving = v->item ? 1 : -1;
            icon_of = v->item ? v->item : was.item;
        }
        PART(moving, HUD_ITEM_X + 10, ITEM_AT(v) + 11, HUD_ITEM_W - 20, HUD_ITEM_H - 22)
            static const uint8_t in[] = {40, 66, 86, 82, 74, 70}, out[] = {78, 64, 44, 22, 0};
            int s = v->item ? 70 : 0;
            if (moving > 0) {
                s = in[moving - 1];
                moving = moving < (int)sizeof in ? moving + 1 : 0;
            } else if (moving < 0) {
                s = out[-moving - 1];
                moving = -moving < (int)sizeof out ? moving - 1 : 0;
            }
            if (s)
                icon(HUD_ITEM_X + (HUD_ITEM_W - s) / 2, ITEM_AT(v) + (HUD_ITEM_H - s) / 2, s, s, icon_of, 0, 32);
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
    for (int i = 0; i < HUD_W * HUD_H; i++)   /* the scenery behind, in the dark */
        s_screen[i] = mix(s_back[i], BLACK, 24);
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
                uint16_t c1 = color == MC_FOCUS ? RGB(255, 200, 0) : color == MC_ON ? RGB(24, 168, 56) : s_accent;
                box(x + 2, y + 2, w - 4, 20, 4, c1, 32);
                frame(I_BUTTON, 6, x, y, w, 24, mix(c1, WHITE, 20));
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
