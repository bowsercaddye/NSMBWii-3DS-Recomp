/* The link of net.c on a 3DS: UDS, the system's local wireless. One console
 * makes a network of two places, the other looks for it. Before the game
 * starts the guest asks for the host's save piece by piece; from then on only
 * net.c's step packets travel. Every packet can get lost: whoever waits for an
 * answer asks again.
 *
 * Every call to the wireless service waits for a thread of the system on core 1,
 * which the graphics thread leaves little of. On two Old 3DS a step with three
 * of them was some 30 ms longer than for one player, and the game stood still
 * meanwhile. In the game a thread of its own makes them, and the game only leaves
 * and finds its packets in memory.
 *
 *   net_loop   this many ms for a call, and every packet comes back as the other
 *              player's: the first player's side on one console, for tests
 */
#ifdef __3DS__
#include <3ds.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "net.h"
#include "net_link.h"
#include "platform.h"

#define COMM_ID 0x4E534D42u          /* "NSMB": which game a network belongs to */
#define CHANNEL 1
#define APP_MAGIC 0x4C574E53u
static const char k_pass[] = "nsmbw 3ds two players, one game";

#define PIECE 1024
enum { MSG_ASK = 1, MSG_PIECE, MSG_READY, MSG_GO, MSG_BYE };
typedef struct {
    uint32_t magic;
    uint8_t type, file;
    uint16_t len;                    /* MSG_PIECE: bytes in data */
    uint32_t off, size, seed;        /* size: of the whole file; ~0: there is none */
    uint8_t data[PIECE];
} Msg;
#define MSG_MAGIC 0x4E534D32u
#define MSG_HEAD offsetof(Msg, data)
#define NO_FILE 0xFFFFFFFFu

typedef struct { uint32_t magic, version; } AppData;

/* the save, and what the lower screen keeps (hud.c) */
static const char *const k_files[] = {"wiimj2d.sav", "banner.bin", "reserve.txt", "coins.txt"};
#define FILES 4
#define SAVE_FILES 2
#define SAVE_SUB "/title/00010000/534d4e45/data/"
#define FILE_MAX 65536u

static udsBindContext s_bind;
static int s_up, s_connected;
static volatile int s_bye;

typedef struct { uint32_t len; uint8_t data[NET_PACKET]; } Packet;
#define QUEUE 16                     /* the newest has all that is needed: a full queue drops the oldest */
static LightLock s_lock = 1;         /* unlocked */
static Packet s_leaving, s_come[QUEUE];
static uint32_t s_come_first, s_come_count;
static volatile int s_thread;        /* 1: it has the link, 2: it is to end */
static volatile int s_alive = 1;
static Handle s_wake;                /* a packet to send */
static volatile uint32_t s_calls[2], s_call_us[2];   /* sent, asked for one */

static int s_loop;                   /* net_loop */
static Packet s_looped[QUEUE];
static uint32_t s_loop_in, s_loop_out;

/* ------------------------------------------------------------ the screen */

static void say(int row, const char *text) { printf("\x1b[%d;1H%-39.39s", row, text); }

static void screen(const char *a, const char *b)
{
    printf("\x1b[2J");
    say(4, "      New Super Mario Bros. Wii");
    say(6, "  -----------------------------------");
    say(9, a);
    say(11, b);
}

extern volatile uint32_t g_progress; /* the watchdog: waiting for a player is not a hang */

static uint32_t keys(void)
{
    g_progress++;
    gspWaitForVBlank();
    if (!aptMainLoop())
        svcExitProcess();
    hidScanInput();
    return hidKeysDown();
}

/* ------------------------------------------------------------ the network */

static int link_up(void)
{
    if (s_up)
        return 1;
    Result r = udsInit(0x3000, NULL);
    if (R_FAILED(r)) {
        rt_log("[net] udsInit failed: %08lX", (unsigned long)r);
        return 0;
    }
    return s_up = 1;
}

static void link_down(void)
{
    if (!s_up)
        return;
    if (s_connected) {
        if (g_net == NET_HOST)
            udsDestroyNetwork();
        else
            udsDisconnectNetwork();
        udsUnbind(&s_bind);
    }
    udsExit();
    s_up = s_connected = 0;
}

