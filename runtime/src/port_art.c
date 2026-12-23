/* The port's own pictures (tools/make_port_art.py draws them): the text shown
 * while the game loads, and 3DS buttons for the game's text. */
#include "runtime.h"
#include "port_art.h"

/* The loading text's brightness at a pixel of the 400x240 top screen. */
uint8_t port_splash(int x, int y)
{
    y -= SPLASH_Y;
    if (y < 0 || y >= SPLASH_H)
        return 0;
    uint8_t v = s_splash[y * 200 + (x >> 1)];
    return (uint8_t)((x & 1 ? v & 15 : v >> 4) * 17);
}

/* The game writes "Press (2)" with a font of small pictures. As the game
 * reads that font, the buttons of the Wii Remote in it are replaced by the
 * 3DS ones that do the same; the disc image stays as it is. `off` is where in
 * the font file the bytes read start. */
void port_patch_font(uint32_t off, uint8_t *p, uint32_t len)
{
    /* first sheet: 256x256 RGB5A3 in 4x4 tiles, cells 33 apart, 7 a row */
    for (int b = 0; b < NBUTTONS; b++)
        for (int i = 0; i < 1024; i++) {
            uint32_t x = 1 + 33 * (s_button_cell[b] % 7) + (i & 31);
            uint32_t y = 1 + 33 * (s_button_cell[b] / 7) + (i >> 5);
            uint32_t at = 0x60 + (((y >> 2) * 64 + (x >> 2)) * 16 + (y & 3) * 4 + (x & 3)) * 2;
            for (uint32_t k = 0; k < 2; k++)
                if (at + k >= off && at + k - off < len)
                    p[at + k - off] = (uint8_t)(s_button_pic[b][i] >> (8 - 8 * k));
        }
}
