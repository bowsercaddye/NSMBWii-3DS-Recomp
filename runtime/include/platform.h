/* Host abstraction: the same runtime builds for 3DS (libctru) and for a PC
 * debug build (Win32). */
#pragma once
#include <stdint.h>
#include <stddef.h>

typedef struct plat_sem plat_sem;

plat_sem *plat_sem_create(void);
void plat_sem_wait(plat_sem *s);
void plat_sem_post(plat_sem *s);

/* Starts a host thread running fn(arg). */
int plat_thread_start(void (*fn)(void *), void *arg, uint32_t stack_size);
/* a helper that sleeps most of the time but must preempt guest threads when it
 * wakes (the 3DS does not time-slice threads of equal priority) */
int plat_service_thread_start(void (*fn)(void *), void *arg, uint32_t stack_size);
/* the graphics pipeline (GX command processor + renderer): on a core of its
 * own where there is one, so it runs alongside the game */
int plat_gx_thread_start(void (*fn)(void *), void *arg, uint32_t stack_size);
/* the sound mixer: on the same core as the graphics pipeline, ahead of it */
int plat_audio_thread_start(void (*fn)(void *), void *arg, uint32_t stack_size);

uint64_t plat_time_us(void);         /* monotonic microseconds */
void plat_sleep_us(uint32_t us);
uint32_t plat_cpu_count(void);

void plat_log_write(const char *line); /* one line, no newline */
/* Bottom-screen status panel, once per presented frame (it rate-limits
 * itself). Pass the primitives drawn in the frame just finished. */
void plat_status(uint32_t prims);
const char *plat_data_dir(void);       /* writable data: log, frame dumps */
const char *plat_save_dir(void);       /* the emulated NAND (save data), no trailing slash */
const char *plat_asset_dir(void);      /* read-only game files: game.iso, rel_image.bin */
int plat_mkdir(const char *path);

/* Called once per emulated vblank from the guest-visible side; returns 0 when
 * the user asked to quit. */
int plat_frame(void);

/* Abstract buttons, mapped to the sideways Wii Remote by hle_input.c */
enum {
    PAD_UP = 1 << 0, PAD_DOWN = 1 << 1, PAD_LEFT = 1 << 2, PAD_RIGHT = 1 << 3,
    PAD_JUMP = 1 << 4, PAD_RUN = 1 << 5, PAD_SHAKE = 1 << 6,
    PAD_PLUS = 1 << 7, PAD_MINUS = 1 << 8, PAD_A = 1 << 9, PAD_B = 1 << 10,
};
/* The upper half is how far the remote is turned, like a steering wheel: the
 * sine of the angle, 0x4000 = 1, more than 0 when it is turned to the right. */
#define PAD_TILT(t) ((uint32_t)(uint16_t)(int16_t)(t) << 16)
#define PAD_TILT_OF(pad) ((int16_t)((pad) >> 16))
uint32_t plat_input(void);

/* bytes free: C heap, memory the GPU reads, and what the system has left */
void plat_memory(uint32_t *heap, uint32_t *linear, uint32_t *title);

/* Audio out: n stereo frames of big-endian s16 at 32 kHz */
void plat_audio_submit(const uint8_t *be_samples, uint32_t n);
int plat_audio_init(void);                /* 0: no sound output */
int plat_audio_queued(void);              /* stereo samples waiting to be played */

/* PC: show a presented frame (RGBA) in the game window */
void plat_show_frame(const uint8_t *rgba, int w, int h);
