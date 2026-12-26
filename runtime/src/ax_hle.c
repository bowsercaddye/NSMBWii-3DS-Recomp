/* HLE of the Wii AX DSP microcode: executes AX command lists, mixing every
 * running voice (parameter block, "PB") into 3 ms of 32 kHz output.
 *
 * PBs are read and updated in place in guest memory (big-endian u16 words).
 * Two microcode generations exist: the old one has an extra 5-word "updates"
 * block in the PB and different command numbers; it is recognized from the
 * END command of the first command list. */
#include <stdlib.h>
#include "runtime.h"
#include "guest_ram.h"
#include "voices.h"

#define SAMPLES 96                         /* 3 ms at 32 kHz */

void dsp_ax_sync(void);
int dsp_audio_off(void);

enum { BUF_MAIN_L, BUF_MAIN_R, BUF_MAIN_S, BUF_AUXA_L, BUF_AUXA_R, BUF_AUXA_S,
       BUF_AUXB_L, BUF_AUXB_R, BUF_AUXB_S, BUF_AUXC_L, BUF_AUXC_R, BUF_AUXC_S, NBUF };

static int32_t s_buf[NBUF][SAMPLES];
static uint16_t s_last_main_volume = 0x8000, s_last_aux_volume[3] = {0x8000, 0x8000, 0x8000};
static int s_old = -1;                     /* -1 unknown, 0 new, 1 old microcode */

/* ------------------------------------------------------------ helpers */

static inline uint32_t phys(uint32_t a) { return (a & 0x1FFFFFFF) | 0x80000000u; }
static inline uint16_t rw(uint32_t pb, int w) { return (uint16_t)ld16(pb + 2 * w); }
static inline void ww(uint32_t pb, int w, uint16_t v) { st16(pb + 2 * w, v); }
static inline uint32_t rl(uint32_t pb, int w) { return (uint32_t)rw(pb, w) << 16 | rw(pb, w + 1); }
static inline int16_t clamp16(int64_t v) { return (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v); }

static inline int32_t clamp16i(int32_t v)
{
#ifdef __arm__
    __asm__("ssat %0, #16, %1" : "=r"(v) : "r"(v));
    return v;
#else
    return v < -32768 ? -32768 : v > 32767 ? 32767 : v;
#endif
}

/* PB word offsets (new layout; old adds 5 after dpop) */
#define PB_NEXT        0
#define PB_SRC_TYPE    4
#define PB_COEF_SEL    5
#define PB_MIXCTRL     6
#define PB_RUNNING     8
#define PB_IS_STREAM   9
#define PB_MIXER       10                  /* 12 x (volume, delta) */
#define PB_DPOP        41
static int U(void) { return s_old == 1 ? 58 : 53; }   /* vol_env offset */
#define PB_VOL         (U() + 0)
#define PB_VOL_DELTA   (U() + 1)
#define PB_LOOPING     (U() + 2)
#define PB_FORMAT      (U() + 3)
#define PB_LOOP_ADDR   (U() + 4)
#define PB_END_ADDR    (U() + 6)
#define PB_CUR_ADDR    (U() + 8)
#define PB_COEFS       (U() + 10)
#define PB_GAIN        (U() + 26)
#define PB_PRED_SCALE  (U() + 27)
#define PB_YN1         (U() + 28)
#define PB_YN2         (U() + 29)
#define PB_RATIO       (U() + 30)
#define PB_FRAC        (U() + 32)
#define PB_LAST        (U() + 33)
#define PB_LOOP_PS     (U() + 37)
#define PB_LOOP_YN1    (U() + 38)
#define PB_LOOP_YN2    (U() + 39)
#define PB_LPF         (U() + 40)          /* on, yn1, a0, b0 */
#define PB_BIQUAD      (U() + 44)          /* on, xn1, xn2, yn1, yn2, b0, b1, b2, a1, a2 */

/* mixer slots in PB order -> output buffer, and the mixer_control bits that
 * enable them (plain / with ramp) */
static const struct { int buf; uint32_t on, ramp; } k_mix[12] = {
    {BUF_MAIN_L, 0x00000001, 0x00000004}, {BUF_MAIN_R, 0x00000002, 0x00000004},
    {BUF_AUXA_L, 0x00010000, 0x00040000}, {BUF_AUXA_R, 0x00020000, 0x00040000},
    {BUF_AUXB_L, 0x00200000, 0x00800000}, {BUF_AUXB_R, 0x00400000, 0x00800000},
    {BUF_AUXC_L, 0x04000000, 0x10000000}, {BUF_AUXC_R, 0x08000000, 0x10000000},
    {BUF_MAIN_S, 0x00000008, 0x00000010}, {BUF_AUXA_S, 0x00080000, 0x00100000},
    {BUF_AUXB_S, 0x01000000, 0x02000000}, {BUF_AUXC_S, 0x20000000, 0x40000000},
};
/* dpop word for each mixer slot */
static const int k_dpop[12] = {0, 4, 1, 5, 2, 6, 3, 7, 8, 9, 10, 11};