static int push(const void *p, uint32_t n)
{
    if (!s_connected)
        return -1;
    uint64_t t0 = plat_time_us();
    Result r = udsSendTo(g_net == NET_HOST ? 2 : UDS_HOST_NETWORKNODEID, CHANNEL, UDS_SENDFLAG_Default, p, n);
    if (s_loop) {
        svcSleepThread(s_loop * 1000000LL);
        Packet *l = &s_looped[s_loop_in++ % QUEUE];
        memcpy(l->data, p, l->len = n < NET_PACKET ? n : NET_PACKET);
        r = 0;
    }
    s_calls[0]++;
    s_call_us[0] += (uint32_t)(plat_time_us() - t0);
    return R_FAILED(r) ? -1 : (int)n;
}

static int pull(void *p, uint32_t n)
{
    size_t got = 0;
    u16 from = 0;
    if (!s_connected)
        return 0;
    uint64_t t0 = plat_time_us();
    Result r = udsPullPacket(&s_bind, p, n, &got, &from);
    if (s_loop) {
        svcSleepThread(s_loop * 1000000LL);
        r = got = 0;
        if (s_loop_out != s_loop_in) {
            const Packet *l = &s_looped[s_loop_out++ % QUEUE];
            memcpy(p, l->data, got = l->len);
        }
    }
    s_calls[1]++;
    s_call_us[1] += (uint32_t)(plat_time_us() - t0);
    return R_FAILED(r) ? 0 : (int)got;
}

/* a step packet for the game */
static void keep(const void *p, uint32_t n)
{
    LightLock_Lock(&s_lock);
    if (s_come_count == QUEUE) {
        s_come_first++;
        s_come_count--;
    }
    Packet *k = &s_come[(s_come_first + s_come_count++) % QUEUE];
    memcpy(k->data, p, k->len = n < NET_PACKET ? n : NET_PACKET);
    LightLock_Unlock(&s_lock);
}

/* all that has come. 0: nothing */
static int pull_all(void)
{
    static uint32_t buf[(sizeof(Msg) + 3) / 4];
    int any = 0;
    for (int got; (got = pull(buf, sizeof buf)) > 0; any = 1) {
        const Msg *m = (const Msg *)buf;
        if (got < (int)MSG_HEAD || m->magic != MSG_MAGIC) {
            keep(buf, (uint32_t)got);
        } else if (m->type == MSG_BYE) {
            s_bye = 1;
        } else if (m->type == MSG_READY && g_net == NET_HOST) {     /* GO got lost */
            Msg go = {.magic = MSG_MAGIC, .type = MSG_GO};
            push(&go, MSG_HEAD);
        }
    }
    return any;
}

static int both_there(void)
{
    udsConnectionStatus st;
    return s_loop || R_FAILED(udsGetConnectionStatus(&st)) || (st.node_bitmask & 3) == 3;
}

static void link_thread(void *arg)
{
    (void)arg;
    Handle h[2] = {s_wake, s_bind.event};
    uint32_t poll_us = s_loop ? 1000 : 25000;
    uint64_t heard = plat_time_us(), asked = heard, pulled = heard;
    while (s_thread == 1) {
        s32 which = -1;
        svcWaitSynchronizationN(&which, h, 2, false, poll_us * 1000LL);
        Packet out;
        LightLock_Lock(&s_lock);
        out.len = s_leaving.len;
        memcpy(out.data, s_leaving.data, out.len);
        s_leaving.len = 0;
        LightLock_Unlock(&s_lock);
        if (out.len)
            push(out.data, out.len);
        uint64_t now = plat_time_us();
        /* the event says that something came; without it a look now and then */
        if (which == 1 || !svcWaitSynchronization(s_bind.event, 0) || now - pulled > poll_us) {
            svcClearEvent(s_bind.event);
            int any = pull_all();
            pulled = plat_time_us();
            if (any)
                heard = pulled;
        }
        if (now - heard > 100000 && now - asked > 100000) {
            asked = now;
            s_alive = both_there();
        }
    }
    s_thread = 0;
}

static void thread_start(void)
{
    s_thread = 1;
    if (R_FAILED(svcCreateEvent(&s_wake, RESET_ONESHOT)) || plat_service_thread_start(link_thread, NULL, 16 * 1024)) {
        rt_log("[net] no thread for the wireless: the game makes its calls");
        s_thread = 0;
    }
}

