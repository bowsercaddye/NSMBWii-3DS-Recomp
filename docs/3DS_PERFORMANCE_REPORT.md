# 3DS performance report

How fast the 3DS build runs, where the time goes, what was done about it, what was tried
and does not work, and what is left. State of **2026-12-23**. The day-by-day notes this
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
| model cache and the rest of the graphics work (`251d74c`) | 11.3 | **3.5** |
| this one: lighter generated code | **about 18** | **5 - 7** |

The birthday scene of the opening also runs at 5 - 7 on the console.

Other scenes of this version on an Old 3DS, Azahar at 100%:

| Scene | fps |
|---|---|
| opening, first and heaviest scene | 8 - 10 |
| opening, the rest | 14 - 29 |
| world 1 map | 10 - 11 |
| the "World 1-1" card | 58 |
| course 1-1 | 23 - 29 |

**New 3DS**, Azahar at 300% clock: 47 - 57 on the title screen, 55 - 57 on the
world 1 map and in course 1-1, with stops of up to two seconds while a scene loads. It has
not been measured on a console.

## 2. How far to trust the numbers

Azahar counts instructions, not cache misses. The Old 3DS has 16 KiB of data cache,
16 KiB of instruction cache and nothing behind them, so on a console every miss waits for
main memory and the game runs about **three times slower** than Azahar says: on the title
screen 11.5 against 3.5 for the version before, 18 against 5 - 7 for this one.

- Azahar is good for comparing two versions, and for finding which thread is waiting.
- Only the console says how fast the game is.
- Whatever makes code or data *smaller* should help the console more than Azahar shows.

## 3. Where the time goes

Two threads matter: the game on core 0, and graphics (reading the GX commands, decoding
vertices, talking to the GPU) on core 1, or core 2 of a New 3DS. A frame takes as long as
the slower one, plus the times they wait for each other.

Title screen, Old 3DS, one frame of about 58 ms in Azahar:

| | ms |
|---|---|
| the game computes | 33 |
| the game waits for graphics to finish | 20 |
| wait for the display | 6 |
| graphics thread busy, at the same time as the above | 50 |

So on the title screen **graphics is the limit**. The GPU itself is nearly idle (under 1 ms
of drawing per frame in Azahar): the cost is the CPU work of feeding it. Lowering the
resolution would not help.

The game's own 33 ms are spread over thousands of small functions with no hot spot, which
is why the last round worked on the code the recompiler writes and not on single functions.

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

### Generated code (this version)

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

## 5. Closed ideas: do not try again

| Idea | Why not |
|---|---|
| guest registers in C variables | 452 → 450 instructions on the test kernels: `restrict` already gives the compiler that |
| dropping the second half of single-precision results (`ps1`) | the real CPU writes both halves; dropping it is a bug, not a saving |
| storing the two halves side by side | byte-identical code |
| `-O3`, `-fno-trapping-math`, `-fno-math-errno`, `-fno-signed-zeros`, `-fipa-pta`, a branch hint on `rt_poll` | identical code |
| `-funroll-loops` | more instructions |
| removing the profiling timestamps | 5 times *slower* in Azahar, which switches threads there |
| rendering at a lower resolution | the GPU is waiting already |
| doing the last CPU vertex transforms on the GPU | taking 4,646 primitives a frame to zero gave 1.0 → 1.1 fps |
| letting the game go on while graphics finishes the frame before | no gain on the title screen: graphics is the slower one and the game waits for it anyway |
| a 4 MB model cache on the Old 3DS | coloured noise over the scene from the world map on, cause unknown; 2 MB is clean |
| 96 MB of memory on the Old 3DS | the HOME Menu crashes and takes the console with it; no emulator shows it |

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

Three of the five are an allocation that failed on a full Old 3DS. The heap has over 1 MB
free then, but in small pieces.

## 7. Known problems

- A 128x128 texture can fail to load while a course starts; it is loaded a moment later.
- The coloured noise with a model cache over 2 MB (see §5) is avoided, not understood.
- On a New 3DS one 1024x1024 texture finds no memory while course 1-1 loads; no picture showed
  anything missing.
- Sound on the 3DS has never been tested on a console.
- Emboss texture coordinates are still done by the CPU. No scene that uses them was found.

## 8. What is next

1. **Measure the map and course 1-1 on a real Old 3DS**, and keep the console's `log.txt`:
   it says which of the two threads is the limit there. Everything below depends on it.
2. **The graphics thread**, the limit on the title screen and on the map (the game waits
   for it 60% of the time there): find what its 50 ms are
   made of. `gx_profile` does not show it, it samples the functions of the game: this needs
   timers in the graphics code, read on the console.
3. **Memory order of the code**: put the functions that run every frame next to each other,
   for the small instruction cache. Azahar cannot show the gain; it needs a list of hot
   functions and a console.
4. **Native versions** of the matrix functions the scene graph calls the most.

60 fps is not a realistic goal for either console, and the Old 3DS will stay far from full
speed.

## 9. How to measure

`log.txt` gets these lines every few seconds:

| Line | Meaning |
|---|---|
| `[prof] N fps: ...` | frame rate and the share of each kind of work. The threads run at the same time, so shares overlap |
| `[prof] guest thread blocked on the GX thread` | over 25%: graphics is the limit. Under 5%: the game is |
| `[gx] N ms per VI frame on the GX thread` | how busy the graphics thread is |
| `[tl]` | draws, primitives, and what fell back to the CPU |
| `[models]` | models drawn from the cache, refused, rebuilt, checked again |
| `[mem]`, `[ram]` | free memory of each kind; guest memory in use |

- Compare the **same scene**: the opening alone goes from 10 to 50 fps.
- An Old 3DS is 100% clock with New 3DS mode off; a New one is 300% with it on.
- `python tools/summarize_log.py log.txt` prints the summary.
- For the generated code, see the [lifter tools](../tools/lifter/README.md).
- A frame rate says nothing about the picture: look at the map and at a course after
  every change to the renderer. The missing grass was in a version that had measured well.
