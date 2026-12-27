/* The credits: the names go by a little further at every step of the game,
 * while the music keeps real time and says when "THE END" comes. When the game
 * is slower than the Wii it came over the names still going by: here their
 * speed follows the clock, and they end with the music. */
#include "runtime.h"
#include "platform.h"
#include "net.h"
#include "ppc_context.h"

/* the actor that has the names built, line by line, and the blocks move by R_SPEED */
#define R_PLACE  1008u                    /* f32: of the next line, 0 - 16 */
#define R_SPEED  1016u                    /* f32: for the blocks */
#define R_LINES  1024u                    /* of the whole text */
#define R_LINE   1028u
#define R_MUSIC  1040u                    /* what of the music has come: 5 is its end */
#define R_OWN    236u                     /* f32: the same for the next line */
#define MUSIC_BYTE 0x80429D6Bu            /* its signs, a bit each, as the music gives them */
#define FASTEST  8.0f                     /* a line has 16, and one comes at a step at most */
#define STEP_US  16683.0f

static float ldf(uint32_t a) { union { uint32_t u; float f; } v = {ld32(a)}; return v.f; }
static void stf(uint32_t a, float f) { union { float f; uint32_t u; } v = {f}; st32(a, v.u); }

void credits_Roll(PPCContext *c, void (*orig)(PPCContext *c))
{
    static uint32_t actor;
    static float speed, pace, late;       /* its own; steps the clock makes in one of the game; behind by */
    static uint64_t last, quiet;          /* since when nothing new has come */
    static uint32_t steps, music;
    uint32_t a = c->r[3];
    uint64_t now = plat_time_us();
    static uint64_t ours;
    if (net_live())                       /* the same on both consoles: a step takes as long as on the Wii */
        now = ours += 16683;
    if (a != actor || now - last > 5000000u) {
        actor = a;
        speed = ldf(a + R_SPEED);
        pace = 1;
        late = 0;
        steps = music = 0;
        last = quiet = now;
        rt_log("[credits] %lu lines, %d thousandths a step", (unsigned long)ld32(a + R_LINES), (int)(speed * 1000));
    }
    float went = (float)(now - last) / STEP_US;
    last = now;
    pace += (went - pace) / 16;
    late += went - 1;
    float v = 1;
    if (pace > 1.1f || late > 8) {        /* else as on the Wii */
        v = pace + (late - pace) / 32;
        v = v < 1 ? 1 : v * speed > FASTEST ? FASTEST / speed : v;
    }
    late -= v - 1;
    stf(a + R_SPEED, v * speed);
    stf(a + R_OWN, v * speed);
    steps++;
    uint32_t line = ld32(a + R_LINE);
    if (line < ld32(a + R_LINES))
        quiet = now;
    else if (music < 5 && now - quiet > (music ? 5000000u : 30000000u))
        st8(MUSIC_BYTE, (uint8_t)(1u << music));       /* the sound is off: without its signs they never end */
    orig(c);
    if (ld32(a + R_MUSIC) != music)
        quiet = now;
    if (ld32(a + R_MUSIC) != music || (line != ld32(a + R_LINE) && line % 50 == 0)) {
        music = ld32(a + R_MUSIC);
        rt_log("[credits] step %lu: line %lu, music %lu, pace %d%%", (unsigned long)steps, (unsigned long)line, (unsigned long)music, (int)(v * 100));
    }
}
