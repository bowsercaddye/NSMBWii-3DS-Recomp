#pragma once
#include <stdint.h>
uint32_t rt_guest_sp(void);          /* the running guest thread's r1, for profiling */
#include "ppc_context.h"

/* Guest memory is one piece: MEM1, and MEM2 right behind it instead of at
 * 0x90000000 (config/patches.txt says why). */
#define MEM1_SIZE 0x01800000u
#define MEM2_BASE 0x81800000u
#define MEM2_END 0x84C00000u           /* 52 of its 64 MiB: a console keeps the rest for itself */
/* behind it the RELs' data (recomp/analyze.py) and the locked cache */
#define REL_DATA_BASE MEM2_END
#define RT_LOCKED_CACHE 0x84CF0000u
#define RT_WPAD_BLOCKS 0x84CF4000u     /* hle_KPADInit: 4 of 4 KiB */
#define RT_HIGH_END 0x84CF8000u
#define GUEST_END 0x84D00000u
#define GUEST_RAM (GUEST_END - 0x80000000u)
/* The DOL's PowerPC code: it runs recompiled, nobody reads it, and it is not loaded. */
#define DOL_CODE 0x80010000u
#define DOL_CODE_END 0x802D0000u
/* the last 128 KiB of MEM2, hidden from the game's arena, for runtime use
 * (exception context, IOS request buffers) */
#define RT_SCRATCH_BASE (MEM2_END - 0x20000u)
#define RT_EXC_CONTEXT  (RT_SCRATCH_BASE + 0x0000u)   /* OSContext, 0x2C8 bytes */

#define MSR_EE 0x8000u

extern uint8_t *g_mem1, *g_mem2;

#if defined(_MSC_VER)
#include <intrin.h>
#define RT_NORETURN __declspec(noreturn)
#define RT_PRINTF(a, b)
/* the few of GCC's atomics the runtime uses, on 32-bit values */
#define __ATOMIC_SEQ_CST 0
#define __sync_synchronize() _mm_mfence()
#define __atomic_add_fetch(p, n, o) (_InterlockedExchangeAdd((volatile long *)(p), (n)) + (n))
#define __atomic_sub_fetch(p, n, o) (_InterlockedExchangeAdd((volatile long *)(p), -(n)) - (n))
#define __atomic_load_n(p, o) _InterlockedOr((volatile long *)(p), 0)
#else
#define RT_NORETURN __attribute__((noreturn))
#define RT_PRINTF(a, b) __attribute__((format(printf, a, b)))
#endif

/* memory.c */
int mem_init(void);
void lowmem_init(const uint8_t *disc_header);
void *guest_ptr(uint32_t addr);
void guest_write(uint32_t addr, const void *src, uint32_t len);
void guest_read(void *dst, uint32_t addr, uint32_t len);

/* iso.c: unencrypted Wii disc image, game partition */
int iso_open(const char *path);
int iso_read(uint64_t part_offset, void *dst, uint32_t len);   /* partition-relative */
uint32_t iso_read_ahead(uint64_t part_offset, void *dst, uint32_t len);  /* for ios_poll's thread: iso_read lets that finish */
void iso_seen(uint64_t part_offset, uint32_t len);             /* the game asks for what that thread has read */
void iso_count(int kept);
void iso_log(void);
void ios_poll(void);                                           /* answer a read that has come in */
int ios_reading(void);                                         /* 1: one is under way */
/* Which part of the opening the game last loaded files for. */
enum { OPENING_BOOT, OPENING_TITLE, OPENING_MOVIE, OPENING_MAP };
extern volatile int g_opening;
void iso_watch(uint64_t off, uint32_t len, int part);           /* reads there set g_opening */
enum { ISO_PICTURE_FONT = 100 };                                /* ... or are patched */
#define PICTURE_FONT_SIZE 262568u
uint8_t port_splash(int x, int y);                              /* port_art.c */
void port_patch_font(uint32_t off, uint8_t *p, uint32_t len);
uint32_t iso_open_course(const char *path);                     /* its size, 0 without one */
#define ISO_COURSE_OFFSET 0x3C0000000ull                        /* where iso_read serves it */
int iso_read_aside(uint64_t part_offset, void *dst, uint32_t len); /* for the lower screen's thread: a file of its own */
int iso_read_raw(uint64_t disc_offset, void *dst, uint32_t len);
/* sound_3ds.c: samples read from the disc when first played */
int samples_skip(uint64_t off, uint32_t guest, const uint8_t *data, uint32_t n);
void samples_need(uint32_t guest, uint32_t n);
void samples_log(void);
uint64_t iso_partition_offset(void);

