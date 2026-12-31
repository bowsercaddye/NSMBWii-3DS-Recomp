# 3DS performance report

How fast the 3DS build runs, where the time goes, what was done about it, what was tried
and does not work, and what is left. State of **2026-12-31**. The day-by-day notes this
replaces are in the git history of this file.

**Contents**
1. [Where it stands](#1-where-it-stands)
2. [How far to trust the numbers](#2-how-far-to-trust-the-numbers)
3. [Where the time goes](#3-where-the-time-goes)
4. [What made it faster](#4-what-made-it-faster)
5. [Closed ideas: do not try again](#5-closed-ideas-do-not-try-again)
6. [Rendering bugs worth remembering](#6-rendering-bugs-worth-remembering)
7. [Known problems](#7-known-problems)
8. [What is next](#8-what-is-next)
9. [How to measure](#9-how-to-measure)

---

## 1. Where it stands

**Old 3DS**, title screen, frames per second:

| Version | Azahar, 100% clock | Real console |
|---|---|---|
| first one that started | 2.7 | 0.6 - 0.7 |
| model cache and the rest of the graphics work (`251d74c`) | 11.3 | 3.5 |
| lighter generated code (`79423ad`) | about 18 | **5 - 7** |
| registers in C variables, game and graphics side by side (`7244936`) | 24 - 29 | **about 10** |
| this one: the same without the black flashes and the trembling | about 25 | not measured |

The console figure for `7244936` is the middle of 62 five-second windows in its log, almost
all between 8.4 and 11. The version before that ran the opening at 5 - 7, the world 1 map at
4 - 5 and course 1-1 at about 6, with moments at 10 - 12.

Other scenes of this version on an Old 3DS, Azahar at 100%:

| Scene | fps |
|---|---|
| opening | about 25 |
| world 1 map | about 22 |
| course 1-1 | 34 - 41 |
| course 1-1 with 15 more Goombas on screen (before the last change) | 34 - 37 |

**New 3DS**, Azahar at 300% clock, with sound: the game at 95 - 98% of its speed and about
50 pictures a second on the title screen, on the map and in course 1-1, less while a scene
loads. It has not been measured on a console.

## 2. How far to trust the numbers

Azahar counts instructions, not cache misses. The Old 3DS has 16 KiB of data cache,
16 KiB of instruction cache and nothing behind them, so on a console every miss waits for
main memory and the game runs about **three times slower** than Azahar says: on the title
screen 11.5 against 3.5 for one version, 18 against 5 - 7 for the next.

- Azahar is good for comparing two versions, and for finding which thread is waiting.
- Only the console says how fast the game is.
- Whatever makes code or data *smaller* should help the console more than Azahar shows.
- Azahar goes on after an access to an address where nothing is mapped, and a console stops
  there. It writes `unmapped` in its own log (`user/log/azahar_log.txt`): there must be none
  before a version goes to a console. One that had some closed at once on a real Old 3DS.
- Azahar lets a title start any number of threads on core 1. An Old 3DS allows **one**, and the
  graphics thread is it. For some versions the pictures of the lower screen had a second one:
  right in Azahar, only the old text on a console. A console's log must have the line
  `lower screen: pictures`.

## 3. Where the time goes

Two threads matter: the game on core 0, and graphics (reading the GX commands, decoding
vertices, talking to the GPU) on core 1, or core 2 of a New 3DS. A frame takes as long as
the slower one, plus the times they wait for each other.

Opening, Old 3DS, one picture in Azahar:

| | before | now |
|---|---|---|
| a step of the game | 7 ms | 7 ms |
| the game prepares the picture | 15 | 12 |
| the game waits for graphics | 31 | 21 |
| together | **53** | **40** |

Before, the game sat still until its picture was drawn; now it goes on with the next one,
at most one ahead. **Graphics is still the limit there in Azahar.** On a console the game's
code suffers more from the small caches than graphics does, so the two should be closer.

Azahar shows the GPU as nearly idle, but it does not count the GPU's time. On a real Old 3DS
drawing takes about 28 ms a picture, and fewer pixels do not make it shorter: see
[31 December](#31-december-2026). The game's own time is
spread over thousands of small functions with no hot spot.

## 4. What made it faster

### Graphics, on the Old 3DS title screen (Azahar, 100%)

| Step | fps after it |
|---|---|
| start | 2.7 |
| the guest's clock follows the frames drawn, so the game does not spend its time catching up | 4.5 |
| vertices go straight from the guest's arrays to the GPU's format | 5.8 |
| textures are read again only when something wrote near them; light grids are kept | 8.7 |
| compact model vertices (48 → 32 bytes), large textures checked by the page | 11.5 |

Between the last two, the **model cache**: a display list that comes round again becomes a
buffer the GPU reads by itself. It took the opening scene from 7.0 to 9.9.

Before those, still in place: draws batched by state (about 12,200 primitives in the
heaviest scene), all vertex transforms and most lighting on the GPU, the graphics thread on
its own core.

### Generated code (`79423ad`)

| Change | Effect |
|---|---|
| condition register bits and the carry are followed through the whole program (`crflow.py`) and only computed where something reads them | program code 26.6 → 22.5 MB, together with the lines below |
| writes to the graphics FIFO go straight into its buffer | |
| calls to native replacements are direct | |
| the compiler's register save/restore helpers are ARM assembly | |
| quantized loads take a fast path for plain floats | |
| reverb, chorus and delay are not computed while the sound is off | a sixth of the game's time on the title screen |
| skipping frames stops when a skipped frame costs over 60% of a drawn one | steadier picture |

Together: title screen 11.3 → about 18 in Azahar.

**How it was checked.** Every function of the game that can be run by itself (38,933; 74
cannot, such as those with a `setjmp`) was run in the old and the new translation, from the
same random registers and memory, comparing registers, memory and every access in order. No
real difference. Three functions were reported and explained: fragments that expect a
register set by the function before them.

### This version

| Change | Effect |
|---|---|
| guest registers live in C variables, and only those somebody reads are written back (`regflow.py`) | less memory traffic in every function |
| the game does not wait for its picture to be drawn (`early_done` in `hw.c`), until now only on a New 3DS | opening 18 → 21 - 25, title 19 → 24 - 29 |
| but the next picture waits for the last one to be over (`gx_sync` in `hle_main.c`): both use the same matrices, and without it objects trembled when the camera moved and the map flashed black | world 1 map 24 → 22 |
| every picture is drawn, none is left out when late (`frameskip_auto` brings that back) | the game a fifth slower, but no fewer pictures than steps |
| a picture that is left out is not prepared either, down to the models' matrices (`frame_skip.c`, `hle_lazy.c`) | crowded courses |
| matrix functions in C (`hle_math.c`) | |
| with the sound off, the sound library runs once per frame, in one step as long as the time that has passed | a fifth of its cost, and sounds end on time |
| a scene opens once it is loaded | the slow first seconds are behind the black screen |

**Sound on an Old 3DS** (`enable_audio`). Mixing on the processor took too long, and followed
the game's slowed clock: the output ran dry 34 - 105 times in every 640 blocks. Now the sound
chip decodes, resamples and mixes (`voices.c`), and the processor passes on pitch and volume
every 30 ms. Samples stay in the Wii's 4-bit ADPCM; only loops that do not start on a frame of
14 samples are decoded, once. Up to 640 KiB of sounds are kept. Measured in Azahar, game steps
a second on the world 1 map:

| Clock | no sound | mixed by the processor | sound chip |
|---|---|---|---|
| 100% | 21.6 | 22.0 | 21.0 - 22.9 |
| 40% (closer to a console) | 8.7 | not measured | 8.8 |

In a run through the map into a course every sound found a channel. The music ran dry only
during the first loading, 8 times in some runs. Compared with the mixer on Windows, 2 s
windows of the two recordings correlate at 0.94 (median, spectrum over time).

The first version of this ran on a real Old 3DS on 23 December: 4 - 7 fps against 10 without
sound, then a crash. What was done about it first:

- All 96 voices of the library, silent or not, were looked up in a list of 96 large records.
  They are now found with one read (`s_at` in `voices.c`).
- The sound library runs every 30 ms instead of 15: against the software mixer both recordings
  correlate the same (0.90).
- The crash: at the end of a song the game moves the end of the voice, which could then be
  behind what had already been handed over. The copy went on until there was no memory. It now
  stops at each block the game loads, and a song whose end has been passed is over.

| Azahar, 100%, same run, median | before | after |
|---|---|---|
| a turn, voices only | 0.35 ms | 0.12 ms |
| all of the sound, `[sound]` in the log | 9% | 4% |

The frame rate in Azahar stays the same: there the game waits for the graphics anyway.

On the console this did not help: 6 - 6.5 fps, no crash, and in a course 25 turns a second of
**15 - 25 ms each** (1.4 in Azahar), half of the time; 4 - 6 ms of them for the voices (0.12 in
Azahar). In the menus, where the graphics thread has little to do, a turn took 0.9 ms. So the
time most likely goes into waiting for the system's services: they run on core 1, 80% of which
belongs to the graphics thread, and in Azahar they answer at once. In a course the sound asked
for something 43 times a second, with the game waiting each time. Now:

- `DSP_FlushDataCache` (36 a second) is a request to a service; the kernel does the same
  directly (`to_memory` in `voices.c`).
- `fread` made three requests of each block of music; it is one (`iso_read_raw`).
- That one is waited for by a thread of its own while the game goes on (`bg_read` in
  `hle_ios.c`; a file `no_bg_read` turns that off).

The same log shows the game waiting 30 - 50 ms a picture for the graphics thread, which is
busy for only 82 - 90 ms of 160. Part of that is the wait for the GPU before the next picture
(about 20 ms): the game now goes on as soon as the last one is handed over (`gx_presented` in
`hw.c`). Tested in Azahar with that wait put in by hand: no flashes, no trembling.

**None of this has been measured on a console yet.**

**Guest memory at a fixed distance.** The Wii's second memory bank starts at `0x90000000`,
far from the first, so each access looked its page up in a table: a load and three
instructions, in 468,000 places. The bank now starts at `0x81800000`, right behind the first
(`config/patches.txt` changes the constants of the game that name it), and on the 3DS a host
address is the guest's plus a constant: one instruction.

| Old 3DS | before | after |
|---|---|---|
| size of the `.cia` | 12.45 MB | 9.68 MB |
| memory left to the game | | 2.8 MB more |
| world 1 map, a step of the game (Azahar, 100%) | 4.5 - 4.9 ms | 3.4 - 3.8 ms |
| the same, preparing a picture | 15 - 16 ms | 13 - 14 ms |

The frame rate of the map in Azahar stays at 22 - 23: the graphics thread is the limit there.
The console has 16 KiB of instruction cache, so smaller code should give it more; not measured.
`rel_image.bin` changed with this: the program and that file only work together.

**Speed of the game against pictures.** The menu on the lower screen lets an Old 3DS make up to
5 steps for one picture. In Azahar at 100%, with 3 steps, the map and courses ran at full speed
(60 steps a second) with 12 - 26 pictures a second; with one step they run at the speed of the
pictures, about 20 steps a second. It starts with one step: what a console gains is not measured.

The sound library's step has to be as long as the real time. Counted as 3 ms, every sound
lasted several times too long, and the game seemed frozen after "Select Players", where it
waits for one to end.

## 5. Closed ideas: do not try again

| Idea | Why not |
|---|---|
| dropping the second half of single-precision results (`ps1`) | the real CPU writes both halves; dropping it is a bug, not a saving |
| storing the two halves side by side | byte-identical code |
| `-O3`, `-fno-trapping-math`, `-fno-math-errno`, `-fno-signed-zeros`, `-fipa-pta`, a branch hint on `rt_poll` | identical code |
| `-funroll-loops` | more instructions |
| removing the profiling timestamps | 5 times *slower* in Azahar, which switches threads there |
| doing the last CPU vertex transforms on the GPU | taking 4,646 primitives a frame to zero gave 1.0 → 1.1 fps |
| a 4 MB model cache on the Old 3DS | coloured noise over the scene from the world map on, cause unknown; 3.5 MB is clean in every scene tried |
| 96 MB of memory on the Old 3DS | the HOME Menu crashes and takes the console with it; no emulator shows it |

Two ideas have left this list. Keeping registers in C variables gains nothing one function
at a time, but does over the whole program. Letting the game run ahead of graphics gained
nothing while graphics took twice as long as the game, and does now that they are close.

`-Os` for the generated code used to be in this list, on the evidence of small kernels. On
the whole program it is what the build uses: the Old 3DS needs the memory.

## 6. Rendering bugs worth remembering

| What it looked like | What it was |
|---|---|
| the grass of the world 1 map missing, white and black ground, not every time | display lists across a 64 KiB page were copied first; with no memory for the copy (31 and 65 KB) they were dropped without a word. Now they are read a page at a time, with no copy |
| most of the same ground missing, always | primitives of several hundred vertices dropped for the same reason. Now drawn in parts |
| black models | a fourth texture carrying the main light was left out |
| black ribbons and cake | `previous - a * c` lost `previous` |
| the course's blocks and ground white for a while | no memory for the textures of a new scene while the old ones were still there |
| white fireballs | a shade between a colour and pure white needs two constants, a combiner stage has one: the white took the place of the orange. Now the white needs none |
| Mario's and Luigi's hair through their caps | the game hides a part of a model by culling both sides of its faces; that was read as culling none |
| the cliffs and the pipes of the map of world 6 plain white | a fourth texture says how much white comes over the model. The PICA has three, and the missing one was read as "all of it". Now the earlier result stays |
| the clouds of 7-1 without shades, and no blue sky between them | three things left out for want of a second constant in the first PICA stage: the `- 0.5` of `(alpha - 0.5) * 2`, one of three fixed colours, the added half of `x * a + b`. Fixed colours are now added up beforehand, the rest has an op of its own |

**A freeze**, not a drawing bug: with the game playing by itself, 6 runs of 6 stopped at the
same menu, looking for a group in an empty layout. Blocks that nobody writes to are given no
pages (`ram_NoTouch` in `guest_ram.c`), but the mark for that held for every thread: the file
loader ran in between, and what it read into its block was lost. The mark now belongs to one
guest thread.

Three of these are an allocation that failed on a full Old 3DS. The heap has over 1 MB
free then, but in small pieces.

## 7. A console's log, and water

An Old 3DS, sound on, before the work below: the opening ran at 8.6 - 10.4 fps, the map of
world 1 at 5.2, course 4-1 at about 1 fps for its first 25 s and then at 4 fps, the game at
40% of its speed. In 4-1 the graphics thread needed 160 - 170 ms for a picture. Then it crashed.

| What | Cause | Now |
|---|---|---|
| the crash | a sound given a new start before its new end: the length wrapped around | such a sound waits a turn (`voices.c`) |
| 1 fps after 4-1 opens | the game unpacks its 1024x1024 sheet of blocks without telling anyone; the renderer converted it again in every picture for a while | the unpacking announces what it wrote (`hle_os.c`) |
| light and indirect grids built anew in every picture | they depended on the camera, and were compared by what was left on the stack | kept, and moved by the vertex shader (`gfx_c3d.c`) |
| **the water's surface**, drawn | 1100 strips, 8800 across, each its own primitive, for a screen 500 wide | only those on the screen (`water.c`) |
| **the water's waves**, worked out in every step | 1100 strips times 20 possible splashes | the same numbers, bit by bit, from a loop in C |

Course 4-1 standing still, in Azahar at 100% clock, sound on:

| | before | grids and textures | water drawn | and its waves |
|---|---|---|---|---|
| graphics thread, ms a picture | 54.8 | 26.3 | 19.2 | 19.3 |
| the game's part of a picture, ms | - | 30.4 | 9.5 | 9.6 |
| one step, ms | - | 6.8 | 7.0 | 4.0 |
| fps | 14.2 | 24 | 48 | 49 |

Lava, poison and the pools of other courses are the same object. The water's pixels were
compared in 4-1 on the PC and are equal; the heights were compared with the original code in
2000 steps of five courses, with none different.

An Old 3DS with that version, sound on, played by hand: 1-1 8.1 - 8.7 fps, 4-1 6.1 - 8.8,
8-1 3.4 - 6.2, 8-castle 3.8 - 6.7, the map of world 8 4.4. No crash. A step costs a console
3.6 - 4 times what it does in Azahar.

**Lava** still had the original loop for its waves. With them in C too, a step of 8-3 goes
from 13.4 to 5.7 ms in Azahar, and 8's last castle has 5.7 as well. Thousands of calls gave the
same numbers as the original. Not yet run on a console.

The pictures on the lower screen are drawn by the graphics thread, and only the parts that
changed: standing in 8-3 a step still takes 5.7 ms. Reading them from the disc takes 0.25 s at
the start.

The game's own functions can be profiled again: compile the generated code with
`-finstrument-functions`, headers left out, and sample a call stack kept by the two hooks.
The walk along the guest's stack (`stack_prof`) no longer sees much, because most functions
do not write their frames any more.

## 8. Known problems

- The left half of the world 4 map is darker on the 3DS (seen in Azahar); the PC build is right.
- A 128x128 texture can fail to load while a course starts; it is loaded a moment later.
- The coloured noise with a model cache of 4 MB (see §5) is avoided, not understood.
- On a New 3DS one 1024x1024 texture finds no memory while course 1-1 loads; no picture showed
  anything missing.
- Sound costs an Old 3DS part of its frame rate (see §4); the last measurement on a console is
  from before it was made cheaper.
- Emboss texture coordinates are still done by the CPU. No scene that uses them was found.

## 9. What is next

1. **Measure this version on a real Old 3DS** and keep its `log.txt`.
2. **The graphics thread** is the limit everywhere now: about 0.1 ms for each draw handed to
   the GPU in Azahar. Course 4-1 has 78 of them, 8-1 has 270 (37 ms), the maps of worlds 4 and
   8 up to 460 (64 - 84 ms). Changes of state (850 a picture on the map of world 8) are the
   first suspect.
3. **Memory order of the code** (`config/func_order.ld`): Azahar cannot show the gain, it
   needs the console.

60 fps is not a realistic goal for either console, and the Old 3DS will stay far from full
speed.

## Since then: 24 December 2026

On a real Old 3DS with sound, before the changes below: title 24 fps, 1-1 7 - 10, 4-1 6 - 9,
8-1 3.4 - 6, 8-castle 3.8 - 6.7, world 1 map 6.1 - 6.5, world 8 map 4.4. The changes have only
been measured in Azahar:

- The GPU draws one picture while the CPU prepares the next one.
- State is followed register by register: only what a batch uses and what has changed is set
  again, and a change of color no longer ends a batch. World 8 map: 58 to 40 ms of graphics
  a picture; world 4 map: 53 to 37.
- Grey textures are kept in grey formats, and effects of few vertices are moved on the CPU so
  that they share a draw.
- Textures are made smaller by their number of texels, not by their longest side: the sheets
  of letters (64x1024) went down to 16x256 and the game's text could not be read.
- In Azahar on an Old 3DS, an unaligned load that crosses a 4 KiB page reads its second half
  from the wrong place. Display lists are read with `gx_be16()` and `gx_be32()` for that.

## 25 December 2026

The version of the evening before, on a real Old 3DS with sound, at most three steps of the
game a picture. Medians of the log's five-second windows, in milliseconds for the game's core
(a step of the game, and what it does for a picture) and for the graphics thread:

| Course | fps | Step | Picture | Graphics |
|---|---|---|---|---|
| 1-2 | 11.3 | 15.9 | 34.5 | 53 |
| 1-3 | 9.9 | 21.4 | 37.6 | 62 |
| 5-1 | 8.6 | 19.2 | 43 | 75 |

Both cores are busy: neither the game nor graphics alone is the limit any more. Since then,
measured only in Azahar:

- **Parameters and results in real registers, the guest's state in r9** (see "Calls" in
  [DEVELOPMENT.md](DEVELOPMENT.md)). The recompiled code went from 8,757,090 to 8,158,894
  bytes. In Azahar 3 - 10% off the game's core; less code should count for more on a console.
- **What is at a point of the course** (`tiles.c`) and `strcmp` in C. In a profile of a course on
  the PC the first took, with what it calls, about 10% of the game's time.
- **GX and the matrix library without checks**: every access of the console's system library
  asked whether the address was a hardware register, by a call. In GX only the functions that
  load one of the four pointers to registers need it. In Azahar, at 100%, what the game's core
  does for a picture went from 12.6 to 10.7 ms on the map of world 1, and from 8.3 to 7.2 in 1-1.

### What a course draws, once

After those, a profile of 1-2 had 60% of the game's core in the picture, and a third of that in
the ground. The ideas are from
[SonWauWau's port to the New 3DS](https://github.com/SonWauWau/nsmbw-new-3ds) where it says so:

- **The ground in one piece** (`tile_DrawLayer` in `tiles.c`). The game gives each of 300 - 500 tiles
  a primitive of its own; now a layer is one.
- **Coins kept** (`coins.c`, SonWauWau's idea). Two coins were drawn as models for every picture,
  with six animated blocks after them, each a copy out of the screen buffer. The renderer keeps
  one picture for each of 32 angles, and a block is drawn when it changes. Copies in a picture
  of 1-1: from 9 - 11 to 2 - 3.
- **Copies nobody looks at** are made once in eight times, and one of an empty screen not twice.
  This is what became of SonWauWau's "no blur".
- **Light maps** are drawn when something they are made from has changed: 20 copies less in every
  third picture.
- **Collisions** (`collide.c`, SonWauWau's idea): pairs that are nowhere near each other are left
  out before the game's own check, which decides about the rest. The first version had the test
  for the kinds of things the wrong way round, so nothing touched anything; see below.
- Three functions of GX that put state away and back, in C.

Start of 1-2 with sound, Azahar with the processor at 35%, before and after, in milliseconds:

| | fps | Step | Picture | Graphics | of it copies |
|---|---|---|---|---|---|
| before | 17.2 | 10.2 | 26.2 | 54.2 | 5.5 |
| after | 28.7 | 10.0 | 19.4 | 29.1 | 1.7 |

The map of world 1, which has no ground, coins or blocks: 12.3 to 13.1 fps. None of it
has been measured on a console yet.

A block written to the graphics FIFO must not go through `fifo_put()` as a whole: that is byte by
byte. The ground in one piece was slower than the game's own way until `gx_fifo_write_block()`
wrote what fits and went on.

What was looked at in SonWauWau's port and brings nothing here: other compiler flags
(`-fno-tree-pre`, `-fno-gcse`, no unwind tables: less than 0.1% of the code); shorter shaders; five screen buffers
(the renderer never waits for the display).

### Three mistakes, and loading

The first version with these changes went to a console, and the player could not move on the
map of world 5. The comparisons that should have shown it had never left the opening. With a save
file and `NSMBW_WARP` into 21 courses, the game's memory now is that of the version before all
this, except for leftovers on the stack and in memory nobody has set (`tools/compare_runs.py`). What was wrong:

- **Results lost** (`regflow.py`). A function that only hands on the result of the last one it
  calls is "through". If that one returns its result as a C value, nobody put it into the context
  for a caller known only at run time: 132 places. One answers "is the piranha still walking?".
- **The stack pointer not handed on** (`regflow.py`). A function that gets r1 as a parameter and
  ends with a jump to another one left the context's r1 as it was, and the two shared a stack
  frame: 106 functions, most of them making effects, which appeared in the wrong place.
- **Collisions** the wrong way round, as said above.

`abtest.py` had seen neither of the first two: it did not look at results that are handed on, and
leaves the stack out. It looks at the former now.

**Loading.** The map of world 5 took 69 s on the console and the title 27 s. A request to
the file system takes about 120 ms there, however small, and the map made some 260 of them. Short
reads now bring the next 128 KiB with them, kept in two buffers, and large files go directly
into guest memory in pieces of 512 KiB: 53 requests. With 100 ms added to each in Azahar the
map went from 35 s to 9.5.

### 1.1.0 on a console

A real Old 3DS with sound, at most three steps of the game a picture. Medians of the log's
five-second windows, times in milliseconds:

| Scene | Windows | fps | Speed of the game | Step | Picture | Graphics |
|---|---|---|---|---|---|---|
| 1-1 | 28 | 10.7 | 54% | 20.1 | 26.2 | 43.7 |
| castle of world 8 (8-24) | 129 | 8.6 | 31% | 30.9 | 41.0 | 60.1 |
| credits (1-42) | 41 | 4.7 | 17% | 74.2 | 50.0 | 89.3 |

In courses the game's own core is the limit now: several steps and what a picture needs take
longer than the graphics thread. On maps it is the graphics thread, with 90 ms and more. The map
of world 5 loaded in 5 - 10 s, 3.1 s of them reading (85 requests).

Open: the map of world 1 made 8 - 9.5 fps, then stayed at 2.3 - 2.6 for half a minute, with about
395 ms a picture on the graphics thread. In that time the log has 46 models a picture that are
"not kept" (0 before), so they are prepared again for every picture. Why the model cache
turns them away is not known yet.

## 27 December 2026

### A simulator that counts the memory

Azahar takes no time for memory, and that is what a real Old 3DS waits for most. So its
interpreter was given the caches and the address translation caches of the ARM11: 16 KB of code
and 16 KB of data on each core, 64 + 8 pages, 90 cycles for a miss in a cache and 50 for one in
the translation. It is still a little too fast: version 1.1.0 makes 13.4 pictures a second in 1-1
in it and 10.7 on the console, 11.6 and 8.6 in the castle of world 8. What it showed: about 40%
of the time of the game's core is waiting for *code*.

Everything below was measured with it, with sound and at most three steps of the game a picture.
What a console makes of it is [below](#120-on-a-console). The speed is that of the game, the pictures are those
in a second:

| Scene | before (1.1.0) | now |
|---|---|---|
| 1-1 | 66%, 13.4 pictures | 100%, 17.8 |
| 4-2 | 62%, 12.2 | 88%, 16.4 |
| castle of world 8 (8-24) | 57%, 11.6 | 94%, 14.8 |
| map of world 1 | 6.5 pictures | 82%, 10.9 |

With at most two steps, which is smoother: 94%, 20.9 pictures in 1-1; 89%, 20.0 in 4-2; 93%, 14.9 in
the castle; 66%, 11.1 on the map.

### 1.2.0 on a console

A real Old 3DS with sound, at most two steps of the game a picture. Averages of the log's
five-second windows:

| Scene | fps | lowest - highest | Speed of the game |
|---|---|---|---|
| 1-1 | 14.0 | 12 - 20 | 72% |
| 1-2 | 15.2 | 6 - 24 | 88% |
| castle of world 8 (8-24) | 10.6 | 7.6 - 19.5 | 49% |
| map of world 1, three visits | 8.7, 8.1, 6.2 | 1.7 at the lowest | 42%, 67%, 43% |
| credits (1-42) | 5.0 | | 24% |

Faster than 1.1.0 in courses, and well below the simulator, which said 20.9 pictures for 1-1 and
14.9 for the castle: its figures are good for comparing two builds, not for saying what a console
will do. In 1-1 the graphics thread is the limit again (the game's core waits 30.7 ms a picture for
it), in the castle and the credits it is the game's core.

### What was done

- **Flat pictures by repetition** (`lyt_replay.c`). The counters, the score and the map's frame are
  layouts: for the same bytes to the graphics processor the library went through every material
  again, 5 ms a picture in a course and 10 on the map. Now a sum is made over the panes, their
  materials and the library's registers; if it is that of the last time, so are the bytes. On the
  PC more than 11,000 repetitions were compared with what the game would have sent: no difference.
- **Skeletons in C** (`g3d_world.c`). A joint took some thirty calls. Its pose now stays in the
  host's registers until the end. 30,000 models a scene compared on the PC.
- **Matrices nobody asks for** (`hle_lazy.c`). A model that is not drawn owes its matrices, and so
  does a layout. This was there for some models only; the table for it was too small on maps.
- **The scenery behind a course** (`course_bg.c`): a wall of 2244 cells, looked at twice in every
  step by each of two actors. The cells in use are in a list now.
- **Water, lava and poison** (`water.c`): only the strips near the screen are moved.
- **Order of the code** (`tools/func_order.py`): functions that call each other are put into the
  same page, from the simulator's profiles. Misses in the translation of addresses, per 1000
  instructions: 7.0 to 5.7 on the game's core, 3.8 to 1.4 on the graphics thread's.
- **Reverb** that nobody hears when the sound chip plays the voices is not worked out any more;
  indirect calls look at both places of their table before the long way; the thread that looks for
  interrupts does so every 3 ms instead of every one while the game works.
- **The lower screen** fades in steps that can be seen: fewer copies of the whole screen.

Tried and dropped: Thumb code for the recompiled functions. It is 58% *larger*, since each of the
guest's registers is a 32-bit constant away.

What is left: on maps the graphics thread is the limit (the game's core waits some 25 ms a picture
for it); setting up the 3D materials takes 7% of the game's core in a course.

## 10. How to measure

`log.txt` gets these lines every few seconds:

| Line | Meaning |
|---|---|
| `[prof] N fps: ...` | frame rate and the share of each kind of work. The threads run at the same time, so shares overlap |
| `[prof] guest thread blocked on the GX thread` | over 25%: graphics is the limit. Under 5%: the game is |
| `[gx] N ms per VI frame on the GX thread` | how busy the graphics thread is |
| `[gfx]` | what the graphics thread's time goes into, per picture. Models and copies are timed in one picture of eight |
| `[sound]` | turns of the sound library, what each costs the game's core, and how much of it is `voices.c` |
| `[tl]` | draws, primitives, and what fell back to the CPU |
| `[models]` | models drawn from the cache, refused, rebuilt, checked again |
| `[disc]` | requests to the SD card in a scene, KiB, time, the longest one, and how many reads came from memory |
| `[mem]`, `[ram]` | free memory of each kind; guest memory in use |

- Compare the **same scene**: the opening alone goes from 10 to 50 fps.
- An Old 3DS is 100% clock with New 3DS mode off; a New one is 300% with it on.
- `python tools/summarize_log.py log.txt` prints the summary.
- For the generated code, see the [lifter tools](../tools/lifter/README.md).
- A frame rate says nothing about the picture: look at the map and at a course after
  every change to the renderer. The missing grass was in a version that had measured well.

## 28 December 2026

### Two players on two consoles

The first log of two real Old 3DS playing together (1.2.3, the first player's side): 4800 steps in
step, 0.0 - 0.9 ms a step waiting for the other console, and the two games never parted. But 3.3
pictures a second in 1-1, with the game at 33% of its speed.

| 1-1, a real Old 3DS, averages | one player (1.2.0) | two players (1.2.3) |
|---|---|---|
| pictures a second, speed | 14.1, 72% | 3.3, 33% |
| a step of the game | 4.5 ms | 37.0 ms |
| what a picture needs of the game's core | 21.9 ms | 20.7 ms |
| waiting for the display, a picture | 4.7 ms | 30.1 ms |

So every step, and the wait for the display that has one in it, was 25 - 32 ms longer, also on
screens with next to nothing on them. That fits the calls to the wireless service, three in each
step: one to send and two to ask for packets. The thread that answers them shares core 1 with the
graphics thread, and the game's own thread stood still until it did.

- **A thread of its own** (`net_3ds.c`) makes the calls. The game leaves its packet in memory and
  finds the other one's there. While a call lasts, newer packets take the place of the one waiting.
- **Half the packets**: one for every two steps. Each has the buttons of the last twelve steps, and a
  button counts five steps after it was pressed. While waiting, a packet goes out every 20 ms
  instead of every 8.
- **The picture rate** both agree on goes down to 20 (or what the menu says for more than three
  steps a picture), not to 10. In a course that is too much, the game slows down as it does for one
  player.

Checked in Azahar with calls made 9 ms long (`net_loop` = 9, one console that gets its own packets
back): the game's thread spends 0.01 ms a step on the wireless instead of 22.9. What two consoles
gain from it is not measured yet; the log now says how long the calls take.

## 31 December 2026

### The picture at the screen's own size, and less work for the graphics thread

A console's log (1.2.0, Old 3DS) says what no emulator does: the GPU needs a median of 26.3 ms a
picture, and about 5 ms with next to nothing on it. The other 21 were taken to go with the pixels, which
was wrong (see "On the console" below). The picture was
drawn at 480x342, and then the whole screen once more to scale it down.

- **The picture has the screen's own size** (400x240), lies on its side as the screen's memory has it,
  and the display hardware copies it there. 96,000 pixels a picture instead of 260,000, not counting
  what is drawn over. Edges are less smooth; the menu's UI page has "Smoother, slower" for the size before.
- **The command parser** (`gx.c`) works through whole commands where they lie, and compares register
  writes with what is there already before it does anything.
- **The setup for reading vertices** (`gx_vertex.c`) is kept for each format instead of made for each draw.
- **Draws and shader constants** are written into the command buffer directly (`tl_draw`, `unifs` in
  `gfx_c3d.c`): citro3d needed 4,000 instructions for each. It still does the first draw into each
  target, and all of the state.
- **Display lists** are hashed again only near memory that was written, and all of them every 128
  frames instead of every 32.

The graphics thread alone, playing back recorded scenes in a simulator with an Old 3DS's caches
(ms a picture; the simulator does not count the GPU's time):

| | 1.2.4 | 1.2.5 |
|---|---|---|
| 1-1 | 28.3 | 25.0 |
| 4-2 | 27.4 | 21.5 |
| 8-Castle | 30.5 | 25.0 |
| title screen | 31.5 | 21.0 |

These figures vary by about 7% from one run to the next. The map was not measured in 1.2.4; the last
two changes together took it from 53 to 46.

The whole game in the same simulator, as an Old 3DS, pictures a second: 1-1 17.6 to 19.3, 8-Castle 14.2
to 16.4, map of world 1 11.0 to 13.4. In the courses the limit is now the game's own core, which has no
hot spot left.

**On the console** (Old 3DS, 1.2.5, medians of five-second windows) next to nothing of it shows:

| | windows | pictures/s | speed | graphics thread | GPU |
|---|---|---|---|---|---|
| 1-1 | 20 | 14.5 | 74% | 40.6 ms | 28.0 ms |
| map of world 1, first visit | 5 | 10.9 | 64% | 75.7 ms | 28.3 ms |
| map of world 1, second visit | 7 | 11.1 | 74% | 71.2 ms | 29.8 ms |

1-1 had 14.1 pictures a second and 72% in 1.2.0. **The GPU takes as long as before with 96,000 pixels
instead of 260,000**, so pixels are not what it spends its time on. A picture with 7 draws and 31
vertices takes 16.8 ms, against 16.4 and 18.0 in older logs. A guess, not tested: the textures. They are
made for 640x456, have no smaller versions (mipmaps) and lie in main memory, so a smaller picture reads
the same blocks of them as a large one. New 3DS: not measured.

Checked: apart from the change of size, which moves edges, the pictures of the recorded scenes are the
same pixel for pixel after each change. The game's memory over 11,000 frames, with 1-1, 4-2 and
8-Castle, is that of 1.2.4 but for the usual leftovers.

No gain: `func_order.ld` made again from new profiles.

Two traps. Floats read through a `uint32_t *` for the command buffer: the compiler dropped the writes
before them, and the screen was black. And `compare_runs.py` could stand still for ever, in older versions
too: with the artificial clock the drawing thread waited for a time that never came.
