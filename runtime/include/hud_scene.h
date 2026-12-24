/* Pictures from the player's disc for the lower screen, and its scenery. */
#pragma once
#include <stdint.h>
#include "hud_art.h"

#define HUD_RGB(r, g, b) (uint16_t)((r) >> 3 << 11 | (g) >> 2 << 5 | (b) >> 3)

/* a: 0 - 32 */
static inline uint16_t hud_mix(uint16_t d, uint16_t s, uint32_t a)
{
    uint32_t dd = (d | (uint32_t)d << 16) & 0x07E0F81Fu, ss = (s | (uint32_t)s << 16) & 0x07E0F81Fu;
    dd = (dd + (((ss - dd) * a) >> 5)) & 0x07E0F81Fu;
    return (uint16_t)(dd | dd >> 16);
}

uint32_t be32(const uint8_t *p);
uint32_t be16(const uint8_t *p);

typedef struct { uint64_t at; uint32_t len; } DiscFile;
DiscFile disc_file(const char *name);

uint32_t rgb5a3(uint32_t v);                   /* to red, green, blue, alpha */

typedef struct { int w, h; uint32_t *p; } Tex;
/* `name`: with .tpl a picture of a layout archive, else a texture of its models */
int tex_load(Tex *t, const char *arc, const char *name);
void tex_free(Tex *t);
void tex_draw(uint16_t *to, const Tex *t, int sx, int sy, int sw, int sh, int x, int y, int w, int h, int flip, uint16_t tint, uint32_t a);
typedef struct { int sx, sy, sw, sh, x, y, w, h, flip; uint16_t tint; uint32_t a; } Spot;      /* of the picture, to the screen */
int tex_begin(void);
/* all of a picture straight from the disc, at n places */
int tex_paint(uint16_t *to, const char *arc, const char *name, int glow, Spot *s, int n);
void shade(uint16_t *to, int x, int y, int w, int h, uint16_t top, uint16_t bottom, uint32_t a0, uint32_t a1);

enum { SCENE_GRASS, SCENE_DESERT, SCENE_SNOW, SCENE_BEACH, SCENE_JUNGLE, SCENE_ROCK, SCENE_SKY, SCENE_LAVA, SCENE_HIGH,
       SCENE_CAVE, SCENE_CAVE_DESERT, SCENE_CAVE_SNOW, SCENE_WATER, SCENE_TOWER, SCENE_TOWER_DESERT, SCENE_TOWER_LAVA,
       SCENE_CASTLE, SCENE_CASTLE_LAVA, SCENE_GHOST, SCENES };
/* courses without a number, counted from 0 */
#define LEVEL_GHOST  20
#define LEVEL_TOWER  21
#define LEVEL_CASTLE 23
#define LEVEL_SHIP   37
int scene_of(uint32_t bg);
int scene_of_world(int world, int level);
uint16_t scene_accent(int scene);
void scene_draw(uint16_t *to, int scene);