/* loader.c */
int load_dol_from_iso(uint32_t *entry);
int load_fst_from_iso(void);
int load_rel_image(const char *path);

/* cpu.c */
ppc_func_t lookup_function(uint32_t addr);
const char *symbol_name(uint32_t addr, uint32_t *offset);   /* nearest symbol <= addr */
uint32_t symbol_addr(const char *name);                      /* 0 if unknown */

/* hle_os.c */
uint64_t rt_ticks(void);           /* Wii timebase (60.75 MHz) */
void rt_os_boot(uint32_t entry);   /* runs __start on the main host thread */
void rt_dec_write(uint32_t v);
uint32_t rt_dec_read(void);
void rt_queue_callback(uint32_t fn, uint32_t arg0, uint32_t arg1);  /* "interrupt context" call */
/* Guest-visible time (VI, decrementer, AI/DSP). It follows real time but
 * slows down when the host cannot keep up, as on a slower console. */
uint64_t rt_time_us(void);
/* the guest or a device wrote this range of guest memory (gx_texture.c) */
void gx_mem_written(uint32_t addr, uint32_t len);
uint64_t rt_guest_to_real_us(uint64_t guest);
void rt_time_adapt(void);
/* coarse time accounting per subsystem (3DS builds; logged every 120 frames) */
/* PROF_RINGFULL and PROF_GXSYNC are the two places the guest thread blocks on
 * the GX thread. Without them that time falls into the guest's residual,
 * which makes the game look expensive when it is only waiting -- and they are
 * what says whether core 0 or core 2 is the critical path.
 *
 * Which thread each bucket is charged to matters, because the two run at the
 * same time and a percentage only means anything against one thread's wall
 * clock:
 *   core 0, the guest:    PROF_AUDIO, PROF_IDLE, PROF_RINGFULL, PROF_GXSYNC
 *   core 2, the renderer: PROF_TL, PROF_SUBMIT, PROF_TEX, PROF_GPUWAIT
 * PROF_TEX is a part of PROF_SUBMIT, not a bucket beside it. The renderer's
 * whole time is PROF_GX; of it, PROF_LIST is spent on the models' lists, with
 * PROF_STATE (setting up for them) and PROF_CHECK (have they changed?) inside,
 * and PROF_COPY on copies out of the frame buffer and handing over a picture.
 *
 * There is deliberately no bucket for the write-gather pipe. One was tried:
 * plat_time_us is an SVC and costs more than the few dozen instructions of
 * fifo_put, so sampling one call in 256 and scaling reported that path as
 * 93% of core 0 where game code was 87%, with one window at 481%. A section
 * too short to bracket has to be weighed by cutting it and watching the
 * frame rate, not by timing it from the inside. rt_prof_frame
 * reports the two threads on two lines for this reason; the single line it
 * used to print subtracted core 2's time from core 0's wall clock and
 * reported a "game+rest" of -31%. */
enum { PROF_TL, PROF_SUBMIT, PROF_TEX, PROF_AUDIO, PROF_GPUWAIT, PROF_IDLE,
       PROF_RINGFULL, PROF_GXSYNC,
       PROF_GX, PROF_LIST, PROF_STATE, PROF_CHECK, PROF_COPY, PROF_SLOTS };
