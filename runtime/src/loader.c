/* Loads main.dol from the disc image and the REL image produced by the recompiler. */
#include <stdio.h>
#include <stdlib.h>
#include "runtime.h"
#include "platform.h"

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

int load_dol_from_iso(uint32_t *entry)
{
    uint8_t hdr[0x440], dh[0x100];
    iso_read(0, hdr, sizeof hdr);
    uint64_t dol = (uint64_t)be32(hdr + 0x420) << 2;
    iso_read(dol, dh, sizeof dh);
    for (int i = 0; i < 18; i++) {
        uint32_t off = be32(dh + i * 4), addr = be32(dh + 0x48 + i * 4), len = be32(dh + 0x90 + i * 4);
        if (!len)
            continue;
        static uint8_t buf[0x8000];
        for (uint32_t done = 0; done < len;) {
            uint32_t n = len - done < sizeof buf ? len - done : (uint32_t)sizeof buf;
            /* not the code, except its first and last page: see DOL_CODE */
            uint32_t a = addr + done;
            if (a >= DOL_CODE && a < DOL_CODE_END) {
                uint32_t left = DOL_CODE_END - a;
                done += left < len - done ? left : len - done;
                continue;
            }
            if (a < DOL_CODE && n > DOL_CODE - a)
                n = DOL_CODE - a;
            iso_read(dol + off + done, buf, n);
            guest_write(a, buf, n);
            done += n;
        }
    }
    /* bss: __init_data clears it too, but MEM1 starts zeroed anyway */
    *entry = be32(dh + 0xE0);
    return 0;
}

/* A file "course.arc" in sdmc:/3ds/nsmbw/ takes the place of the first course
 * of the map (01-01), for looking at any level, or any spot of one, without a
 * save that has reached it. Its entry in the file table is pointed at an
 * offset past the end of a disc, which iso_read serves from the file. */
static void replace_course(uint8_t *fst, uint32_t size)
{
    char path[128];
    snprintf(path, sizeof path, "%scourse.arc", plat_data_dir());
    uint32_t len = iso_open_course(path), n = be32(fst + 8);
    for (uint32_t i = 1; len && i < n && n * 12 < size; i++) {
        uint8_t *e = fst + i * 12;
        uint32_t off = n * 12 + (be32(e) & 0xFFFFFF);
        if (e[0] || off >= size || strcmp((const char *)fst + off, "01-01.arc"))
            continue;
        uint32_t v[2] = {(uint32_t)(ISO_COURSE_OFFSET >> 2), len};
        for (int k = 0; k < 8; k++)
            e[4 + k] = (uint8_t)(v[k >> 2] >> (24 - 8 * (k & 3)));
        rt_log("[course] 01-01 is %s", path);
    }
}

/* The files that tell the title screen, the cake movie and the world map
 * apart, for intro_skip in hle_input.c; and the font with the buttons. */
static void watch_opening(const uint8_t *fst, uint32_t size)
{
    uint32_t n = be32(fst + 8);
    for (uint32_t i = 1; i < n && n * 12 < size; i++) {
        const uint8_t *e = fst + i * 12;
        uint32_t off = n * 12 + (be32(e) & 0xFFFFFF);
        if (e[0] || off >= size)
            continue;
        const char *name = (const char *)fst + off;
        int part = !strcmp(name, "openingTitle.arc") ? OPENING_TITLE
                 : !strcmp(name, "Cake.arc") ? OPENING_MOVIE
                 : !strcmp(name, "mj2d00_PictureFont_32_RGBA8.brfnt") && be32(e + 8) == PICTURE_FONT_SIZE ? ISO_PICTURE_FONT
                 : !strncmp(name, "CS_W", 4) && strlen(name) == 9 ? OPENING_MAP : -1;
        if (part >= 0)
            iso_watch((uint64_t)be32(e + 4) << 2, be32(e + 8), part);
    }
}

/* What the apploader does besides loading the DOL: copy the FST and bi2.bin to
 * the top of MEM1 and publish them in low memory. Returns the new MEM1 top. */
int load_fst_from_iso(void)
{
    uint8_t hdr[0x440];
    iso_read(0, hdr, sizeof hdr);
    uint64_t fst_off = (uint64_t)be32(hdr + 0x424) << 2;
    uint32_t fst_size = be32(hdr + 0x428) << 2;
    uint32_t fst_max = be32(hdr + 0x42C) << 2;
    if (fst_max < fst_size)
        fst_max = fst_size;

    uint32_t top = 0x8179D500u;                       /* MEM1 arena hi left by the system menu */
    uint32_t fst_addr = (top - fst_max) & ~31u;
    uint32_t bi2_addr = (fst_addr - 0x2000) & ~31u;

    uint8_t *buf = malloc(fst_size > 0x2000 ? fst_size : 0x2000);
    if (!buf)
        return -1;
    iso_read(fst_off, buf, fst_size);
    replace_course(buf, fst_size);
    watch_opening(buf, fst_size);
    guest_write(fst_addr, buf, fst_size);
    iso_read(0x440, buf, 0x2000);
    guest_write(bi2_addr, buf, 0x2000);
    free(buf);

    st32(0x80000034, bi2_addr);                       /* arena hi */
    st32(0x80000038, fst_addr);                       /* FST location */
    st32(0x8000003C, fst_max);                        /* FST max length */
    st32(0x800000F4, bi2_addr);                       /* bi2 */
    st32(0x80003110, bi2_addr);                       /* MEM1 arena hi */
    rt_log("FST at %08lX (%lu bytes)", (unsigned long)fst_addr, (unsigned long)fst_size);
    return 0;
}

int load_rel_image(const char *path)
{
    uint8_t h[8];
    FILE *f = fopen(path, "rb");
    if (!f || fread(h, 1, 8, f) != 8) {
        rt_log("cannot read %s", path);
        if (f)
            fclose(f);
        return -1;
    }
    uint32_t base = be32(h), len = be32(h + 4);
    if (base != REL_DATA_BASE || len > RT_LOCKED_CACHE - REL_DATA_BASE) {
        rt_log("%s is of another version: copy the one built together with this program", path);
        fclose(f);
        return -1;
    }
    static uint8_t buf[0x8000];
    for (uint32_t done = 0; done < len;) {
        uint32_t n = len - done < sizeof buf ? len - done : (uint32_t)sizeof buf;
        if (fread(buf, 1, n, f) != n) {
            rt_log("%s: truncated", path);
            fclose(f);
            return -1;
        }
        guest_write(base + done, buf, n);
        done += n;
    }
    fclose(f);
    return 0;
}
