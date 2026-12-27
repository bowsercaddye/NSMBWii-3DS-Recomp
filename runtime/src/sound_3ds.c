/* What makes sound affordable on the 3DS.
 *
 * Less of it: the game starts a sound for every footstep, wing beat and gust
 * of wind, and each one is a sequence for the CPU to play and a voice to mix.
 * Those are left out, as New Super Mario Bros. on the DS does.
 *
 * Less memory (Old 3DS): the samples of every sound effect are one 10 MB
 * archive that the game loads at boot and keeps. Here it keeps its address
 * range, but a sample is read from the disc image when it is first played,
 * and the ones longest unused make room. */
#include <stdlib.h>
#include "runtime.h"
#include "guest_ram.h"

typedef void (*orig_t)(PPCContext *c);

/* ------------------------------------------------------ sounds left out */

/* Sound numbers of the USA rev 2 disc (wii_mj2d_sound.brsar), both ends included */
static const uint16_t k_mute[][2] = {
    {197, 228},     /* SE_PLY_FOOTNOTE_*: footsteps, by ground */
    {247, 259},     /* SE_PLY_LAND_*: feet touching the ground */
    {291, 291}, {293, 293}, {296, 296}, {300, 300},        /* climbing */
    {303, 303}, {305, 305}, {308, 309}, {313, 313},        /* bars, ledges, fences */
    {335, 335},     /* SE_PLY_MOVE_ROLLING */
    {351, 353},     /* SE_EMY_*_STEP */
    {434, 436},     /* SE_EMY_WALK_PAKKUN_* */
    {479, 479}, {482, 482}, {487, 488}, {526, 526},        /* enemies' feet and fins */
    {772, 774}, {779, 783}, {785, 795},                    /* SE_AMB_*: wind, sea, jungle ... */
    {1540, 1565},   /* SE_PLY_FOOTNOTE_CS_*: footsteps on the map */
    {1572, 1572}, {1590, 1591},
    {1606, 1614},   /* SE_EMY_CS_MOVE_*: what walks about on the map */
    {1648, 1651},   /* SE_PLY_FOOTNOTE_*MENU */
    {1654, 1655}, {1669, 1671}, {1705, 1705}, {1711, 1711}, {1722, 1722},
    {1795, 1795},   /* SE_PLY_WALK_ON_ROPE */
};

static int muted(uint32_t id)
{
#ifdef __3DS__
    static const int on = 1;
#else
    static int on = -1;                    /* test on the PC */
    if (on < 0)
        on = getenv("NSMBW_FEW_SOUNDS") != NULL;
#endif
    static int all = -1;
    if (all < 0)
        all = rt_debug_flag("all_sounds");
    if (!on || all)
        return 0;
    for (unsigned i = 0; i < sizeof k_mute / sizeof k_mute[0]; i++)
        if (id >= k_mute[i][0] && id <= k_mute[i][1])
            return 1;
    return 0;
}

/* SoundStartable::detail_StartSound / detail_HoldSound (this, handle, id,
 * info). Not 0 is what they return when a sound of low priority finds no
 * room, which the game has to live with anyway. */
uint32_t pick_voice(uint32_t id, float *volume);       /* pick.c */

void snd_Start(PPCContext *c, orig_t orig)
{
    uint32_t handle = c->r[4];
    float volume = 0;
    c->r[5] = pick_voice(c->r[5], &volume);
    if (muted(c->r[5])) {
        c->r[3] = 1;
        return;
    }
    orig(c);
    if (volume > 0 && !c->r[3] && ld32(handle))
        stf32(ld32(handle) + 176, volume);          /* BasicSound: its first volume */
}

/* ------------------------------------------------------ samples on demand */

#ifdef RT_LAZY_RAM
#define PG 4096u
#define RUN 4u                             /* pages read together */
#define ARCHIVE 0x00A00000u                /* only the boot group's is this big */
#define HEAD 0x4000u                       /* its table of samples */
#ifdef __3DS__
#define ON_DEMAND g_old3ds
#else
#define ON_DEMAND (getenv("NSMBW_SAMPLES") != NULL)
#endif
#define KEEP 384u                          /* pages: 1.5 MiB */

static uint32_t s_at, s_len;               /* where it would be, 0: not used */
static uint64_t s_disc;
static uint32_t s_tick, s_count;
static uint32_t s_used[0x00C00000u / PG];  /* last use, 0: not loaded */
static uint32_t s_reads;