/* --------------------------------------------------------- accelerator */

typedef struct {
    uint32_t pb;
    uint32_t start, end, cur;   /* in format units: nibbles (ADPCM), bytes, words */
    uint16_t format, pred_scale;
    int16_t yn1, yn2;
    int16_t coefs[16];
    int stopped;
} Acc;

/* `n` bytes of a sound; an Old 3DS reads them from the disc image by now */
static const uint8_t *mem(uint32_t byte_addr, uint32_t n)
{
    samples_need(phys(byte_addr), n);
    return (const uint8_t *)host_ptr(phys(byte_addr));
}
static uint8_t mem8(uint32_t byte_addr) { return *mem(byte_addr, 1); }

/* The effects (reverb and the like) and the buses that feed them: too much for
 * an Old 3DS. */
#define LITE g_old3ds

/* nothing is mixed here: the sound is off, or the chip's own channels play it */
static int no_mix(void) { return dsp_audio_off() || dsp_direct(); }

/* one ADPCM sample from a nibble in the top four bits */
#define ADPCM(top, y1, y2) \
    clamp16i((((int32_t)(top) >> 28) * (1 << shift)) + ((0x400 + c1 * (y1) + c2 * (y2)) >> 11))

/* n samples; silence once a sound that does not loop has ended */
static void acc_read(Acc *a, int16_t *out, uint32_t n)
{
    int adpcm = a->format == 0x00;
    if (!adpcm && a->format != 0x0A && a->format != 0x19) {
        memset(out, 0, n * 2);
        return;
    }
    uint32_t stop = a->end + (a->format == 0x19 ? 0 : 1);
    while (n) {
        if (a->stopped) {
            memset(out, 0, n * 2);
            return;
        }
        uint32_t k = n;
        if (adpcm) {                       /* 16 nibbles per frame, first byte is header */
            if ((a->cur & 15) == 0) {
                a->pred_scale = mem8(a->cur >> 1);
                a->cur += 2;
            }
            uint32_t left = 16 - (a->cur & 15);
            if (k > left)
                k = left;
        }
        if (stop > a->cur && k > stop - a->cur)
            k = stop - a->cur;
        int32_t yn1 = a->yn1, yn2 = a->yn2;
        if (adpcm) {
            const uint8_t *p = mem(a->cur >> 1, k / 2 + 1);
            int shift = a->pred_scale & 0xF, ci = (a->pred_scale >> 4) & 7, low = a->cur & 1;
            int32_t c1 = a->coefs[ci * 2], c2 = a->coefs[ci * 2 + 1];
            uint32_t i = 0;
            if (low) {
                int32_t v = ADPCM((uint32_t)*p++ << 28, yn1, yn2);
                yn2 = yn1;
                yn1 = v;
                out[i++] = (int16_t)v;
            }
            for (; i + 1 < k; i += 2) {
                uint32_t b = *p++;
                yn2 = ADPCM(b << 24, yn1, yn2);
                yn1 = ADPCM(b << 28, yn2, yn1);
                out[i] = (int16_t)yn2;
                out[i + 1] = (int16_t)yn1;
            }
            if (i < k) {
                int32_t v = ADPCM((uint32_t)*p << 24, yn1, yn2);
                yn2 = yn1;
                yn1 = v;
                out[i] = (int16_t)v;
            }
        } else {
            samples_need(phys(a->format == 0x0A ? a->cur * 2 : a->cur), a->format == 0x0A ? k * 2 : k);
            for (uint32_t i = 0; i < k; i++) {
                yn2 = yn1;
                yn1 = a->format == 0x0A ? (int16_t)ld16(phys((a->cur + i) * 2)) : (int16_t)(mem8(a->cur + i) << 8);
                out[i] = (int16_t)yn1;
            }
        }
        a->yn1 = (int16_t)yn1;
        a->yn2 = (int16_t)yn2;
        a->cur += k;
        out += k;
        n -= k;
        if (a->cur == stop) {              /* end of sample */
            a->cur = a->start;
            if (rw(a->pb, PB_LOOPING)) {
                a->pred_scale = rw(a->pb, PB_LOOP_PS);
                if (rw(a->pb, PB_IS_STREAM) != 1) {
                    a->yn1 = (int16_t)rw(a->pb, PB_LOOP_YN1);
                    a->yn2 = (int16_t)rw(a->pb, PB_LOOP_YN2);
                }
            } else {
                ww(a->pb, PB_RUNNING, 0);
                a->stopped = 1;
            }
        }
    }
}

