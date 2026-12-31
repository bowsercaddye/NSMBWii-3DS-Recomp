<div align="center">

<img src="docs/images/hero.webp" alt="Three Nintendo 3DS consoles, blue, red and black, with New Super Mario Bros. Wii on both screens">

# NSMBWii-3DS-Recomp

**New Super Mario Bros. Wii, running natively on the Nintendo 3DS and on Windows.**

No emulator: the game's PowerPC code is translated to C ahead of time
and compiled for the console's own processor.

![Version](https://img.shields.io/badge/version-1.2.5-2f7fd6?style=for-the-badge)
![3DS](https://img.shields.io/badge/3DS-in%20progress-d8262f?style=for-the-badge&logo=nintendo3ds&logoColor=white)
![Windows](https://img.shields.io/badge/Windows-playable-3aa84a?style=for-the-badge)

**[Features](#features)** · **[How well it runs](#how-well-it-runs)** · **[Get started](#get-started)** · **[Controls](#controls)** · **[Two players](#two-players)** · **[FAQ](#faq)**

</div>

> [!IMPORTANT]
> **No game included.** This repository holds only the recompiler and the runtime.
> You need your own copy of the disc. Everything built from it (extracted files,
> generated code, `rel_image.bin`, `.cia`/`.cxi` files) stays on your computer and
> **must not be shared**.

## Features

<table>
<tr>
<td width="50%" valign="top">
<img src="docs/images/card_who.webp" alt="The choice of the character: Mario between two arrows">
<h3>🍄 Play as any of the four</h3>
Mario, Luigi or one of the Toads, also when you play alone. Lives, coins and power-up stay the same whoever you pick.
</td>
<td width="50%" valign="top">
<img src="docs/images/card_menu.webp" alt="The menu on the lower screen">
<h3>⚙️ A menu on the console</h3>
Hold SELECT: frame rate limit, any course or boss, lives, volume, mono or stereo.
</td>
</tr>
<tr>
<td width="50%" valign="top">
<img src="docs/images/card_counters.webp" alt="The upper screen with all the counters of the Wii, and with only coins and time">
<h3>🪙 Two sets of counters</h3>
All of them on the upper screen, as on the Wii, or only coins and time, as in New Super Mario Bros. 2.
</td>
<td width="50%" valign="top">
<img src="docs/images/card_windows.webp" alt="The Windows version">
<h3>🖥️ On Windows too</h3>
The same code, in 16:9 at 60 pictures a second, with keyboard controls.
</td>
</tr>
</table>

<div align="center">

### The lower screen changes with the world

The way to the goal, star coins, score, coins, and an item in reserve: touch it and it comes down.

<img src="docs/images/3ds_themes.png" width="820" alt="The lower screen in the nine worlds, each with its own colours and pattern">

</div>

<details>
<summary><b>📸 More pictures</b></summary>
<br>

| | | |
|---|---|---|
| <img src="docs/images/shot_1.webp" alt="Title screen"> | <img src="docs/images/shot_2.webp" alt="Map of world 1"> | <img src="docs/images/shot_3.webp" alt="Course 4-2"> |
| <img src="docs/images/shot_4.webp" alt="Map of world 6"> | <img src="docs/images/shot_5.webp" alt="Course 7-1"> | <img src="docs/images/shot_6.webp" alt="Bowser's castle"> |

</details>

*The pictures of the 3DS version are from the Azahar emulator. The frame rate on the lower
screen is the emulator's: a real console is much slower, see below.*

## How well it runs

| | 🖥️ Windows | 🎮 New 3DS | 🎮 Old 3DS / 2DS |
|---|---|---|---|
| Speed | ✅ 60 fps | ⚠️ slow | 🐢 very slow |
| Graphics | ✅ | ✅ mostly | ✅ mostly, smaller textures |
| Sound | ✅ | ⚠️ on, needs `dspfirm.cdc` | ⚠️ off by default: it costs speed |
| Saves | ✅ | ✅ | ✅ |

One `.cia` for every model: it sees at start which console it is on.

**On a real Old 3DS, with sound:**

| | Pictures per second | Speed of the game |
|---|---|---|
| Course 1-1 | about 14 | about 72% |
| Course 1-2 | about 15 | about 88% |
| Bowser's castle | about 11 | about 49% |
| Map of world 1 | 6 to 9 | 42 to 67% |

It is in slow motion, but it can be played through to the end. There are no figures from a real
New 3DS yet. Where the time goes is in the [performance report](docs/3DS_PERFORMANCE_REPORT.md).

**Known issue:** the map of world 1 can drop to about 2 pictures a second for a while on an Old 3DS.

## Get started

You build the game yourself, on a Windows PC, from your own disc. One script does the work.

### For the 3DS

You need a 3DS or 2DS with custom firmware (Luma3DS) and FBI.

1. **Install** [Python](https://www.python.org/) 3.10 or later (tick *"Add python.exe to PATH"*)
   and [devkitPro](https://devkitpro.org/wiki/Getting_Started) with the group **3ds-dev**.
2. **Download this project**: *Code > Download ZIP*, and unpack it.
3. **Put your disc image** in the project folder, with the name `nsmbwii.iso`. It has to be the
   American release, **USA rev 2 (SMNE01)**, and **unencrypted**.
4. **Open a terminal** in the project folder and write:

   ```powershell
   .\build quick
   ```

   The first time takes a while. At the end it says `DONE`.
5. **Copy these files to the SD card**:

   | File on the PC | Where on the SD card |
   |---|---|
   | `nsmbwii.iso` | `SD:/3ds/nsmbw/game.iso` (note the new name) |
   | `build/gen/rel_image.bin` | `SD:/3ds/nsmbw/rel_image.bin` |
   | `nsmbw3ds.cia` | anywhere |

   On a FAT32 card the disc image has to be smaller than 4 GB.
6. **Install** `nsmbw3ds.cia` with FBI and start the game from the HOME Menu.

For sound you also need `SD:/3ds/dspfirm.cdc`, made on your console with the homebrew **DSP1**.
On an Old 3DS add an empty file `SD:/3ds/nsmbw/enable_audio`.

**To update**, download the new version and do step 4 again. Then copy `rel_image.bin` and
install the `.cia` again; `game.iso` and your saves stay where they are.

### For Windows

1. **Install** Python, as above, and [Visual Studio 2022](https://visualstudio.microsoft.com/downloads/)
   with *"Desktop development with C++"*. devkitPro is not needed.
2. Do steps 2 and 3 above.
3. Write `.\build pc` in the terminal, then start `build\pc\nsmbw_pc.exe`.

### More

- Saves and the log are in `SD:/3ds/nsmbw/` on the 3DS. On Windows the saves are in
  `%LOCALAPPDATA%\NSMBWii\`.
- Every step by hand, the other kinds of build and what to do when something fails:
  **[docs/BUILDING.md](docs/BUILDING.md)**. In Italian: [docs/GUIDA_CIA.md](docs/GUIDA_CIA.md).

## Controls

The Wii Remote is held sideways, as the game expects.

| Wii Remote | 🖥️ Keyboard | 🎮 3DS |
|---|---|---|
| D-pad | arrow keys | D-pad / Circle Pad |
| 2 (jump) | `Z` | A / B |
| 1 (run, fireball) | `X` | X / Y |
| Shake (spin, pick up) | `C` | L / R |
| Turn like a steering wheel (swinging ladders, seesaws, platforms on rails) | `Q` / `E` | turn the console |
| A on the world map ("View Map") | `A` | X |
| + (pause) | `Enter` | START |
| − | `Backspace` | SELECT (short press) |
| Menu: frame rate limit, courses, bosses, lives, volume, mono or stereo, counters and picture (`UI`) | | hold SELECT |
| Let the item in reserve fall | | touch it on the lower screen |
| A / B (menus) | `A` / `B` | — |
| Quit | close the window | START + SELECT |

## Two players

On the 3DS, over local wireless: two consoles, each with this game installed. One is Mario, the
other Luigi, each on its own screen.

1. Start the game on both. In the first three seconds press **X** on one (start a
   game) and **Y** on the other (join a game).
2. Go to the world map. The first player presses START and picks **Add/Drop
   Players**; the second player presses A to join and A again for the character;
   the first player confirms with A.

<details>
<summary><b>Good to know</b></summary>
<br>

- It is not Download Play: that cannot carry a game of this size, so both consoles
  need it installed, in the same version.
- The first player is Mario here: the choice of the character is for one player alone.
- Both play from the first player's save. The second player's own save is not touched.
- The menu (hold SELECT) does not stop the game for two. Courses, bosses, lives and the
  counters are the first player's to choose; what it says about frame rate and sound is
  each console's own.
- The item in reserve is shared: whoever touches it, it comes down over that player.
- A new scene opens when both consoles have loaded it.
- Both show the same number of pictures a second: what the slower console can do.
- The files `map_anim` and `aspect_4_3` have to be the same on both.
- HOME and sleep are off while connected; START + SELECT quits. The other console then
  plays on alone.
- It runs on two real Old 3DS. Install the newest version on both: an older one on either side
  slows both down.

</details>

## Options on the 3DS

<details>
<summary><b>Files that switch things on and off</b></summary>
<br>

An empty file with one of these names in `SD:/3ds/nsmbw/`:

| File | Effect |
|---|---|
| `map_anim` | moving bushes, water and flowers (slower) |
| `aspect_4_3` | the old 4:3 layout |
| `no_skip_intro` | watch the opening instead of skipping it |
| `no_audio` | no sound. It is on by default on a New 3DS, with `SD:/3ds/dspfirm.cdc` |
| `enable_audio` | sound on an Old 3DS too, with `SD:/3ds/dspfirm.cdc` |
| `fps_limit` | holds a number, 5 to 60: most pictures a second (default 60) |

The full list is in [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md#switches-on-the-3ds).

</details>

## FAQ

<details>
<summary><b>Is it playable on an Old 3DS or 2DS?</b></summary>

It runs, courses and bosses included, but in slow motion ([figures](#how-well-it-runs)). Large
textures are at half size and the sound is off; an empty file `enable_audio` turns it on, at
some cost in speed.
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
- The consoles in the picture at the top: [Consola Nintendo 3ds](https://sketchfab.com/3d-models/consola-nintendo-3ds-23aa4c4a0e6242a6becd8ba261536fae)
  by [38 grados](https://sketchfab.com/somos.alta), [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/),
  with other colours, buttons and screens.

-claude codex has nothing on cc

-spa for making og code

-miccad for miccadness

-minibandit whenever claude messed up

-no thanks to reddit 3ds places bumass place

*New Super Mario Bros. Wii is a trademark of Nintendo. This project is not affiliated
with or endorsed by Nintendo.*