/* a disc read of `n` bytes for the guest: 1 if it is samples to leave out */
int samples_skip(uint64_t off, uint32_t guest, const uint8_t *data, uint32_t n)
{
    if (data) {
        /* the first piece: "RWAR", its size at +8 */
        if (!s_at && n > 16 && !memcmp(data, "RWAR", 4) && ON_DEMAND) {
            uint32_t len = (uint32_t)data[8] << 24 | data[9] << 16 | data[10] << 8 | data[11];
            if (len >= ARCHIVE && len < sizeof s_used / sizeof s_used[0] * PG) {
                s_at = (guest & 0x3FFFFFFFu) | 0x80000000u;
                s_disc = off;
                s_len = len;
                gram_idle(s_at, len);
                gram_drop(s_at, len);
                gram_commit(s_at, n > HEAD ? n : HEAD);
                rt_log("sound: %lu KiB of samples stay on the disc", (unsigned long)(len >> 10));
            }
        }
        return 0;
    }
    return s_at && off >= s_disc + HEAD && off < s_disc + s_len &&
           ((guest & 0x3FFFFFFFu) | 0x80000000u) - s_at == (uint32_t)(off - s_disc);
}

static void evict(void)
{
    uint32_t old = 0;
    for (uint32_t i = 1; i < sizeof s_used / sizeof s_used[0]; i++)
        if (s_used[i] && (!s_used[old] || s_used[i] < s_used[old]))
            old = i;
    s_used[old] = 0;
    s_count--;
    /* the pages at the two ends hold other things as well */
    uint32_t at = (s_at & ~(PG - 1)) + old * PG;
    if (at >= s_at + HEAD && at + PG <= s_at + s_len)
        gram_idle(at, PG);
}

/* part of the archive, which stays the same all the time? */
int samples_on_disc(uint32_t guest)
{
    uint32_t a = (guest & 0x3FFFFFFFu) | 0x80000000u;
    return s_at && a >= s_at + HEAD && a < s_at + s_len;
}

void samples_need(uint32_t guest, uint32_t n)
{
    uint32_t base = s_at & ~(PG - 1), a = (guest & 0x3FFFFFFFu) | 0x80000000u;
    if (!s_at || a < s_at + HEAD || a >= s_at + s_len)
        return;
    s_tick++;
    for (uint32_t p = (a - base) / PG, end = (a + n - 1 - base) / PG; p <= end; p++) {
        if (s_used[p]) {
            s_used[p] = s_tick;
            continue;
        }
        uint32_t k = 0;
        for (; k < RUN && !s_used[p + k] && base + (p + k) * PG < s_at + s_len; k++) {
            while (s_count >= KEEP)
                evict();
            s_used[p + k] = s_tick;
            s_count++;
        }
        uint32_t from = base + p * PG, to = from + k * PG;
        gram_commit(from, k * PG);
        if (from < s_at + HEAD)
            from = s_at + HEAD;
        if (to > s_at + s_len)
            to = s_at + s_len;
        iso_read(s_disc + (from - s_at), guest_ptr(from), to - from);
        s_reads++;
    }
}

/* detail::WaveFileReader's constructor (this, sample file): the CPU reads the
 * sample's header, and gives the mixer the address of what follows */
void snd_WaveHeader(PPCContext *c, orig_t orig)
{
    samples_need(c->r[4], 0x200);
    orig(c);
}

/* 1: a block of this size is address space only */
int samples_block(uint32_t size)
{
    return size >= ARCHIVE && size < 0x00C00000u && ON_DEMAND;
}

void samples_log(void)
{
    if (s_at)
        rt_log("[ram] samples: %lu KiB loaded, %lu reads", (unsigned long)s_count * 4, (unsigned long)s_reads);
}
#else
int samples_skip(uint64_t off, uint32_t guest, const uint8_t *data, uint32_t n)
{
    (void)off; (void)guest; (void)data; (void)n;
    return 0;
}
void samples_need(uint32_t guest, uint32_t n) { (void)guest; (void)n; }
int samples_on_disc(uint32_t guest) { (void)guest; return 0; }
void snd_WaveHeader(PPCContext *c, orig_t orig) { orig(c); }
#endif
