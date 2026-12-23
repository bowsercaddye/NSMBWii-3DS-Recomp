/* The game's sounds, played by the sound chip itself (Old 3DS).
 *
 * The Wii keeps its sounds in DSP-ADPCM, four bits a sample, and so does the
 * 3DS: its sound chip has 24 channels that decode, resample and mix that by
 * themselves. ax_hle.c does the same in software, 333 times a second, and an
 * Old 3DS has neither the time for it nor the time to do it on time: whenever
 * the game was busy, the sound stopped. Here a sound is handed over once, as
 * compressed as it is on the disc, and plays to its end whatever the game
 * does. What is left is to pass on pitch and volume every 15 ms.
 *
 * - Effects and instruments are copied to memory the chip can read, and stay
 *   there for the next time. The chip can only repeat a sound from the start
 *   of a frame of 14 samples, and most loops here start elsewhere: those few
 *   are decoded, once.
 * - Music is a ring that the game fills from the disc while it plays. It is
 *   handed over in pieces, a third of a second ahead, and the game is told
 *   that what has been handed over has been played.
 *
 * Reverb and filters are left out, as they are in software on this console. */
#include <stdlib.h>
#include "runtime.h"
#include "guest_ram.h"
#include "platform.h"
#include "voices.h"

#if defined __3DS__ || defined RT_FAKE_NDSP
#include <3ds.h>

#define NCHN 24
#define NVOICES 96                         /* those from NCHN on go unheard: no channel, no room */
#define BUDGET (640u << 10)                /* bytes of sounds kept */
#define NSOUNDS 128
#define LONG_LOOP 65536u                   /* samples: from here on 8 bits each */
#define SHORT_LOOP 1024u                   /* samples: repeated up to this many */
#define FAST 131072u                       /* Hz: halve the samples of a loop above this */

#define CHUNK 128u                         /* frames of music in a piece */
#define NCHUNKS 7                          /* pieces of a ring */
#define AHEAD 6                            /* of them waiting or playing */
#define FRAME 14u                          /* samples, in 8 bytes */

typedef struct {
    uint32_t cur, start, end, check;       /* which sound */
    int half;
    uint32_t used, bytes;
    int refs;
    uint8_t *data;
    uint32_t n, loop_at, loop_n;           /* samples; loop_n 0: plays once */
    uint16_t format;
} Sound;

typedef struct {
    uint32_t pb, cur, seen;                /* pb 0: free or only ringing out */
    Sound *snd;
    ndspWaveBuf wb[NCHUNKS];
    ndspAdpcmData ctx;
    uint8_t *ring;                         /* music */
    int next, stream, fresh;
    float rate, l, r;
} Chan;

static Sound s_snd[NSOUNDS];
static Chan s_ch[NVOICES];
static uint32_t s_bytes, s_clock, s_turn;
static float s_master = 1.0f;
static uint32_t s_n_started, s_n_full, s_n_room, s_n_made, s_n_dry;

static inline uint32_t index_of(uint32_t a) { return (a >> 4) * 14 + ((a & 15) > 2 ? (a & 15) - 2 : 0); }
static inline uint32_t vaddr(uint32_t a) { return (a & 0x1FFFFFFFu) | 0x80000000u; }

/* ---------------------------------------------------------- the sounds kept */

static void sound_free(Sound *s)
{
    linearFree(s->data);
    s_bytes -= s->bytes;
    memset(s, 0, sizeof *s);
}

static void chan_stop(int id);

static uint8_t *sound_room(uint32_t bytes)
{
    for (int i = 0; i < NCHN; i++)         /* let go of what has rung out */
        if (s_ch[i].snd && !s_ch[i].pb && !ndspChnIsPlaying(i))
            chan_stop(i);
    for (;;) {
        uint8_t *p = s_bytes + bytes <= BUDGET ? linearAlloc(bytes) : NULL;
        if (p)
            return p;
        Sound *old = NULL;
        for (int i = 0; i < NSOUNDS; i++)
            if (s_snd[i].data && !s_snd[i].refs && (!old || s_snd[i].used < old->used))
                old = &s_snd[i];
        if (!old)
            return NULL;
        sound_free(old);
    }
}

/* Other data may be loaded in the place of a sound; the archive on the disc
 * stays what it is, and is not read just to look. */
static uint32_t sound_check(const VoiceDesc *d, uint32_t from)
{
    uint32_t a = from >> 1, len = (d->end - from) >> 1, h = 1;
    if (samples_on_disc(vaddr(a)))
        return 0;
    for (uint32_t i = 0; i < 8; i++)
        h = h * 31 + ld32(vaddr((a + len / 8 * i) & ~3u));
    return h;
}