/* the samples before a nibble address, counted from the start of memory */
static uint32_t adpcm_index(uint32_t a) { return (a >> 4) * 14 + ((a & 15) > 2 ? (a & 15) - 2 : 0); }
static uint32_t adpcm_addr(uint32_t i) { return (i / 14) * 16 + 2 + i % 14; }

/* The accelerator with nobody listening: move the cursor over n samples
 * without decoding them, or even reading them. Same positions, same loop and
 * same end-of-sound as n calls of acc_read, which is all the guest can see of
 * a muted voice. */
static void acc_skip(Acc *a, uint32_t n)
{
    int adpcm = a->format == 0x00;
    if (!adpcm && a->format != 0x0A && a->format != 0x19)
        return;
    uint32_t stop = a->end + (a->format == 0x19 ? 0 : 1);
    uint32_t cur = a->cur, end = stop, start = a->start;
    if (adpcm) {
        cur = adpcm_index(cur);
        end = adpcm_index(end);
        start = adpcm_index(start);
    }
    if (cur < end && n >= end - cur) {
        n -= end - cur;
        cur = start;
        if (!rw(a->pb, PB_LOOPING)) {
            ww(a->pb, PB_RUNNING, 0);
            a->stopped = 1;
            n = 0;
        } else {
            a->pred_scale = rw(a->pb, PB_LOOP_PS);
            if (end > start)
                n %= end - start;
        }
        if (!n) {
            a->cur = a->start;
            return;
        }
    }
    cur += n;
    a->cur = adpcm ? adpcm_addr(cur) : cur;
}

/* --------------------------------------------------------- short loops
 *
 * The music is mostly notes held on a short loop of an instrument, and high
 * ones play it at four to eight times its pitch: hundreds of samples decoded
 * for the 96 heard, over a dozen voices at once. Every pass of a loop decodes
 * to the same samples, so they are kept, and such a voice only looks up the
 * ones it needs. */
#define NLOOPS 32
#define LOOP_MAX 16384                     /* samples */

typedef struct {
    uint32_t start, end, used, check;
    int16_t coefs[16], yn1, yn2;
    uint16_t ps;
    uint32_t n;
    int16_t *pcm;
} Loop;

static Loop s_loops[NLOOPS];
static uint32_t s_loop_clock;

/* a few words of the sound, to notice other data loaded in its place */
static uint32_t loop_check(uint32_t start, uint32_t end)
{
    uint32_t a = start >> 1, len = (end - start) >> 1, h = 0;
    samples_need(phys(a), len + 1);
    for (int i = 0; i < 8; i++)
        h = h * 31 + ld32(phys((a + len / 8 * (uint32_t)i) & ~3u));
    return h;
}

static const Loop *loop_get(const Acc *a)
{
    if (a->format != 0x00 || a->end <= a->start || a->cur < a->start || a->cur > a->end ||
        (a->start & 15) == 1 || (a->end & 15) == 0 || (a->cur & 15) == 1 ||
        a->end - a->start > (LITE ? LOOP_MAX / 4 : LOOP_MAX) || !rw(a->pb, PB_LOOPING) || rw(a->pb, PB_IS_STREAM) == 1)
        return NULL;
    uint16_t ps = rw(a->pb, PB_LOOP_PS);
    int16_t yn1 = (int16_t)rw(a->pb, PB_LOOP_YN1), yn2 = (int16_t)rw(a->pb, PB_LOOP_YN2);
    uint32_t check = loop_check(a->start, a->end);
    Loop *old = &s_loops[0];
    s_loop_clock++;
    for (int i = 0; i < NLOOPS; i++) {
        Loop *l = &s_loops[i];
        if (l->pcm && l->start == a->start && l->end == a->end && l->check == check && l->ps == ps &&
            l->yn1 == yn1 && l->yn2 == yn2 && !memcmp(l->coefs, a->coefs, sizeof l->coefs)) {
            l->used = s_loop_clock;
            return l;
        }
        if (l->used < old->used)
            old = l;
    }
    uint32_t n = adpcm_index(a->end + 1) - adpcm_index(a->start);
    int16_t *pcm = realloc(old->pcm, n * 2);
    if (!pcm)
        return NULL;
    Acc whole = *a;
    whole.cur = a->start;
    whole.pred_scale = ps;
    whole.yn1 = yn1;
    whole.yn2 = yn2;
    acc_read(&whole, pcm, n);
    *old = (Loop){a->start, a->end, s_loop_clock, check, {0}, yn1, yn2, ps, n, pcm};
    memcpy(old->coefs, a->coefs, sizeof old->coefs);
    return old;
}

