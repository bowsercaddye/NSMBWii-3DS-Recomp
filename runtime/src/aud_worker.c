/* The sound chip's work on a core of its own.
 *
 * On the console the DSP mixes while the CPU goes on with the game, and the
 * game is written for that: it hands over a command list and leaves the voices
 * alone until the DSP reports back. So the mixing can run beside the game here
 * too, and with it the two bus effects, which the game runs itself but only
 * reads the results of a block later, through the mixer.
 *
 * One worker takes the jobs in the order they were given, on the renderer's
 * core and ahead of it: it needs a fraction of a millisecond at a time. With
 * no second core everything runs where it is called. */
#include "runtime.h"
#include "guest_ram.h"
#include "platform.h"
#include "voices.h"

#define NJOBS 32

void ax_process_cmdlist(uint32_t addr);
void aud_reverb(const uint32_t buf[3], uint32_t fx);
void aud_delay(const uint32_t buf[3], uint32_t fx);

typedef struct { int kind; uint32_t fx, buf[3]; } Job;
static Job s_jobs[NJOBS];
static volatile uint32_t s_given, s_taken;       /* taken: finished */
static volatile uint32_t s_lists_done;
static plat_sem *s_wake;
static int s_on = -1;

static void run(const Job *j)
{
    if (j->kind == AUD_LIST)
        ax_process_cmdlist(j->fx);
    else if (j->kind == AUD_REVERB)
        aud_reverb(j->buf, j->fx);
    else
        aud_delay(j->buf, j->fx);
}

static void worker(void *arg)
{
    (void)arg;
    for (;;) {
        plat_sem_wait(s_wake);
        __sync_synchronize();
        Job *j = &s_jobs[s_taken % NJOBS];
        run(j);
        __sync_synchronize();
        if (j->kind == AUD_LIST) {
            s_lists_done++;
            __sync_synchronize();
        }
        s_taken++;
        rt_raise();
    }
}

int aud_async(void)
{
    if (s_on < 0) {
        s_on = 0;
        /* an Old 3DS reads samples from the disc image as it goes, which is
         * the game thread's to do; and with voices.c there is nothing to mix */
        if (plat_cpu_count() > 1 && !g_old3ds && !dsp_direct() && !rt_debug_flag("audio_sync")) {
            s_wake = plat_sem_create();
            s_on = s_wake && plat_audio_thread_start(worker, NULL, 32 * 1024) == 0;
        }
        rt_log("audio: mixing %s", s_on ? "on the second core" : "in line");
    }
    return s_on;
}

uint32_t aud_lists_done(void) { return s_lists_done; }

void aud_give(int kind, uint32_t fx, const uint32_t *buf)
{
    Job j = {kind, fx, {0}};
    if (buf)
        memcpy(j.buf, buf, sizeof j.buf);
    if (!aud_async()) {
        run(&j);
        if (kind == AUD_LIST)
            s_lists_done++;
        return;
    }
    while (s_given - s_taken >= NJOBS)
        plat_sleep_us(50);
    s_jobs[s_given % NJOBS] = j;
    __sync_synchronize();
    s_given++;
    plat_sem_post(s_wake);
}

void aud_drain(void)
{
    while (s_taken != s_given)
        plat_sleep_us(50);
    __sync_synchronize();
}

/* Before the game sets up, clears or frees an effect, or runs one of those
 * that are not done here on the same buffers: let the worker finish. */
void hook_AudioDrain(PPCContext *c, void (*orig)(PPCContext *))
{
    aud_drain();
    orig(c);
}
