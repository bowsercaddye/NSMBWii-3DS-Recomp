/* How far along its course the player is, for the line on the lower screen.
 *
 * A course is made of zones, joined by pipes and doors, some of them only
 * rooms to the side. Its own data say which are on the way: from the entrance
 * it starts at, the pipes and doors are followed to the zone with the goal pole,
 * or with the boss. The shortest way there is the course; each zone on it
 * counts for the distance between where one comes in and where one goes out. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "runtime.h"
#include "guest_ram.h"
#include "hud_scene.h"
#include "hud_track.h"

#define FILES     0x80429E98u             /* dCd_c: the course's four files, all loaded */
#define FILE_SIZE 0x3B0u
enum { B_START = 1, B_BG = 5, B_ENTRANCE, B_SPRITE, B_ZONE = 9 };

#define SPRITE_GOAL 113u                  /* the pole */
#define SPRITE_FLAG 188u                  /* half way */
#define WAY_OUT_ONLY 0x80u                /* an entrance one cannot go into */

typedef struct { int x, y; } Point;
typedef struct { int file, x, y, w, h, goal, boss, flag; Point at, mid; } Zone;
typedef struct { int file, id, to_file, to, closed, zone; Point at; } Entrance;
typedef struct { int zone; Point in, out; float from, size; } Leg;     /* in parts of the whole */

#define ZONES 40
#define ENTRANCES 128
#define LEGS 12
static Zone s_zone[ZONES];
static Leg s_leg[LEGS];
static int s_zones, s_legs, s_mid, s_at, s_side, s_side_from, s_start = -1;

static uint32_t block(int file, uint32_t i, uint32_t *n)
{
    uint32_t q = ld32(FILES) + FILE_SIZE * (uint32_t)file;
    if (n)
        *n = ld32(q + 120 + 4 * i);
    return ld32(q + 8 + 4 * i);
}

static int inside(const Zone *z, Point p) { return p.x >= z->x && p.x <= z->x + z->w && p.y >= z->y && p.y <= z->y + z->h; }

static float apart(Point a, Point b)
{
    float x = (float)(a.x - b.x), y = (float)(a.y - b.y);
    return sqrtf(x * x + y * y);
}

/* how much of the way from one point to another, 0 - 1 */
static float along(Point a, Point b, Point p)
{
    float x = (float)(b.x - a.x), y = (float)(b.y - a.y), d = x * x + y * y;
    float t = d > 0 ? ((float)(p.x - a.x) * x + (float)(p.y - a.y) * y) / d : 0;
    return t < 0 ? 0 : t > 1 ? 1 : t;
}

static void read_zones(void)
{
    s_zones = 0;
    for (int f = 0; f < 4; f++) {
        uint32_t n, at = block(f, B_ZONE, &n), first = (uint32_t)s_zones, ns, sp;
        if (!at || n > ZONES)
            continue;
        for (uint32_t i = 0; i < n && s_zones < ZONES; i++, at += 24)
            s_zone[s_zones++] = (Zone){f, (int)ld16(at), (int)ld16(at + 2), (int)ld16(at + 4), (int)ld16(at + 6), 0, 0, 0, {0, 0}, {0, 0}};
        sp = block(f, B_SPRITE, &ns);
        for (uint32_t i = 0; sp && i < ns && i < 4096; i++, sp += 16) {
            uint32_t t = ld16(sp);
            /* the bosses of the towers, castles and airships */
            int boss = t == 363 || t == 407 || t == 409;
            if (t != SPRITE_GOAL && t != SPRITE_FLAG && !boss)
                continue;
            Point p = {(int)ld16(sp + 2), (int)ld16(sp + 4)};
            for (int k = (int)first; k < s_zones; k++) {
                Zone *z = &s_zone[k];
                if (!inside(z, p))
                    continue;
                if (boss)
                    z->boss = 1;
                else if (t == SPRITE_FLAG)
                    z->flag = 1, z->mid = p;
                else if (!(ld16(sp + 8) & 0x10))
                    z->goal = 1, z->at = p;
                else if (!z->goal)
                    z->goal = 2, z->at = p;      /* the secret way out */
            }
        }
    }
}

static int read_entrances(Entrance *e)
{
    int count = 0;
    for (int f = 0; f < 4; f++) {
        uint32_t n, at = block(f, B_ENTRANCE, &n);
        for (uint32_t i = 0; at && i < n && n < 256 && count < ENTRANCES; i++, at += 20) {
            Entrance *q = &e[count];
            *q = (Entrance){f, ld8(at + 8), ld8(at + 9) ? ld8(at + 9) - 1 : f, ld8(at + 10), (ld16(at + 16) & WAY_OUT_ONLY) != 0, -1,
                            {(int)ld16(at), (int)ld16(at + 2)}};
            if (!ld8(at + 9) && !ld8(at + 10))
                q->closed = 1;
            int best = 1 << 30;               /* they may stand just outside of it */
            for (int k = 0; k < s_zones; k++) {
                const Zone *z = &s_zone[k];
                if (z->file != f)
                    continue;
                int dx = z->x > q->at.x ? z->x - q->at.x : q->at.x > z->x + z->w ? q->at.x - z->x - z->w : 0;
                int dy = z->y > q->at.y ? z->y - q->at.y : q->at.y > z->y + z->h ? q->at.y - z->y - z->h : 0;
                if (dx + dy < best)
                    best = dx + dy, q->zone = k;
            }
            count += q->zone >= 0;
        }
    }
    return count;
}

