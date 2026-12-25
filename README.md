<div align="center">

# NSMBWii-3DS-Recomp

**New Super Mario Bros. Wii, running natively on the Nintendo 3DS and on Windows**

*A static recompilation: the game's PowerPC code is translated to C ahead of time
and compiled for the console's own processor, no emulator involved.*

![3DS](https://img.shields.io/badge/New%203DS%20%2F%20Old%203DS-in%20progress-orange)
![Windows](https://img.shields.io/badge/Windows-playable-brightgreen)
![Status](https://img.shields.io/badge/status-experimental-yellow)

</div>

> [!IMPORTANT]
> **No game included.** This repository holds only the recompiler and the runtime.
> You need your own copy of the disc. Everything built from it (extracted files,
> generated code, `rel_image.bin`, `.cia`/`.cxi` files) stays on your computer and
> **must not be shared**.

<div align="center">

| | |
|---|---|
| <img src="docs/images/3ds_title.png" width="400" alt="Title screen on the 3DS"> | <img src="docs/images/3ds_map.png" width="400" alt="World 5 map on the 3DS"> |
| <img src="docs/images/3ds_course.png" width="400" alt="Course 4-1 on the 3DS, with all the counters of the Wii on the upper screen"> | <img src="docs/images/3ds_nsmb2_ui.png" width="400" alt="Course 5-1 on the 3DS, with only coins and time on the upper screen"> |
| <img src="docs/images/3ds_menu_ui.png" width="400" alt="The menu on the lower screen, with the choice of the counters"> | <img src="docs/images/3ds_birthday.png" width="400" alt="Princess Peach's birthday, in the opening, on the 3DS"> |

*Both screens of the Old 3DS version, in the Azahar emulator. Second row: the counters of the
upper screen as on the Wii (left) and as in New Super Mario Bros. 2 (right); the menu switches
between them. The frame rate on the lower screen is the emulator's: a real console is much
slower, see [below](#what-works).*

</div>

---

## Easy way: drag and drop

Windows 10 or 11, nothing to install:

1. Download `NSMBWii-3DS-Builder.exe` from the **Releases** page.
2. Drop your own disc on it: an unencrypted ISO, or the folder you get in Dolphin with
   *Properties > Filesystem > Data Partition > Extract Files...*. Only the American
   release, SMNE01 revision 2, works.
3. After a few minutes `nsmbw3ds_full.cia` is beside the program. Install it with FBI.

The program contains no game data, and the CIA contains yours: do not share the CIA.
`python tools/builder/make_builder.py <python embeddable zip>` makes the program.

## What works

| | 🖥️ Windows | 🎮 New 3DS | 🎮 Old 3DS / 2DS |
|---|---|---|---|
| Menus, title screen, file select | ✅ 60 fps | ✅ | 🐢 very slow |
| World map and levels | ✅ 60 fps | ⚠️ slow | 🐢 very slow |
| Graphics | ✅ | ✅ mostly | ✅ mostly, smaller textures |
| 16:9 picture | ✅ | ✅ | ✅ |
| Sound | ✅ | ⚠️ on, needs `dspfirm.cdc` | ⚠️ works, off by default: it costs speed |
| Lower screen: way to the goal, star coins, score, coins, item in reserve, menu | — | ✅ | ✅ |
| Upper screen: counters as on the Wii, or as in New Super Mario Bros. 2 | as on the Wii | ✅ | ✅ |
| Save data | ✅ | ✅ | ✅ |

The 3DS version is **one `.cia` for every model**: it sees at start which console it is on.

**How fast is it on a 3DS?**

Not fast enough yet on an Old one. Measured on a **real Old 3DS, with sound**, with earlier
versions:

| Scene | Pictures per second | |
|---|---|---|
| Map of world 5 | about 9 | 25 December 2026 |
| Course 1-2 | about 11 | 24 December |
| Course 1-3 | about 10 | 24 December |
| Course 5-1 | 8 - 9 | 24 December |

Older versions, on the same console: title screen 24, course 4-1 6 - 9, course 8-1 3.4 - 6,
castle of world 8 3.8 - 6.7, map of world 1 6, map of world 8 4.4.

In a course this version has less to do for every step of the game and for every picture, but
that has **not been measured on a console yet**. In the Azahar emulator, set to the speed of
an Old 3DS, it makes about 36 pictures a second on the map of world 5, 33 in course 4-1 and 45
in course 1-1.

**Loading** was slow on the console: 69 seconds for the map of world 5, because the game asks
for its files in hundreds of small pieces and the SD card takes a tenth of a second for each.
They are read ahead now. With a card that slow in the emulator the map went from 35 seconds
to 9.5; the console is still to be timed.

**A real console is slower than the emulator**, which does not count the time spent waiting
for memory: up to four times slower on an Old 3DS. Nothing has been measured on a real New
3DS. The lower screen shows the frame rate while you play.

Where the time goes and what comes next is in the
[performance report](docs/3DS_PERFORMANCE_REPORT.md).

## Get started

You need:
- your own *New Super Mario Bros. Wii* disc image, **USA rev 2 (SMNE01)**, unencrypted;
- **Python 3.10+** and, depending on the target, **Visual Studio** (Windows) or
  **devkitPro** (3DS).

Then it is three steps:

```bash
python tools/extract_disc.py nsmbwii.iso game     # 1. extract the disc
python -m recomp game build/gen                   # 2. translate the game code
python tools/build_pc.py                          # 3. build for Windows...
make cia                                          #    ...or for the 3DS (devkitPro shell)
```

👉 **Step by step, with every tool and where each file goes:
[docs/BUILDING.md](docs/BUILDING.md)**

## Where the files go

**3DS**: install `nsmbw3ds.cia` with FBI, and put the game data on the SD card. It stays
there: after an update only the `.cia` (~10 MB) has to be installed again.

```
SD:/3ds/nsmbw/
├── game.iso          your disc image (FAT32: must be under 4 GB)
└── rel_image.bin     from build/gen/
```

Saves go to `SD:/3ds/nsmbw/save/`, the log to `SD:/3ds/nsmbw/log.txt`. With
`make cia-full` the game data is inside the `.cia` instead, and there is nothing to copy.

**Windows**: next to the project, in `pcdata/`:

```
pcdata/
├── game.iso          your disc image
└── rel_image.bin     from build/gen/
```

Saves go to `%LOCALAPPDATA%\NSMBWii\`.

## Controls

The Wii Remote is held sideways, as the game expects.

| Wii Remote | 🖥️ Keyboard | 🎮 3DS |
|---|---|---|
| D-pad | arrow keys | D-pad / Circle Pad |
| 2 (jump) | `Z` | A / B |
| 1 (run, fireball) | `X` | X / Y |
| Shake (spin, pick up) | `C` | L / R |
| A on the world map ("View Map") | `A` | X |
| + (pause) | `Enter` | START |
| − | `Backspace` | SELECT (short press) |
| Menu: frame rate limit, courses, bosses, lives, volume, mono or stereo, counters (`UI`) | | hold SELECT |
| Let the item in reserve fall | | touch it on the lower screen |
| A / B (menus) | `A` / `B` | — |
| Quit | close the window | START + SELECT |

## Options on the 3DS

An empty file with one of these names in `SD:/3ds/nsmbw/`:

| File | Effect |
|---|---|
| `map_anim` | moving bushes, water and flowers (slower) |
| `aspect_4_3` | the old 4:3 layout |
| `no_skip_intro` | watch the opening instead of skipping it |
| `no_audio` | no sound. It is on by default on a New 3DS, with `SD:/3ds/dspfirm.cdc` |
| `enable_audio` | sound on an Old 3DS too, with `SD:/3ds/dspfirm.cdc` |
| `fps_limit` | holds a number, 15 to 60: most pictures a second (default: no limit) |

The full list is in [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md#switches-on-the-3ds).

## FAQ

<details>
<summary><b>Is it playable on an Old 3DS or 2DS?</b></summary>

It starts and draws the game, but it is far too slow to play, and it will stay well under
full speed. The console gives a program 80 MB (with more, the HOME Menu crashes) and has a
third of the clock of a New one, so large textures are at half size and in 16-bit color, and
the sound is off. An empty file `enable_audio` turns it on: the console's sound chip then
plays the sounds by itself, without reverb. It still costs some of the frame rate.
</details>

<details>
<summary><b>Why do the bushes, the lake and the flowers stand still?</b></summary>

To save time on the 3DS, the scenery of the world map and the flowers in the courses are
not animated. The file `map_anim` turns the animations back on.
</details>

<details>
<summary><b>Is it widescreen?</b></summary>

Yes, 16:9 on Windows and on the 3DS, with no bars above and below. The 3DS screen is
5:3, so there the picture is squeezed sideways by about 6%.
</details>

<details>
<summary><b>Why not a <code>.3dsx</code> for the Homebrew Launcher?</b></summary>

A `.3dsx` only gets 64 MB. The `.cia` asks for 80 MB on an Old 3DS and for the extended
memory mode (178 MB) on a New one.
</details>

<details>
<summary><b>Which version of the game?</b></summary>

Only **USA rev 2 (SMNE01)**. The recompiler targets this exact executable; other
regions or revisions have different code.
</details>

<details>
<summary><b>The game crashed or froze. What should I send?</b></summary>

On 3DS: `SD:/3ds/nsmbw/log.txt`, plus `crash.txt` / `hang.txt` from the same folder
if they exist, or the Luma3DS dump from `SD:/luma/dumps/arm11/`. On Windows:
`pcdata/log.txt`. Say which build you used: crash addresses are only readable with
the matching `.elf`.
</details>

<details>
<summary><b>Is this an emulator?</b></summary>

No. An emulator reads the game's PowerPC instructions while it runs. Here every game
function was translated to C beforehand and compiled to native code. The runtime
replaces the Wii's operating system and hardware: graphics (GX → OpenGL or the 3DS
GPU), audio, disc, saves, Wii Remote. Technical details are in
[docs/DEVELOPMENT.md](docs/DEVELOPMENT.md).
</details>

## Documentation

| | |
|---|---|
| [docs/BUILDING.md](docs/BUILDING.md) | building for Windows and 3DS, step by step |
| [docs/GUIDA_CIA.md](docs/GUIDA_CIA.md) | 🇮🇹 the 3DS `.cia` in short, for players, in Italian |
| [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) | how it works, project layout, every option and debug switch |
| [docs/3DS_PERFORMANCE_REPORT.md](docs/3DS_PERFORMANCE_REPORT.md) | where the 3DS time goes, what was done, what does not work, what is next |
| [tools/lifter/README.md](tools/lifter/README.md) | testing a change to the generated code |

## Credits

- [NSMBW-Decomp](https://github.com/NSMBW-Community/NSMBW-Decomp) and the Newer team,
  for the symbol maps used to name functions.
- [Dolphin](https://dolphin-emu.org/), for `totaldb.dsy` (GPL) and its documentation
  of the Wii hardware.
- [devkitPro](https://devkitpro.org/), libctru and citro3d for the 3DS toolchain;
  [Project_CTR](https://github.com/3DSGuy/Project_CTR) for makerom, included in
  `tools/bin/` with [its licenses](tools/bin/makerom-LICENSES.txt).
- [SonWauWau's port to the New 3DS](https://github.com/SonWauWau/nsmbw-new-3ds), for ideas
  that make the recompiled code faster: parameters and results in real registers, one
  register for the guest's state, native code for what a course asks all the time and for
  collisions, and coins drawn once. They are written anew here, no code was taken over.

-claude codex has nothing on cc

-spa for making og code

-miccad for miccadness

-minibandit whenever claude messed up

-no thanks to reddit 3ds places bumass place

*New Super Mario Bros. Wii is a trademark of Nintendo. This project is not affiliated
with or endorsed by Nintendo.*