static void thread_end(void)
{
    if (!s_thread)
        return;
    s_thread = 2;
    svcSignalEvent(s_wake);
}

/* ------------------------------------------------------- the game's side */

int net_link_send(const void *p, uint32_t n)
{
    if (!s_thread)
        return push(p, n);
    if (n > NET_PACKET)
        return -1;
    LightLock_Lock(&s_lock);
    memcpy(s_leaving.data, p, n);
    s_leaving.len = n;
    LightLock_Unlock(&s_lock);
    svcSignalEvent(s_wake);
    return (int)n;
}

int net_link_recv(void *p, uint32_t n)
{
    int got = 0;
    if (!s_thread && !s_come_count)
        pull_all();
    LightLock_Lock(&s_lock);
    if (s_come_count) {
        const Packet *k = &s_come[s_come_first++ % QUEUE];
        s_come_count--;
        memcpy(p, k->data, k->len < n ? k->len : n);
        got = (int)k->len;
    }
    LightLock_Unlock(&s_lock);
    return got;
}

int net_link_alive(void)
{
    if (s_bye || !s_connected)
        return 0;
    return s_thread ? s_alive : both_there();
}

void net_link_lost(void)
{
    thread_end();
    aptSetHomeAllowed(true);
    aptSetSleepAllowed(true);
}

void net_link_stats(char *out, uint32_t n)
{
    static uint32_t calls[2], us[2];
    uint32_t c[2], u[2];
    for (int i = 0; i < 2; i++) {
        c[i] = s_calls[i] - calls[i];
        u[i] = s_call_us[i] - us[i];
        calls[i] += c[i];
        us[i] += u[i];
    }
    snprintf(out, n, "%lu packets sent, %.1f ms each; asked for one %lu times, %.1f ms each", (unsigned long)c[0],
             c[0] ? u[0] / 1000.0 / c[0] : 0, (unsigned long)c[1], c[1] ? u[1] / 1000.0 / c[1] : 0);
}

void net_shutdown(void)
{
    thread_end();
    for (int i = 0; i < 100 && s_thread; i++)
        svcSleepThread(5000000);
    if (s_connected) {
        Msg m = {.magic = MSG_MAGIC, .type = MSG_BYE};
        for (int i = 0; i < 5; i++) {
            push(&m, MSG_HEAD);
            svcSleepThread(4000000);
        }
    }
    link_down();
}

/* ------------------------------------------------------------ the save */

static void save_path(char *out, size_t n, int file)
{
    snprintf(out, n, "%s%s%s", file < SAVE_FILES || g_net == NET_JOIN ? plat_save_dir() : plat_data_dir(),
             file < SAVE_FILES ? SAVE_SUB : g_net == NET_JOIN ? "/" : "", k_files[file]);
}

static uint8_t *s_file[FILES];
static uint32_t s_size[FILES];

static void read_files(void)
{
    for (int i = 0; i < FILES; i++) {
        char path[160];
        save_path(path, sizeof path, i);
        s_size[i] = NO_FILE;
        FILE *f = fopen(path, "rb");
        if (!f)
            continue;
        s_file[i] = malloc(FILE_MAX);
        if (s_file[i])
            s_size[i] = (uint32_t)fread(s_file[i], 1, FILE_MAX, f);
        fclose(f);
    }
}

static int write_files(void)
{
    char path[160];
    snprintf(path, sizeof path, "%s%s", plat_save_dir(), SAVE_SUB);
    for (char *p = path + strlen(plat_data_dir()); *p; p++)
        if (*p == '/') {
            *p = 0;
            plat_mkdir(path);
            *p = '/';
        }
    for (int i = 0; i < FILES; i++) {
        save_path(path, sizeof path, i);
        remove(path);
        if (s_size[i] == NO_FILE)
            continue;
        FILE *f = fopen(path, "wb");
        if (!f)
            return 0;
        size_t n = fwrite(s_file[i], 1, s_size[i], f);
        if (fclose(f) || n != s_size[i])
            return 0;
    }
    return 1;
}

static void free_files(void)
{
    for (int i = 0; i < FILES; i++) {
        free(s_file[i]);
        s_file[i] = NULL;
    }
}

/* ------------------------------------------------------------ the two sides */

static Msg s_in, s_out;

