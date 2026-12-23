/* voices.c: the game's voices on the sound chip's own channels */
#ifndef VOICES_H
#define VOICES_H
#include <stdint.h>

typedef struct {
    uint32_t pb;                    /* the voice's parameter block: its name */
    uint32_t start, end, cur;       /* as in Acc (ax_hle.c) */
    uint16_t format;
    int looping;
    int16_t coefs[16], yn1, yn2, loop_yn1, loop_yn2;
    uint16_t loop_ps;
    float rate, l, r;               /* Hz; volumes, 1.0 as recorded */
} VoiceDesc;

int dsp_direct(void);               /* dsp.c: are they in use? */
void voices_begin(void);            /* one turn of the sound library */
int voice_play(const VoiceDesc *d); /* 1: was playing already */
int voice_stream(VoiceDesc *d);     /* 1: that was the end of it */
void voice_left(uint32_t pb, uint32_t cur, int over);
void voice_stop(uint32_t pb);
void voices_end(void);
void voices_master(float v);

/* ax_hle.c: samples of d's sound from address `from` on, some at a time */
void ax_decode_from(const VoiceDesc *d, uint32_t from);
void ax_decode(int16_t *out, uint32_t n);
int samples_on_disc(uint32_t guest); /* sound_3ds.c: part of the archive */
#endif