/* 96 samples at the given pitch out of a decoded loop; last[] as in the voice */
static void loop_play(Acc *a, const Loop *l, uint32_t ratio, uint32_t *frac, int16_t *last, int16_t *out)
{
    const int16_t *pcm = l->pcm;
    uint32_t n = l->n, base = adpcm_index(l->start), pos = *frac;
    uint32_t at = adpcm_index(a->cur) - base;          /* next sample to be read */
    uint32_t k = 0;                                    /* read so far */
    int i = 0;
    for (; i < SAMPLES; i++) {                         /* while last[] is still heard */
        pos += ratio;
        uint32_t s = k + (pos >> 16);
        if (s >= 4) {
            pos -= ratio;
            break;
        }
        k = s;
        pos &= 0xFFFF;
        int32_t s0 = last[k], s1 = k < 3 ? last[k + 1] : pcm[at % n];
        out[i] = (int16_t)((s0 * (int32_t)(0x10000 - pos) + s1 * (int32_t)pos) >> 16);
    }
    uint32_t p = (at + n * 4 + k - 4) % n;             /* k counts from last[0] */
    uint32_t whole = ratio >> 16, part = ratio & 0xFFFF, read = k;
    if (whole >= n) {
        read += whole / n * n * (uint32_t)(SAMPLES - i);
        whole %= n;
    }
    for (; i < SAMPLES; i++) {
        pos += part;
        uint32_t adv = whole + (pos >> 16);
        pos &= 0xFFFF;
        read += adv;
        p += adv;
        if (p >= n)
            p -= n;
        if (p >= n)
            p -= n;
        int32_t s0 = pcm[p], s1 = pcm[p + 1 < n ? p + 1 : 0];
        out[i] = pos ? (int16_t)((s0 * (int32_t)(0x10000 - pos) + s1 * (int32_t)pos) >> 16) : (int16_t)s0;
    }
    int16_t was[4];
    memcpy(was, last, sizeof was);
    for (uint32_t j = 0; j < 4; j++)
        last[j] = read + j < 4 ? was[read + j] : pcm[(at + read + j - 4) % n];
    uint32_t e = (at + read) % n;
    *frac = pos;
    if (read) {
        a->cur = adpcm_addr(base + e);
        a->pred_scale = e ? mem8((a->cur & ~15u) >> 1) : l->ps;
        a->yn1 = e >= 1 ? pcm[e - 1] : l->yn1;
        a->yn2 = e >= 2 ? pcm[e - 2] : e == 1 ? l->yn1 : l->yn2;
    }
}

/* ---------------------------------------------------------------- voice */

static Acc s_dec;

void ax_decode_from(const VoiceDesc *d, uint32_t from)
{
    s_dec = (Acc){.pb = d->pb, .start = d->start, .end = d->end, .cur = from, .format = d->format,
                  .pred_scale = d->loop_ps, .yn1 = d->yn1, .yn2 = d->yn2};
    memcpy(s_dec.coefs, d->coefs, sizeof s_dec.coefs);
    if (from == d->start) {
        s_dec.yn1 = d->loop_yn1;
        s_dec.yn2 = d->loop_yn2;
    }
}

void ax_decode(int16_t *out, uint32_t n)
{
    uint16_t running = rw(s_dec.pb, PB_RUNNING);
    acc_read(&s_dec, out, n);
    ww(s_dec.pb, PB_RUNNING, running);     /* its end in here is not the end of the voice */
}

/* The voice on the sound chip (voices.c). 1: move it on by the time that has
 * passed, 0: do not, it starts now or keeps its own time. */
static int direct_voice(Acc *a, uint32_t ratio)
{
    VoiceDesc d = {.pb = a->pb, .start = a->start, .end = a->end, .cur = a->cur, .format = a->format,
                   .looping = rw(a->pb, PB_LOOPING), .yn1 = a->yn1, .yn2 = a->yn2,
                   .loop_yn1 = (int16_t)rw(a->pb, PB_LOOP_YN1), .loop_yn2 = (int16_t)rw(a->pb, PB_LOOP_YN2),
                   .loop_ps = rw(a->pb, PB_LOOP_PS), .rate = (float)ratio * (32000.0f / 65536.0f)};
    memcpy(d.coefs, a->coefs, sizeof d.coefs);
    /* where this turn's ramps end */
    uint16_t vol = (uint16_t)(rw(a->pb, PB_VOL) + (int16_t)rw(a->pb, PB_VOL_DELTA) * SAMPLES);
    uint32_t mc = rl(a->pb, PB_MIXCTRL);
    float lr[2] = {0, 0};
    for (int m = 0; m < 2; m++)
        if (mc & (k_mix[m].on | k_mix[m].ramp))
            lr[m] = (uint16_t)(rw(a->pb, PB_MIXER + 2 * m) +
                               (mc & k_mix[m].ramp ? rw(a->pb, PB_MIXER + 2 * m + 1) * SAMPLES : 0)) *
                    (float)vol * (1.0f / (32768.0f * 32768.0f));
    d.l = lr[0];
    d.r = lr[1];
    if (rw(a->pb, PB_IS_STREAM) != 1)
        return voice_play(&d);
    if (voice_stream(&d)) {
        ww(a->pb, PB_RUNNING, 0);
        a->stopped = 1;
    }
    a->cur = d.cur;
    return 0;
}