static int host(void)
{
    udsNetworkStruct net;
    udsGenerateDefaultNetworkStruct(&net, COMM_ID, 0, 2);
    Result r = udsCreateNetwork(&net, k_pass, sizeof k_pass, &s_bind, CHANNEL, UDS_DEFAULT_RECVBUFSIZE);
    if (R_FAILED(r)) {
        rt_log("[net] udsCreateNetwork failed: %08lX", (unsigned long)r);
        return 0;
    }
    s_connected = 1;
    AppData app = {APP_MAGIC, NET_VERSION};
    udsSetApplicationData(&app, sizeof app);
    read_files();
    uint32_t seed = (uint32_t)svcGetSystemTick() * 2654435761u;
    rt_log("[net] waiting for the second player, seed %08lX", (unsigned long)seed);
    screen("  Waiting for the second player...", "  B  Play alone");
    int known = 0;
    for (;;) {
        if (keys() & KEY_B)
            return 0;
        int got;
        while ((got = pull(&s_in, sizeof s_in)) > 0) {
            if (got < (int)MSG_HEAD || s_in.magic != MSG_MAGIC)
                continue;
            if (s_in.type == MSG_READY) {
                s_out = (Msg){.magic = MSG_MAGIC, .type = MSG_GO};
                push(&s_out, MSG_HEAD);
                net_set_seed(seed);
                free_files();
                return 1;
            }
            if (s_in.type != MSG_ASK || s_in.file >= FILES)
                continue;
            if (!known++)
                screen("  Second player found, sending", "  the save...");
            uint32_t size = s_size[s_in.file], have = size == NO_FILE ? 0 : size;
            s_out.magic = MSG_MAGIC;
            s_out.type = MSG_PIECE;
            s_out.file = s_in.file;
            s_out.off = s_in.off;
            s_out.size = size;
            s_out.seed = seed;
            s_out.len = s_in.off >= have ? 0 : have - s_in.off < PIECE ? (uint16_t)(have - s_in.off) : PIECE;
            memcpy(s_out.data, s_file[s_in.file] ? s_file[s_in.file] + (s_out.len ? s_in.off : 0) : s_out.data,
                   s_out.len);
            push(&s_out, MSG_HEAD + s_out.len);
        }
    }
}

static int find_host(void)
{
    uint8_t *buf = memalign(4, 0x4000);
    if (!buf)
        return 0;
    screen("  Looking for the first player...", "  B  Play alone");
    int ok = 0;
    while (!ok && !(keys() & KEY_B)) {
        udsNetworkScanInfo *found = NULL;
        size_t n = 0;
        memset(buf, 0, 0x4000);
        if (R_FAILED(udsScanBeacons(buf, 0x4000, &found, &n, COMM_ID, 0, NULL, false)))
            n = 0;
        for (size_t i = 0; i < n && !ok; i++) {
            AppData app = {0};
            size_t len = 0;
            if (R_FAILED(udsGetNetworkStructApplicationData(&found[i].network, &app, sizeof app, &len)) ||
                len != sizeof app || app.magic != APP_MAGIC)
                continue;
            if (app.version != NET_VERSION) {
                say(13, "  The other console has another version");
                continue;
            }
            Result r = udsConnectNetwork(&found[i].network, k_pass, sizeof k_pass, &s_bind, UDS_BROADCAST_NETWORKNODEID,
                                         UDSCONTYPE_Client, CHANNEL, UDS_DEFAULT_RECVBUFSIZE);
            if (R_SUCCEEDED(r))
                ok = s_connected = 1;
            else
                rt_log("[net] udsConnectNetwork failed: %08lX", (unsigned long)r);
        }
        free(found);
    }
    free(buf);
    return ok;
}