static Sound *sound_get(const VoiceDesc *d, uint32_t rate)
{
    int adpcm = d->format == 0;
    uint32_t from = d->looping && d->cur >= d->start ? d->start : adpcm ? d->cur & ~15u : d->cur;
    int half = d->looping && rate > FAST;
    uint32_t check = adpcm ? sound_check(d, from) : 0, start = d->looping ? d->start : 0;
    Sound *s = NULL;
    for (int i = 0; i < NSOUNDS; i++) {
        Sound *t = &s_snd[i];
        if (t->data && t->cur == from && t->start == start && t->end == d->end && t->check == check && t->half == half &&
            adpcm) {
            t->used = ++s_clock;
            return t;
        }
        if (!t->refs && (!s || !t->data || (s->data && t->used < s->used)))
            s = t;
    }
    if (!s)
        return NULL;
    if (s->data)
        sound_free(s);
    Sound m = {from, start, d->end, check, half, 0, 0, 0, NULL, 0, 0, 0, NDSP_FORMAT_MONO_ADPCM};
    if (adpcm && !half && (!d->looping || (d->start & 15) == 2)) {     /* as it is */
        uint32_t at = (from & ~15u) >> 1, len = (d->end >> 1) - at + 1;
        if (d->end < from || len > BUDGET || !(m.data = sound_room(m.bytes = (len + 7) & ~7u)))
            return NULL;
        samples_need(vaddr(at), len);
        memcpy(m.data, host_ptr(vaddr(at)), len);
        m.n = index_of(d->end + 1) - index_of(from);
        if (d->looping) {
            m.loop_at = index_of(d->start) - index_of(from);
            m.loop_n = m.n - m.loop_at;
        }
    } else {
        uint32_t stop = d->end + (d->format == 0x19 ? 0 : 1);
        uint32_t n = adpcm ? index_of(stop) - index_of(from) : stop - from;
        uint32_t loop = !d->looping ? 0 : adpcm ? index_of(stop) - index_of(d->start) : stop - d->start;
        if (stop <= from || n > 4 * LONG_LOOP || loop > n)
            return NULL;
        uint32_t times = !loop ? 1 : loop < SHORT_LOOP ? SHORT_LOOP / loop + 1 : 1;
        if (half && (loop & 1) && (times & 1))
            times++;
        uint32_t total = n + loop * (times - 1), len = loop * times, head = total - len;
        uint32_t skip = half && (head & 1);    /* the loop from an even sample on */
        total = (total - skip) >> half;
        head = (head - skip) >> half;
        len >>= half;
        int wide = total <= LONG_LOOP;
        if (!(m.data = sound_room(m.bytes = total << wide)))
            return NULL;
        /* a little at a time: the heap has no room for all of it. Read on
         * past its end, a loop repeats. */
        int16_t part[256];
        ax_decode_from(d, from);
        if (skip)
            ax_decode(part, 1);
        for (uint32_t done = 0; done < total;) {
            uint32_t k = sizeof part / sizeof part[0] >> half;
            if (k > total - done)
                k = total - done;
            ax_decode(part, k << half);
            for (uint32_t i = 0; i < k; i++) {
                int v = half ? (part[i * 2] + part[i * 2 + 1]) >> 1 : part[i];
                if (wide)
                    ((int16_t *)(void *)m.data)[done + i] = (int16_t)v;
                else
                    m.data[done + i] = (uint8_t)(v >> 8);
            }
            done += k;
        }
        m.format = wide ? NDSP_FORMAT_MONO_PCM16 : NDSP_FORMAT_MONO_PCM8;
        m.n = total;
        m.loop_at = head;
        m.loop_n = loop ? len : 0;
    }
    DSP_FlushDataCache(m.data, m.bytes);
    s_bytes += m.bytes;
    s_n_made++;
    m.used = ++s_clock;
    if (!adpcm)
        m.end = 0;                         /* made by the game as it goes: not to be found again */
    *s = m;
    return s;
}

/* ------------------------------------------------------------- the channels */

static void chan_stop(int id)
{
    Chan *c = &s_ch[id];
    if (id < NCHN)
        ndspChnWaveBufClear(id);
    if (c->snd)
        c->snd->refs--;
    c->snd = NULL;
    c->pb = 0;
    c->stream = 0;
}

/* It only passes: the game waits for its end, but nobody hears it. */
static void go_unheard(uint32_t pb, uint32_t cur, uint32_t seen)
{
    for (int i = NCHN; i < NVOICES; i++)
        if (!s_ch[i].pb) {
            s_ch[i].pb = pb;
            s_ch[i].cur = cur;
            s_ch[i].seen = seen;
            return;
        }
}