static void process_voice(uint32_t pb)
{
    if (rw(pb, PB_RUNNING) != 1) {
        if (dsp_direct())
            voice_stop(pb);
        return;
    }
    Acc a;
    a.pb = pb;
    a.start = rl(pb, PB_LOOP_ADDR);
    a.end = rl(pb, PB_END_ADDR);
    a.cur = rl(pb, PB_CUR_ADDR);
    a.format = rw(pb, PB_FORMAT);
    a.pred_scale = rw(pb, PB_PRED_SCALE);
    a.yn1 = (int16_t)rw(pb, PB_YN1);
    a.yn2 = (int16_t)rw(pb, PB_YN2);
    a.stopped = 0;
    for (int i = 0; i < 16; i++)
        a.coefs[i] = (int16_t)rw(pb, PB_COEFS + i);

    /* sample rate conversion (linear; polyphase needs the DSP coefficient ROM) */
    int16_t samples[SAMPLES], last[4];
    for (int i = 0; i < 4; i++)
        last[i] = (int16_t)rw(pb, PB_LAST + i);
    uint32_t ratio = rl(pb, PB_RATIO), pos = rw(pb, PB_FRAC);
    uint16_t src_type = rw(pb, PB_SRC_TYPE);
    const Loop *loop;
    if (no_mix()) {
        extern uint32_t g_aud_ticks;           /* dsp.c */
        uint32_t n = SAMPLES * g_aud_ticks;
        if (src_type != 2) {
            uint64_t t = pos + (uint64_t)ratio * n;
            n = (uint32_t)(t >> 16);
            pos = (uint32_t)t & 0xFFFF;
        }
        memset(last, 0, sizeof last);
        if (!dsp_direct()) {
            acc_skip(&a, n);
        } else {
            if (direct_voice(&a, src_type == 2 ? 0x10000 : ratio))
                acc_skip(&a, n);
            voice_left(pb, a.cur, a.stopped);
        }
    } else if (src_type == 2) {                   /* none */
        acc_read(&a, samples, SAMPLES);
        memcpy(last, samples + SAMPLES - 4, sizeof last);
    } else if ((loop = loop_get(&a)) != NULL) {
        loop_play(&a, loop, ratio, &pos, last, samples);
    } else {
        /* the last four samples of the block before, then what this one reads */
        static int16_t t[4 + 2 * SAMPLES];
        memcpy(t, last, sizeof last);
        int done = 0;
        while (done < SAMPLES) {
            int part = SAMPLES - done;     /* as many as the buffer has room for */
            while (part > 1 && ((pos + (uint64_t)ratio * (uint32_t)part) >> 16) > 2 * SAMPLES)
                part = (part + 1) / 2;
            uint32_t n = (uint32_t)((pos + (uint64_t)ratio * (uint32_t)part) >> 16);
            if (n > 2 * SAMPLES) {         /* a pitch no sound has */
                ratio = 0x10000;
                continue;
            }
            acc_read(&a, t + 4, n);
            const int16_t *p = t;
            for (int i = 0; i < part; i++) {
                pos += ratio;
                p += pos >> 16;
                pos &= 0xFFFF;
                samples[done + i] = pos ? (int16_t)((p[0] * (int32_t)(0x10000 - pos) + p[1] * (int32_t)pos) >> 16) : p[0];
            }
            memmove(t, t + n, sizeof last);
            done += part;
        }
        memcpy(last, t, sizeof last);
    }
    for (int i = 0; i < 4; i++)
        ww(pb, PB_LAST + i, (uint16_t)last[i]);
    ww(pb, PB_FRAC, (uint16_t)pos);
    ww(pb, PB_CUR_ADDR, (uint16_t)(a.cur >> 16));
    ww(pb, PB_CUR_ADDR + 1, (uint16_t)a.cur);
    ww(pb, PB_YN1, (uint16_t)a.yn1);
    ww(pb, PB_YN2, (uint16_t)a.yn2);
    ww(pb, PB_PRED_SCALE, a.pred_scale);

    /* Audio output is off, so everything from here down only shapes samples
     * that are never played: dsp.c drops the submit. Skip the whole chain --
     * volume envelope, low-pass, biquad and the mix into up to twelve buses,
     * every one of them a loop over all 96 samples -- and advance the two
     * running sums a muted frame still changes, in closed form.
     *
     * The decode above has to stay. It walks the voice through its samples
     * and clears PB_RUNNING when a sound ends, and waiting for a voice to
     * finish is how the game sequences its transitions: suppressing that is
     * what used to stop it dead after the player-count screen (see dsp.c).
     * The filter states are left alone rather than decayed; they are DSP
     * scratch, and silence in means nothing downstream reads them. */
    if (no_mix()) {
        ww(pb, PB_VOL, (uint16_t)(rw(pb, PB_VOL) +
                                  (int16_t)rw(pb, PB_VOL_DELTA) * SAMPLES));
        uint32_t mc = rl(pb, PB_MIXCTRL);
        for (int m = 0; m < 12; m++) {
            if (!((mc & k_mix[m].on) || (mc & k_mix[m].ramp)))
                continue;
            uint16_t v = rw(pb, PB_MIXER + 2 * m);
            if (mc & k_mix[m].ramp)
                v = (uint16_t)(v + rw(pb, PB_MIXER + 2 * m + 1) * SAMPLES);
            ww(pb, PB_MIXER + 2 * m, v);
            ww(pb, PB_DPOP + k_dpop[m], 0);   /* silence: no last sample */
        }
        return;
    }

    /* volume envelope (unsigned on Wii) */
    uint16_t vol = rw(pb, PB_VOL);
    int16_t vdelta = (int16_t)rw(pb, PB_VOL_DELTA);
    for (int i = 0; i < SAMPLES; i++) {
        samples[i] = (int16_t)clamp16i(((int32_t)samples[i] * vol) >> 15);
        vol = (uint16_t)(vol + vdelta);
    }
    ww(pb, PB_VOL, vol);

    /* low-pass filter */
    if (rw(pb, PB_LPF)) {
        int16_t yn1 = (int16_t)rw(pb, PB_LPF + 1);
        int32_t a0 = rw(pb, PB_LPF + 2), b0 = (int16_t)rw(pb, PB_LPF + 3);
        for (int i = 0; i < SAMPLES; i++)
            yn1 = samples[i] = (int16_t)clamp16i((a0 * samples[i] + b0 * yn1) >> 15);
        ww(pb, PB_LPF + 1, (uint16_t)yn1);
    }
    /* biquad (newest microcode only) */
    if (s_old == 0 && rw(pb, PB_BIQUAD)) {
        int16_t xn1 = (int16_t)rw(pb, PB_BIQUAD + 1), xn2 = (int16_t)rw(pb, PB_BIQUAD + 2);
        int16_t yn1 = (int16_t)rw(pb, PB_BIQUAD + 3), yn2 = (int16_t)rw(pb, PB_BIQUAD + 4);
        int32_t b0 = (int16_t)rw(pb, PB_BIQUAD + 5), b1 = (int16_t)rw(pb, PB_BIQUAD + 6);
        int32_t b2 = (int16_t)rw(pb, PB_BIQUAD + 7), a1 = (int16_t)rw(pb, PB_BIQUAD + 8);
        int32_t a2 = (int16_t)rw(pb, PB_BIQUAD + 9);
        for (int i = 0; i < SAMPLES; i++) {
            int16_t x0 = samples[i];
            int64_t t = (int64_t)b0 * x0 + (int64_t)b1 * xn1 + (int64_t)b2 * xn2 +
                        (int64_t)a1 * yn1 + (int64_t)a2 * yn2;
            t <<= 2;
            t += (t & 0x10000) ? 0x8000 : 0x7FFF;
            int16_t y0 = clamp16(t >> 16);
            xn2 = xn1; yn2 = yn1; xn1 = x0; yn1 = y0;
            samples[i] = y0;
        }
        ww(pb, PB_BIQUAD + 1, (uint16_t)xn1);
        ww(pb, PB_BIQUAD + 2, (uint16_t)xn2);
        ww(pb, PB_BIQUAD + 3, (uint16_t)yn1);
        ww(pb, PB_BIQUAD + 4, (uint16_t)yn2);
    }

    /* mix into the enabled buses */
    uint32_t mctrl = rl(pb, PB_MIXCTRL);
    for (int m = 0; m < 12; m++) {
        int on = (mctrl & k_mix[m].on) || (mctrl & k_mix[m].ramp);
        if (!on)
            continue;
        int ramp = (mctrl & k_mix[m].ramp) != 0;
        uint16_t v = rw(pb, PB_MIXER + 2 * m);
        uint16_t d = ramp ? rw(pb, PB_MIXER + 2 * m + 1) : 0;
        if (LITE && k_mix[m].buf > BUF_MAIN_R) {
            ww(pb, PB_MIXER + 2 * m, (uint16_t)(v + SAMPLES * d));
            continue;
        }
        int32_t *out = s_buf[k_mix[m].buf];
        int32_t s16 = 0;
        if (d) {
            for (int i = 0; i < SAMPLES; i++) {
                s16 = clamp16i((samples[i] * (int32_t)v) >> 15);
                out[i] += s16;
                v = (uint16_t)(v + d);
            }
        } else if (v) {                    /* most buses of most voices are silent */
            int32_t vol32 = v;
            for (int i = 0; i < SAMPLES; i++) {
                s16 = clamp16i((samples[i] * vol32) >> 15);
                out[i] += s16;
            }
        }
        ww(pb, PB_MIXER + 2 * m, v);
        ww(pb, PB_DPOP + k_dpop[m], (uint16_t)s16);
    }
}

