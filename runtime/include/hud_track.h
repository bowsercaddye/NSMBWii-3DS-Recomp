/* The player's way through a course, for the lower screen. The game's thread. */
#pragma once

/* a course has been loaded */
int track_ready(void);
/* find the way to its pole, or its boss */
void track_make(int boss);
/* the scenery where it starts, -1: not known */
int track_start_scene(void);
/* how far the player is, in thousandths, -1: there is no saying; and the scenery there, if known */
int track_at(int file, float x, float y, int *scene);
/* the flag half way, or -1 */
int track_mid(void);