/* a channel for a sound this loud: a free one, or that of a quieter sound */
static int chan_get(float loud)
{
    int quiet = -1;
    for (int i = 0; i < NCHN; i++) {
        Chan *c = &s_ch[i];
        if (!c->pb && !ndspChnIsPlaying(i)) {
            chan_stop(i);
            return i;
        }
        float v = c->l + c->r;
        if (!c->stream && v < loud) {
            loud = v;
            quiet = i;
        }
    }
    if (quiet >= 0) {
        if (s_ch[quiet].pb)
            go_unheard(s_ch[quiet].pb, s_ch[quiet].cur, s_ch[quiet].seen);
        chan_stop(quiet);
    }
    return quiet;
}

static void chan_set(int id, float rate, float l, float r, int now)
{
    Chan *c = &s_ch[id];
    if (now || rate != c->rate)
        ndspChnSetRate(id, c->rate = rate);
    if (now || l != c->l || r != c->r) {
        float mix[12] = {l, r};
        c->l = l;
        c->r = r;
        ndspChnSetMix(id, mix);
    }
}

static void chan_open(int id, const VoiceDesc *d, uint16_t format)
{
    Chan *c = &s_ch[id];
    ndspChnReset(id);
    ndspChnSetPaused(id, true);            /* all that start in a turn start together */
    ndspChnSetInterp(id, NDSP_INTERP_LINEAR);
    ndspChnSetFormat(id, format);
    if (format == NDSP_FORMAT_MONO_ADPCM) {
        u16 coefs[16];
        memcpy(coefs, d->coefs, sizeof coefs);
        ndspChnSetAdpcmCoefs(id, coefs);
    }
    memset(c->wb, 0, sizeof c->wb);
    c->pb = d->pb;
    c->fresh = 1;
    s_n_started++;
}

static int chan_of(uint32_t pb)
{
    for (int i = 0; i < NVOICES; i++)
        if (s_ch[i].pb == pb)
            return i;
    return -1;
}

/* a sound that was there before: 1 if the game did not start it anew */
static int known(int id, const VoiceDesc *d) { return id >= 0 && s_ch[id].cur == d->cur; }

int voice_play(const VoiceDesc *d)
{
    int id = chan_of(d->pb);
    float l = d->l * s_master, r = d->r * s_master;
    if (known(id, d)) {
        Chan *c = &s_ch[id];
        c->seen = s_turn;
        if (id < NCHN)
            chan_set(id, c->snd && c->snd->half ? d->rate / 2 : d->rate, l, r, 0);
        return 1;
    }
    if (id >= 0)
        chan_stop(id);
    id = chan_get(l + r > 0.05f ? l + r : 0.05f);     /* most begin at nothing and swell */
    Sound *s = id >= 0 ? sound_get(d, (uint32_t)d->rate) : NULL;
    if (!s) {
        if (id < 0)
            s_n_full++;
        else
            s_n_room++;
        go_unheard(d->pb, d->cur, s_turn);
        return 0;
    }
    Chan *c = &s_ch[id];
    int adpcm = s->format == NDSP_FORMAT_MONO_ADPCM;
    chan_open(id, d, s->format);
    chan_set(id, s->half ? d->rate / 2 : d->rate, l, r, 1);
    c->snd = s;
    c->seen = s_turn;
    s->refs++;
    int k = 0;
    if (!s->loop_n || s->loop_at) {        /* once as far as the end, then the loop */
        c->wb[k].data_vaddr = s->data;
        c->wb[k].nsamples = s->n;
        if (adpcm) {
            c->ctx.index = s->data[0];
            c->ctx.history0 = d->yn1;
            c->ctx.history1 = d->yn2;
            c->wb[k].adpcm_data = &c->ctx;
        }
        ndspChnWaveBufAdd(id, &c->wb[k++]);
    }
    if (s->loop_n) {
        static ndspAdpcmData loops[NCHN];
        uint32_t at = s->loop_at;
        c->wb[k].data_vaddr = s->data + (adpcm ? at / FRAME * 8 : s->format == NDSP_FORMAT_MONO_PCM16 ? at * 2 : at);
        c->wb[k].nsamples = s->loop_n;
        c->wb[k].looping = true;
        if (adpcm) {
            loops[id].index = d->loop_ps;
            loops[id].history0 = d->loop_yn1;
            loops[id].history1 = d->loop_yn2;
            c->wb[k].adpcm_data = &loops[id];
        }
        ndspChnWaveBufAdd(id, &c->wb[k]);
    }
    return 0;
}