/* ------------------------------------------------------------ commands */

static void setup(uint32_t addr)
{
    if (no_mix())
        return;
    /* 20 buffers x (value hi, value lo, delta); the first 12 are ours */
    for (int b = 0; b < NBUF; b++) {
        int32_t value = (int32_t)((uint32_t)ld16(phys(addr + b * 6)) << 16 | ld16(phys(addr + b * 6 + 2)));
        int16_t delta = (int16_t)ld16(phys(addr + b * 6 + 4));
        for (int i = 0; i < SAMPLES; i++)
            s_buf[b][i] = value ? value + i * delta : 0;
    }
}

static void ramp(uint16_t *out, uint16_t from, uint16_t to)
{
    float cur = from;
    if (from == to) {
        for (int i = 0; i < SAMPLES; i++)
            out[i] = to;
        return;
    }
    for (int i = 0; i < SAMPLES; i++) {
        cur += (to - from) / (float)SAMPLES;
        out[i] = (uint16_t)cur;
    }
}

static void mix_aux(int aux, uint32_t write_addr, uint32_t read_addr, uint16_t volume)
{
    if (no_mix() || LITE)
        return;
    uint16_t r[SAMPLES];
    ramp(r, s_last_aux_volume[aux], volume);
    s_last_aux_volume[aux] = volume;
    int base = BUF_AUXA_L + aux * 3;
    if (write_addr) {
        uint32_t *w = (uint32_t *)host_ptr(phys(write_addr));
        for (int c = 0; c < 3; c++)
            for (int i = 0; i < SAMPLES; i++)
                *w++ = bswap32((uint32_t)s_buf[base + c][i]);
    }
    const uint32_t *in = (const uint32_t *)host_ptr(phys(read_addr));
    int unity = r[0] == 0x8000 && r[SAMPLES - 1] == 0x8000;
    for (int c = 0; c < 3; c++)
        for (int i = 0; i < SAMPLES; i++) {
            int32_t s = (int32_t)bswap32(*in++);
            s_buf[BUF_MAIN_L + c][i] += unity ? s : (int32_t)(((int64_t)s * r[i]) >> 15);
        }
}