static int join(void)
{
    if (!find_host())
        return 0;
    rt_log("[net] connected to the first player");
    screen("  Connected, getting the save...", "  B  Play alone");
    int file = 0, ready = 0;
    uint32_t off = 0, seed = 0;
    uint64_t asked = 0, heard = plat_time_us();
    for (;;) {
        uint64_t now = plat_time_us();
        if ((keys() & KEY_B) || now - heard > 15000000) {
            rt_log("[net] the first player does not answer");
            free_files();
            return 0;
        }
        int ask = now - asked > 100000, got;
        do {
            if (ask) {
                s_out = (Msg){.magic = MSG_MAGIC, .type = ready ? MSG_READY : MSG_ASK, .file = (uint8_t)file, .off = off};
                push(&s_out, MSG_HEAD);
                asked = now;
                ask = 0;
                svcSleepThread(1500000);
            }
            got = pull(&s_in, sizeof s_in);
            if (got <= 0)
                break;
            heard = now;
            if (ready && (s_in.magic != MSG_MAGIC || (got >= (int)MSG_HEAD && s_in.type == MSG_GO))) {
                if (s_in.magic != MSG_MAGIC)     /* its first step can come before its GO */
                    keep(&s_in, (uint32_t)got);
                net_set_seed(seed);
                free_files();
                return 1;
            }
            if (ready || got < (int)MSG_HEAD || s_in.magic != MSG_MAGIC || s_in.type != MSG_PIECE ||
                s_in.file != file || s_in.off != off || got != (int)MSG_HEAD + s_in.len)
                continue;
            seed = s_in.seed;
            s_size[file] = s_in.size;
            uint32_t size = s_in.size == NO_FILE ? 0 : s_in.size;
            if (size > FILE_MAX || off + s_in.len > size || (!s_file[file] && !(s_file[file] = malloc(FILE_MAX))))
                return 0;
            memcpy(s_file[file] + off, s_in.data, s_in.len);
            off += s_in.len;
            if (off >= size) {
                off = 0;
                if (++file == FILES) {
                    if (!write_files()) {
                        rt_log("[net] cannot write the save to %s", plat_save_dir());
                        free_files();
                        return 0;
                    }
                    ready = 1;
                }
            }
            ask = 1;
        } while (got > 0);
    }
}

/* Alone unless a button says otherwise within three seconds. */
static int choose(void)
{
    int fixed = rt_debug_num("net_mode", 0);
    if (fixed == NET_HOST || fixed == NET_JOIN) {
        for (int i = rt_debug_num("net_delay", 0) * 60; i > 0; i--)
            keys();                      /* time to put an emulator into a room */
        return fixed;
    }
    if (rt_debug_num("skip_intro", 0) || rt_debug_flag("pad_script") || rt_debug_flag("autoplay"))
        return NET_OFF;
    screen("  A  One player", "  X  Two players: start a game");
    say(13, "  Y  Two players: join a game");
    say(17, "  Two players need two consoles with");
    say(18, "  this game, both with wireless on.");
    hidScanInput();
    for (int left = 180; left > 0; left--) {
        if (left % 60 == 0) {
            char b[48];
            snprintf(b, sizeof b, "  One player in %d...", left / 60);
            say(22, b);
        }
        uint32_t k = keys();
        if (k & KEY_X)
            return NET_HOST;
        if (k & KEY_Y)
            return NET_JOIN;
        if (k)
            break;
    }
    return NET_OFF;
}

void net_menu(void)
{
    if (rt_debug_flag("net_test")) {
        g_net = NET_TEST;
        return;
    }
    if ((s_loop = rt_debug_num("net_loop", 0)) > 0) {
        udsNetworkStruct net;
        g_net = NET_HOST;
        udsGenerateDefaultNetworkStruct(&net, COMM_ID, 0, 2);
        if (!link_up() || R_FAILED(udsCreateNetwork(&net, k_pass, sizeof k_pass, &s_bind, CHANNEL, UDS_DEFAULT_RECVBUFSIZE)))
            rt_fatal("net_loop: no network");
        s_connected = 1;
        thread_start();
        return;
    }
    int want = choose();
    if (want != NET_OFF) {
        g_net = want;                    /* the save folder and the link go by it */
        if (!link_up()) {
            screen("  No local wireless: is it switched on?", "  Playing alone.");
            for (int i = 0; i < 180; i++)
                keys();
            g_net = NET_OFF;
        } else if (!(want == NET_HOST ? host() : join())) {
            free_files();
            link_down();
            g_net = NET_OFF;
        } else {
            rt_log("[net] both are ready: %s", want == NET_HOST ? "first player" : "second player");
            thread_start();
            aptSetHomeAllowed(false);    /* the other console would only wait */
            aptSetSleepAllowed(false);
        }
    }
    printf("\x1b[2J");
}
#endif