/* Music: hand over what the ring holds next, as far as there is room. Moves
 * d->cur on; 1 when the end has been handed over. */
int voice_stream(VoiceDesc *d)
{
    int id = chan_of(d->pb), first = 0;
    float l = d->l * s_master, r = d->r * s_master;
    if (d->format != 0 || d->end <= d->start)
        return 1;
    if (!known(id, d) || !s_ch[id].stream) {
        if (id >= 0)
            chan_stop(id);
        id = chan_get(9.0f);
        if (id < 0)
            return 1;
        Chan *c = &s_ch[id];
        if (!c->ring && !(c->ring = linearAlloc(NCHUNKS * CHUNK * 8)))
            return 1;
        chan_open(id, d, NDSP_FORMAT_MONO_ADPCM);
        c->stream = first = 1;
        c->next = 0;
    }
    Chan *c = &s_ch[id];
    c->seen = s_turn;
    chan_set(id, d->rate, l, r, first);
    int queued = 0, end = 0;
    for (int i = 0; i < NCHUNKS; i++)
        queued += c->wb[i].status == NDSP_WBUF_QUEUED || c->wb[i].status == NDSP_WBUF_PLAYING;
    if (!queued && !first)
        s_n_dry++;
    while (queued < AHEAD && !end) {
        ndspWaveBuf *w = &c->wb[c->next];
        uint8_t *to = c->ring + (uint32_t)c->next * CHUNK * 8;
        uint32_t from = d->cur & ~15u, n = index_of(d->end + 1) - index_of(from);
        int last = n <= CHUNK * FRAME;
        if (!last)
            n = CHUNK * FRAME;
        uint32_t bytes = (n + FRAME - 1) / FRAME * 8;
        memcpy(to, host_ptr(vaddr(from >> 1)), bytes);
        DSP_FlushDataCache(to, bytes);
        memset(w, 0, sizeof *w);
        w->data_vaddr = to;
        w->nsamples = n;
        if (first) {
            c->ctx.index = to[0];
            c->ctx.history0 = d->yn1;
            c->ctx.history1 = d->yn2;
            w->adpcm_data = &c->ctx;
            first = 0;
        }
        ndspChnWaveBufAdd(id, w);
        c->next = (c->next + 1) % NCHUNKS;
        queued++;
        d->cur = from + n / FRAME * 16 + 2;
        if (last) {
            d->cur = d->start;
            end = !d->looping;
        }
    }
    return end;
}

/* where the game finds its sound next time, and whether it is over for it:
 * then what has been handed over still plays */
void voice_left(uint32_t pb, uint32_t cur, int over)
{
    int id = chan_of(pb);
    if (id < 0)
        return;
    s_ch[id].cur = cur;
    if (over && s_ch[id].snd && s_ch[id].snd->loop_n)
        chan_stop(id);                     /* the chip would go on for ever */
    else if (over)
        s_ch[id].pb = 0;
}

void voice_stop(uint32_t pb)
{
    int id = chan_of(pb);
    if (id >= 0)
        chan_stop(id);
}

void voices_begin(void) { s_turn++; }

void voices_end(void)
{
    for (int i = 0; i < NVOICES; i++)
        if (s_ch[i].pb && s_ch[i].seen != s_turn)
            chan_stop(i);
    for (int i = 0; i < NCHN; i++)
        if (s_ch[i].fresh) {
            s_ch[i].fresh = 0;
            ndspChnSetPaused(i, false);
        }
    if (s_turn % 2000 == 0) {
        rt_log("[voices] %lu started, %lu found no channel and %lu no room, %lu sounds prepared, music ran dry %lu times; %lu KiB kept",
               (unsigned long)s_n_started, (unsigned long)s_n_full, (unsigned long)s_n_room, (unsigned long)s_n_made, (unsigned long)s_n_dry,
               (unsigned long)(s_bytes >> 10));
        s_n_started = s_n_full = s_n_room = s_n_made = s_n_dry = 0;
    }
}

void voices_master(float v) { s_master = v; }

#else
int voice_play(const VoiceDesc *d) { (void)d; return 0; }
int voice_stream(VoiceDesc *d) { (void)d; return 1; }
void voice_left(uint32_t pb, uint32_t cur, int over) { (void)pb; (void)cur; (void)over; }
void voice_stop(uint32_t pb) { (void)pb; }
void voices_begin(void) {}
void voices_end(void) {}
void voices_master(float v) { (void)v; }
#endif