/* `boss`: a course that ends with one; else with the pole */
void track_make(int boss)
{
    static Entrance e[ENTRANCES];
    int from[ZONES], by[ZONES], queue[ZONES], head = 0, tail = 0, start = -1, end = -1;
    float far[ZONES], longest = 0, all = 0;
    s_legs = 0;
    s_mid = s_side = s_start = -1;
    s_at = 0;
    if (!ld32(FILES))
        return;
    read_zones();
    int n = read_entrances(e);
    uint32_t options = block(0, B_START, NULL);
    for (int i = 0; options && i < n && start < 0; i++)
        if (e[i].file == 0 && e[i].id == (int)ld8(options + 16))
            start = i;
    if (start < 0)
        return;
    s_start = e[start].zone;
    memset(from, -1, sizeof from);
    queue[tail++] = e[start].zone;
    from[e[start].zone] = start;
    by[e[start].zone] = -1;
    far[e[start].zone] = 0;
    while (head < tail) {
        int z = queue[head++];
        if (boss ? s_zone[z].boss : s_zone[z].goal == 1) {
            end = z;
            break;
        }
        for (int i = 0; i < n; i++) {
            if (e[i].zone != z || e[i].closed)
                continue;
            for (int k = 0; k < n; k++)
                if (e[k].file == e[i].to_file && e[k].id == e[i].to) {
                    if (from[e[k].zone] < 0) {
                        from[e[k].zone] = k;
                        by[e[k].zone] = i;
                        far[e[k].zone] = far[z] + apart(e[from[z]].at, e[i].at);
                        queue[tail++] = e[k].zone;
                    }
                    break;
                }
        }
    }
    if (end < 0 && boss)                  /* the last castle's is not where it looks */
        for (int i = 0; i < tail; i++) {
            const Zone *z = &s_zone[queue[i]];
            float d = far[queue[i]] + (float)(z->w > z->h ? z->w : z->h);
            if (d > longest && d > 3000)
                longest = d, end = queue[i];
        }
    if (end < 0)
        return;
    for (int z = end; ; z = e[by[z]].zone) {
        if (s_legs == LEGS) {
            s_legs = 0;
            return;
        }
        memmove(s_leg + 1, s_leg, sizeof *s_leg * (size_t)s_legs++);
        Leg *l = &s_leg[0];
        const Zone *q = &s_zone[z];
        l->zone = z;
        l->in = e[from[z]].at;
        if (z != end)
            l->out = e[by[s_leg[1].zone]].at;
        else if (q->goal == 1 && !boss)
            l->out = q->at;
        else if (q->boss)
            l->out = l->in;                /* he is there */
        else
            l->out = q->w > q->h ? (Point){q->x + q->w, l->in.y} : (Point){l->in.x, q->y};
        all += l->size = apart(l->in, l->out);
        if (by[z] < 0)
            break;
    }
    if (all <= 0) {
        s_legs = 0;
        return;
    }
    float sum = 0;
    char t[LEGS * 16] = "";
    for (int i = 0; i < s_legs; i++) {
        Leg *l = &s_leg[i];
        const Zone *z = &s_zone[l->zone];
        l->from = sum;
        l->size /= all;
        sum += l->size;
        if (z->flag)
            s_mid = (int)(1000 * (l->from + l->size * along(l->in, l->out, z->mid)));
        snprintf(t + strlen(t), sizeof t - strlen(t), " %d/%d:%d", z->file + 1, l->zone, (int)(1000 * sum));
    }
    rt_log("[track]%s, flag %d", t, s_mid);
}

int track_mid(void) { return s_mid; }

static int zone_at(int file, Point p)
{
    int z = 0;
    while (z < s_zones && !(s_zone[z].file == file && inside(&s_zone[z], p)))
        z++;
    return z < s_zones ? z : -1;
}

/* what is behind a zone, by the number of the picture of its background */
static int scenery(int z)
{
    int file = s_zone[z].file;
    uint32_t n, first = 0, bg = 0;
    while (s_zone[first].file != file)
        first++;
    uint32_t id = ld8(block(file, B_ZONE, NULL) + 24 * ((uint32_t)z - first) + 19), at = block(file, B_BG, &n);
    for (; at && n && n < 256; n--, at += 24)
        if (ld16(at) == id) {
            bg = ld16(at + 12);           /* the middle one of three heights */
            break;
        }
    return scene_of(bg);
}

int track_ready(void) { return ld32(FILES) && block(0, B_ZONE, NULL) && block(0, B_START, NULL) && block(0, B_ENTRANCE, NULL); }

int track_start_scene(void) { return s_start >= 0 ? scenery(s_start) : -1; }

/* The player's place, in thousandths; -1 in a course without an end. Of the
 * rooms to the side only one with a way out leads on. */
int track_at(int file, float x, float y, int *scene)
{
    Point p = {(int)x, (int)-y};
    int z = zone_at(file, p);
    if (z < 0)                            /* in a pit, or above */
        return s_legs ? s_at : -1;
    int now = scenery(z);
    if (now >= 0)                         /* a boss's room is still the tower */
        *scene = now;
    if (!s_legs)
        return -1;
    int side = 1;
    for (int i = 0; i < s_legs; i++)
        if (s_leg[i].zone == z) {
            const Leg *l = &s_leg[i];
            s_at = (int)(1000 * (l->from + (l->size > 0 ? l->size * along(l->in, l->out, p) : 0)) + 0.5f);
            side = 0;
        }
    if (side && s_zone[z].goal) {
        if (s_side != z)
            s_side_from = s_at;
        Point in = {s_zone[z].x, s_zone[z].at.y};
        s_at = s_side_from + (int)((float)(1000 - s_side_from) * along(in, s_zone[z].at, p));
    }
    s_side = side ? z : -1;
    return s_at;
}