#ifdef __3DS__
uint64_t plat_time_us(void);
extern uint64_t g_prof_us[PROF_SLOTS];
#define PROF_BEGIN(name) uint64_t prof_t0_##name = plat_time_us()
#define PROF_END(name, slot) (g_prof_us[slot] += plat_time_us() - prof_t0_##name)
/* Per-primitive sections: the clock is an SVC, several hundred cycles on
 * hardware and far more under Azahar, so only one primitive in RT_PROF_EVERY
 * (a power of two) is timed and the result scaled. At thousands of primitives
 * a frame even that adds up: -DRT_PROF_EVERY=0 drops the timestamps and with
 * them the T&L / submit split of the [prof] line. */
#ifndef RT_PROF_EVERY
#define RT_PROF_EVERY 64
#endif
extern uint32_t g_prof_tick;
/* Sections entered hundreds of times a picture: timed in one picture of eight */
extern int g_prof_pic;
#define PROF_PBEGIN(name) uint64_t prof_t0_##name = g_prof_pic ? plat_time_us() : 0
#define PROF_PEND(name, slot) \
    (prof_t0_##name ? (void)(g_prof_us[slot] += (plat_time_us() - prof_t0_##name) * 8) : (void)0)
#if RT_PROF_EVERY
#define PROF_SBEGIN(name) uint64_t prof_t0_##name = (g_prof_tick & (RT_PROF_EVERY - 1)) ? 0 : plat_time_us()
#define PROF_SEND(name, slot) \
    (prof_t0_##name ? (void)(g_prof_us[slot] += (plat_time_us() - prof_t0_##name) * RT_PROF_EVERY) : (void)0)
#else
#define PROF_SBEGIN(name) ((void)0)
#define PROF_SEND(name, slot) ((void)0)
#endif
#else
#define PROF_BEGIN(name) ((void)0)
#define PROF_END(name, slot) ((void)0)
#define PROF_SBEGIN(name) ((void)0)
#define PROF_SEND(name, slot) ((void)0)
#endif
uint32_t rt_prof_frame(void);   /* frames in the window just reported, else 0 */
/* Debug switch, on when a file of that name exists in the data directory
 * (3DS: sdmc:/3ds/nsmbw/<name>). Rebuilding takes long enough that an
 * optimization is better turned off at run time than at compile time; each
 * caller reads its switch once and the answer is logged. */
int rt_debug_flag(const char *name);
int rt_debug_num(const char *name, int def);
void rt_crash_report(void (*out)(const char *line));
/* 3DS hang/crash reports: where the graphics backend is, and frames shown */
extern volatile uint32_t g_gfx_stage, g_progress;
/* g_progress counts logical frames, drawn or skipped. g_frames_drawn counts
 * only those a picture was actually produced for, which is what the player
 * sees. Reporting g_progress alone overstates the visible frame rate by the
 * reciprocal of the drawn fraction -- threefold under the default pacing,
 * which draws one frame in three. */
extern volatile uint32_t g_frames_drawn;
/* sound mixing beside the game (aud_worker.c) */
enum { AUD_LIST, AUD_REVERB, AUD_DELAY };
void aud_give(int kind, uint32_t fx, const uint32_t *buf);
int aud_async(void);
uint32_t aud_lists_done(void);
void aud_drain(void);

void rt_raise(void);               /* something became deliverable */

/* hw.c: hardware registers */
void hw_init(void);
void hw_update(void);              /* time-driven devices (VI retrace) */
int hw_external_pending(void);     /* PI cause & mask */
void hw_state_log(void);           /* PE/PI/ring state, for a stall report */
void rt_irq_log(void);             /* interrupt delivery state and counts */
void gx_fifo_write8(uint8_t v);
void gx_fifo_write16(uint16_t v);
void gx_fifo_write32(uint32_t v);

/* hle_ios.c */
void ios_init(void);

void rt_log(const char *fmt, ...) RT_PRINTF(1, 2);
RT_NORETURN void rt_fatal(const char *fmt, ...) RT_PRINTF(1, 2);
