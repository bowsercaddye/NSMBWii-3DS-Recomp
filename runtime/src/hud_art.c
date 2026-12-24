/* The pictures of the lower screen.
 *
 * Everything drawn comes from the player's own disc: the backgrounds of the
 * courses (hud_scene.c), the icons and frames of the game's own windows, and
 * its fonts. Only the arrangement is the port's.
 *
 * The scenery alone is kept (s_back): a course of the same place as the page
 * before is there at once. Over a copy of it goes the rest, drawn again only
 * where it changed, so most pictures of the game cost nothing here. */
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
#define BIG_FROM ' '                      /* up to '_' */
#define BIG_N 64
#define SMALL_N 95

enum { I_COIN = POWERS, I_STAR, I_NO_STAR, I_FLAG, I_GHOST, I_TOWER, I_CASTLE, I_SHIP, I_CANNON,
       I_WHO, I_SLOT = I_WHO + 4, I_BUTTON, ICONS };

static int s_ready;                       /* 1 once hud_art_load has worked */
static uint16_t *s_back, *s_screen;
static uint8_t *s_big, *s_small;          /* alpha, then brightness: 4 bits each */
static uint8_t s_big_w[BIG_N], s_small_w[SMALL_N];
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
        {I_COIN, 30, 30, "gameScene.arc", "im_coin_01.tpl"}, {I_STAR, 30, 30, "gameScene.arc", "im_collectionCoin_01.tpl"},
        {I_NO_STAR, 30, 30, "gameScene.arc", "im_collectionOff_00.tpl"}, {I_FLAG, 25, 18, "corseSelectUIGuide.arc", "im_middleFlagSkull_05.tpl"},
        {I_WHO, 34, 34, "gameScene.arc", "im_marioIcon_01.tpl"}, {I_WHO + 1, 30, 36, "gameScene.arc", "im_luijiIcon_01.tpl"},
        {I_WHO + 2, 34, 34, "gameScene.arc", "im_kinopioIcon_Blue_01.tpl"}, {I_WHO + 3, 34, 34, "gameScene.arc", "im_kinopioIcon_Yellow_01.tpl"},
        {I_SLOT, HUD_ITEM_W, HUD_ITEM_W, "MultiCourseSelectContents.arc", "im_graButton_110_120_00.tpl"},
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

#define TRACK_L 32                        /* the line that stands for the course */
#define TRACK_R 288
#define TRACK_Y 60
#define TRACK_AT(k) (TRACK_L + (TRACK_R - TRACK_L) * (k) / 1000)
#define ROW_Y 203                         /* lives, star coins under the box, coins up to the other margin */
#define MARGIN 8

static uint16_t s_accent;                 /* the colour of the page drawn last: the menu takes it too */

static void centre(int y, const char *t, uint16_t color) { small((HUD_W - small_wide(t)) / 2, y, t, color); }

static void page(const HudView *v)
{
    static int scene = -1;
    if (scene != v->scene) {
        scene = v->scene;
        s_accent = scene_accent(scene);
        scene_draw(s_back, scene);
    }
    memcpy(s_screen, s_back, HUD_W * HUD_H * 2);
    if (v->page == HUD_TITLE) {
        Spot at = {0, 0, 0, 0, 34, 10, 252, 104, 0, 0, 32};
        tex_paint(s_to, "openingTitle.arc", "wiiMario_Title_logo_local_00.tpl", 0, &at, 1);
        centre(118, "for Nintendo 3DS", WHITE);
        centre(134, "by cadster/bowsercaddy and spa", WHITE);
        centre(158, "A, B: jump    Y: run    X, L, R: spin", YELLOW);
        centre(174, "Hold SELECT: menu", YELLOW);
        if (v->note)
            centre(212, v->note, WHITE);
        return;
    }
    char t[24];
    int sign = v->page == HUD_COURSE ? kind_of(v->level) : 0;
    snprintf(t, sizeof t, v->page != HUD_COURSE ? "WORLD %d" : sign ? "WORLD %d-" : "WORLD %d-%d", v->world + 1, v->level + 1);
    int x = big(MARGIN, 3, t, WHITE);
    if (sign)
        icon(x + 2, 3, 32, 32, sign, 0, 32);
    int who = I_WHO + (v->who & 3);
    icon(MARGIN + (34 - s_icon[who].w) / 2, ROW_Y + (34 - s_icon[who].h) / 2, s_icon[who].w, s_icon[who].h, who, 0, 32);
}

static HudView was;                       /* what is drawn */