static void upload_aux_mix_lrsc(int aux_b, const uint32_t *addr, uint16_t volume)
{
    if (no_mix() || LITE)
        return;
    int l = aux_b ? BUF_AUXB_L : BUF_AUXA_L;
    int c_buf = aux_b ? BUF_AUXC_S : BUF_AUXC_R;
    for (int c = 0; c < 3; c++)
        for (int i = 0; i < SAMPLES; i++)
            st32(phys(addr[0] + (c * SAMPLES + i) * 4), (uint32_t)s_buf[l + c][i]);
    for (int i = 0; i < SAMPLES; i++)
        st32(phys(addr[1] + i * 4), (uint32_t)s_buf[c_buf][i]);
    uint16_t r[SAMPLES];
    ramp(r, s_last_aux_volume[aux_b], volume);
    s_last_aux_volume[aux_b] = volume;
    static const int dest[4] = {BUF_MAIN_L, BUF_MAIN_R, BUF_MAIN_S, BUF_AUXC_L};
    for (int m = 0; m < 4; m++)
        for (int i = 0; i < SAMPLES; i++) {
            int64_t s = (int32_t)ld32(phys(addr[2 + m] + i * 4));
            s_buf[dest[m]][i] += (int32_t)((s * r[i]) >> 15);
        }
}

static void output(uint32_t lr_addr, uint32_t surround_addr, uint16_t volume)
{
    if (no_mix()) {
        voices_master(volume / 32768.0f);
        dsp_ax_sync();                       /* DSP_SYNC */
        return;
    }
    uint16_t r[SAMPLES];
    ramp(r, s_last_main_volume, volume);
    s_last_main_volume = volume;
    for (int i = 0; i < SAMPLES; i++)
        st32(phys(surround_addr + i * 4), (uint32_t)s_buf[BUF_MAIN_S][i]);
    for (int i = 0; i < SAMPLES; i++) {
        int16_t left = clamp16(((int64_t)s_buf[BUF_MAIN_L][i] * r[i]) >> 15);
        int16_t right = clamp16(((int64_t)s_buf[BUF_MAIN_R][i] * r[i]) >> 15);
        st32(phys(lr_addr + i * 4), (uint32_t)(uint16_t)right << 16 | (uint16_t)left);   /* AI order: right, left */
    }
    dsp_ax_sync();                           /* DSP_SYNC */
}

