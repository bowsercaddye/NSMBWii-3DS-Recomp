/* Reads the user's unencrypted Wii disc image (same format extract_disc.py
 * accepts). All disc access in the game goes through /dev/di, which ends here. */
#include <stdio.h>
#include "runtime.h"
#include "platform.h"
#ifdef __3DS__
#include <unistd.h>
#endif

static FILE *s_iso;
static char s_path[128];
static uint64_t s_part_data;   /* absolute offset of the game partition's data */

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

#ifndef __3DS__
static int seek64(FILE *f, uint64_t off)
{
#ifdef _MSC_VER
    return _fseeki64(f, (long long)off, SEEK_SET);
#else
    return fseeko(f, (off_t)off, SEEK_SET);
#endif
}
#endif

int iso_read_raw(uint64_t off, void *dst, uint32_t len)
{
#ifdef __3DS__
    /* In one request. fread makes three of a block of music, and each waits
     * for the system's services to have their turn: on an Old 3DS they share
     * a core with the graphics thread. */
    if (!s_iso || lseek(fileno(s_iso), (off_t)off, SEEK_SET) < 0)
        return -1;
    size_t got = 0;
    while (got < len) {
        ssize_t n = read(fileno(s_iso), (uint8_t *)dst + got, len - got);
        if (n <= 0)
            break;
        got += (size_t)n;
    }
#else
    if (!s_iso || seek64(s_iso, off))
        return -1;
    size_t got = fread(dst, 1, len, s_iso);
#endif
    if (got < len)   /* trimmed image: unused tail reads as zeros */
        memset((uint8_t *)dst + got, 0, len - got);
    return 0;
}

/* The game's reads do not wait for these, nor these for them. One thread only. */
int iso_read_aside(uint64_t off, void *dst, uint32_t len)
{
    static FILE *f;
    if (!f) {
        if (!(f = fopen(s_path, "rb")))
            return -1;
        setvbuf(f, NULL, _IONBF, 0);
    }
#ifdef __3DS__
    return lseek(fileno(f), (off_t)(s_part_data + off), SEEK_SET) < 0 || read(fileno(f), dst, len) != (ssize_t)len ? -1 : 0;
#else
    return seek64(f, s_part_data + off) || fread(dst, 1, len, f) != len ? -1 : 0;
#endif
}

volatile int g_opening;
static struct { uint64_t off; uint32_t len; int part; } s_watch[24];
static int s_nwatch;

void iso_watch(uint64_t off, uint32_t len, int part)
{
    if (s_nwatch == 24)
        return;
    s_watch[s_nwatch].off = off;
    s_watch[s_nwatch].len = len;
    s_watch[s_nwatch++].part = part;
}

/* The replacement course, see replace_course in loader.c. */
static FILE *s_course;

uint32_t iso_open_course(const char *path)
{
    s_course = fopen(path, "rb");
    if (!s_course)
        return 0;
    fseek(s_course, 0, SEEK_END);
    return (uint32_t)ftell(s_course);
}

int iso_read(uint64_t off, void *dst, uint32_t len)
{
    while (ios_reading() == 1)             /* one file, one place in it */
        plat_sleep_us(100);
    return iso_read_now(off, dst, len);
}

int iso_read_now(uint64_t off, void *dst, uint32_t len)
{
    for (int i = 0; i < s_nwatch; i++)
        if (off < s_watch[i].off + s_watch[i].len && s_watch[i].off < off + len && s_watch[i].part != ISO_PICTURE_FONT &&
            g_opening != s_watch[i].part) {
            g_opening = s_watch[i].part;
            rt_log("[opening] part %d", g_opening);
        }
    if (s_course && off >= ISO_COURSE_OFFSET) {
        fseek(s_course, (long)(off - ISO_COURSE_OFFSET), SEEK_SET);
        size_t got = fread(dst, 1, len, s_course);
        memset((uint8_t *)dst + got, 0, len - got);
        return 0;
    }
    int r = iso_read_raw(s_part_data + off, dst, len);
    for (int i = 0; i < s_nwatch && !r; i++) {
        uint64_t f = s_watch[i].off;
        if (s_watch[i].part != ISO_PICTURE_FONT || off >= f + s_watch[i].len || f >= off + len)
            continue;
        uint32_t lead = off < f ? (uint32_t)(f - off) : 0;
        port_patch_font(off < f ? 0 : (uint32_t)(off - f), (uint8_t *)dst + lead, len - lead);
    }
    return r;
}

uint64_t iso_partition_offset(void) { return s_part_data; }

int iso_open(const char *path)
{
    uint8_t hdr[0x62], b[8];
    snprintf(s_path, sizeof s_path, "%s", path);
    s_iso = fopen(path, "rb");
    if (!s_iso)
        return -1;
    iso_read_raw(0, hdr, sizeof hdr);
    if (be32(hdr + 0x18) != 0x5D1C9EA3) {
        rt_log("%s: not a Wii disc image", path);
        return -1;
    }
    if (!hdr[0x60] || !hdr[0x61]) {
        rt_log("%s: encrypted image; convert it to an unencrypted ISO first", path);
        return -1;
    }
    for (int group = 0; group < 4; group++) {
        iso_read_raw(0x40000 + group * 8, b, 8);
        uint32_t count = be32(b), table = be32(b + 4) << 2;
        for (uint32_t i = 0; i < count; i++) {
            iso_read_raw(table + i * 8ull, b, 8);
            if (be32(b + 4) != 0)
                continue;
            uint64_t part = (uint64_t)be32(b) << 2;
            iso_read_raw(part + 0x2B8, b, 4);
            s_part_data = part + ((uint64_t)be32(b) << 2);
            return 0;
        }
    }
    rt_log("%s: no game partition", path);
    return -1;
}