int hud_art_other(const HudView *v)
{
    return v->page != was.page || v->scene != was.scene || (v->page != HUD_TITLE && (v->world != was.world || v->level != was.level));
}

int hud_art_draw(const HudView *v, int again, HudRect *r, int max)
{
    static int moving, icon_of;           /* the item coming in (1 ..) or going (-1 ..) */
    int n = 0;
    if (!s_ready || max < 8)
        return 0;
    s_to = s_screen;
    int all = again || hud_art_other(v) || v->who != was.who || (v->track < 0) != (was.track < 0);
    if (all) {
        page(v);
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
        PART(v->fps10 != was.fps10, 244, 8, 72, 20)
            if (v->fps10 > 0) {
                snprintf(t, sizeof t, "%d.%d fps", v->fps10 / 10, v->fps10 % 10);
                small(HUD_W - MARGIN - small_wide(t), 8, t, WHITE);
            }
        }
        PART(v->lives != was.lives, 42, ROW_Y, 62, 34)
            snprintf(t, sizeof t, "%d", v->lives);
            times(50, ROW_Y + 20);
            big(58, ROW_Y + 1, t, WHITE);
        }
        PART(v->coins != was.coins, 218, ROW_Y, 102, 34)
            snprintf(t, sizeof t, "%d", v->coins);
            int x = HUD_W - MARGIN - big_wide(t);
            icon(x - 48, ROW_Y + 2, 30, 30, I_COIN, 0, 32);
            times(x - 8, ROW_Y + 20);
            big(x, ROW_Y + 1, t, WHITE);
        }
        if (v->page == HUD_COURSE) {
            PART(memcmp(v->star, was.star, sizeof v->star), 113, ROW_Y + 2, 94, 30)
                for (int i = 0; i < 3; i++)
                    icon(113 + 32 * i, ROW_Y + 2, 30, 30, v->star[i] ? I_STAR : I_NO_STAR, 0, 32);
            }
        }
        if (v->track >= 0) {
            PART(TRACK_AT(v->track) != TRACK_AT(was.track) || v->mid != was.mid, TRACK_L - 18, TRACK_Y - 32, TRACK_R - TRACK_L + 36, 50)
                int at = TRACK_AT(v->track), who = I_WHO + (v->who & 3), w = s_icon[who].w * 28 / 34, h = s_icon[who].h * 28 / 34;
                box(TRACK_L - 8, TRACK_Y - 5, TRACK_R - TRACK_L + 16, 10, 5, BLACK, 32);
                box(TRACK_L - 6, TRACK_Y - 3, TRACK_R - TRACK_L + 12, 6, 3, WHITE, 32);
                box(TRACK_R - 2, TRACK_Y - 27, 5, 26, 2, BLACK, 32);       /* the pole at its end */
                box(TRACK_R - 1, TRACK_Y - 26, 3, 24, 1, RGB(96, 208, 56), 32);
                icon(TRACK_R - 24, TRACK_Y - 27, 25, 18, I_FLAG, 0, 32);
                box(TRACK_L - 6, TRACK_Y - 3, at - TRACK_L + 6, 6, 3, YELLOW, 32);
                if (v->mid >= 0) {
                    int m = TRACK_AT(v->mid);
                    box(m - 2, TRACK_Y - 20, 5, 22, 2, BLACK, 32);
                    box(m - 1, TRACK_Y - 19, 3, 20, 1, WHITE, 32);
                    icon(m + 1, TRACK_Y - 20, 20, 14, I_FLAG, 0, 32);
                }
                icon(at - w / 2, TRACK_Y + 14 - h, w, h, who, 0, 32);
            }
        }
        if (!all && v->item != was.item) {
            moving = v->item ? 1 : -1;
            icon_of = v->item ? v->item : was.item;
        }
        PART(moving, HUD_ITEM_X, HUD_ITEM_Y, HUD_ITEM_W, HUD_ITEM_W)
            box(HUD_ITEM_X + 4, HUD_ITEM_Y + 4, HUD_ITEM_W - 8, HUD_ITEM_W - 8, 8, mix(s_accent, BLACK, 14), 25);
            icon(HUD_ITEM_X, HUD_ITEM_Y, HUD_ITEM_W, HUD_ITEM_W, I_SLOT, mix(s_accent, WHITE, 18), 32);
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
                icon(HUD_ITEM_X + (HUD_ITEM_W - s) / 2, HUD_ITEM_Y + (HUD_ITEM_W - s) / 2, s, s, icon_of, 0, 32);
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