static uint32_t cl_addr;
static uint16_t next_word(void)
{
    uint16_t v = (uint16_t)ld16(phys(cl_addr));
    cl_addr += 2;
    return v;
}
static uint32_t next_long(void)
{
    uint32_t hi = next_word();
    return hi << 16 | next_word();
}

/* old microcode: END = 0x0F and PB_ADDR/PROCESS split; new: END = 0x0E */
static int detect_old(uint32_t addr)
{
    /* walk the list with the new numbering; if it runs into 0x0F first, it's old */
    for (int n = 0; n < 64; n++) {
        uint16_t cmd = (uint16_t)ld16(phys(addr));
        if (cmd == 0x0E) return 0;
        if (cmd == 0x0F) return 1;
        static const uint8_t args_new[15] = {2, 2, 2, 2, 2, 5, 5, 5, 13, 13, 4, 5, 5, 8, 0};
        if (cmd > 14) return 1;
        addr += 2 + args_new[cmd] * 2;
    }
    return 0;
}

static void ax_process_cmdlist_impl(uint32_t addr);

void ax_process_cmdlist(uint32_t addr)
{
    if (aud_async()) {                      /* not the game's time */
        ax_process_cmdlist_impl(addr);
        return;
    }
    PROF_BEGIN(ax);
    voices_begin();
    ax_process_cmdlist_impl(addr);
    if (dsp_direct())
        voices_end();
    PROF_END(ax, PROF_AUDIO);
}

static void ax_process_cmdlist_impl(uint32_t addr)
{
    if (s_old < 0) {
        s_old = detect_old(addr);
        rt_log("AX: %s microcode command lists", s_old ? "old" : "new");
    }
    cl_addr = addr;
    uint32_t pb_addr = 0;
    for (int guard = 0; guard < 256; guard++) {
        uint16_t cmd = next_word();
        if (s_old) {                               /* renumber to the new set */
            if (cmd == 0x04) { pb_addr = next_long(); continue; }
            if (cmd == 0x05) { cmd = 0xFF; }
            else if (cmd >= 0x06) cmd--;
        }
        switch (cmd) {
        case 0x00: setup(next_long()); break;
        case 0x01: case 0x02: {                    /* add/sub to LR */
            uint32_t a = next_long();
            for (int i = 0; i < SAMPLES; i++) {
                int32_t v = (int32_t)ld32(phys(a + i * 4));
                if (cmd == 0x02) v = -v;
                s_buf[BUF_MAIN_L][i] += v;
                s_buf[BUF_MAIN_R][i] += v;
            }
            break;
        }
        case 0x03: {
            uint32_t a = next_long();
            for (int i = 0; i < SAMPLES; i++)
                s_buf[BUF_MAIN_L][i] += (int32_t)ld32(phys(a + i * 4));
            for (int i = 0; i < SAMPLES; i++)
                s_buf[BUF_MAIN_R][i] -= (int32_t)ld32(phys(a + (SAMPLES + i) * 4));
            break;
        }
        case 0x04:
            pb_addr = next_long();
            /* fall through */
        case 0xFF:
            for (int n = 0; pb_addr && n < 512; n++) {
                uint32_t pb = phys(pb_addr);
                process_voice(pb);
                pb_addr = rl(pb, PB_NEXT);
            }
            break;
        case 0x05: case 0x06: case 0x07: {
            uint16_t vol = next_word();
            uint32_t w = next_long(), r = next_long();
            mix_aux(cmd - 0x05, w, r, vol);
            break;
        }
        case 0x08: case 0x09: {
            uint16_t vol = next_word();
            uint32_t a[6];
            for (int i = 0; i < 6; i++)
                a[i] = next_long();
            upload_aux_mix_lrsc(cmd == 0x09, a, vol);
            break;
        }
        case 0x0A:                                 /* compressor: not emulated */
            cl_addr += 8;
            break;
        case 0x0B: case 0x0C: {
            uint16_t vol = s_old ? 0x8000 : next_word();
            uint32_t surround = next_long(), lr = next_long();
            output(lr, surround, vol);
            break;
        }
        case 0x0D:                                 /* Wii Remote speakers: silent */
            cl_addr += 16;
            break;
        case 0x0E:
            return;
        default:
            rt_log("AX: unknown command %04X", cmd);
            return;
        }
    }
}
