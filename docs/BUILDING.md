# Building guide

From your own copy of the disc to a Windows program and/or a `.cia` for the 3DS.
Every command runs from the project folder.

> [!IMPORTANT]
> Everything this guide produces (extracted files, generated code, programs, CIAs) comes
> from your disc and **must not be shared**.

## The short way

Install the tools (step 1), put the disc image in the project folder as
`nsmbwii.iso`, and double-click **`build.bat`**. It does everything below, and the
next time only what changed. No devkitPro shell needed. From a terminal in the
project folder (in PowerShell write `.\build`):

| Command | You get |
|---|---|
| `build` | `nsmbw3ds.cia` and `nsmbw3ds_full.cia` |
| `build quick` | `nsmbw3ds.cia` only |
| `build install` | `nsmbw3ds.cia`, installed in Azahar |
| `build trace` | `nsmbw3ds_trace.cia`, for readable crash reports |
| `build pc` | `build\pc\nsmbw_pc.exe` |

To send your changes to GitHub, double-click **`push.bat`**: it lists them, asks what
you changed, then commits and pushes the current branch. `push fixed the map` does it
without asking. Game files, builds and logs are left out.

The rest of this guide is the same thing by hand.

**Contents**
1. [Install the tools](#1-install-the-tools)
2. [Prepare the game](#2-prepare-the-game) (both platforms)
3. [Windows](#3-windows)
4. [3DS](#4-3ds)
5. [Trying the 3DS build on a PC](#5-trying-the-3ds-build-on-a-pc)
6. [After an update](#6-after-an-update)
7. [Something went wrong?](#7-something-went-wrong)

---

## 1. Install the tools

| Tool | Needed for | Notes |
|---|---|---|
| [Python](https://www.python.org/) 3.10+ | both | tick **"Add python.exe to PATH"** while installing |
| [Visual Studio 2022](https://visualstudio.microsoft.com/downloads/) or its Build Tools, with **"Desktop development with C++"** | Windows | found automatically, no setup needed |
| [devkitPro](https://devkitpro.org/wiki/Getting_Started), group **3ds-dev** | 3DS | brings the compiler, libctru and citro3d |
| [Azahar](https://azahar-emu.org/) | optional | to try the 3DS build on a PC |

`makerom`, which packs the `.cia`, is already in `tools/bin/`.

And the game: a *New Super Mario Bros. Wii* disc image, **USA rev 2 (SMNE01)**,
**unencrypted**. Other regions and revisions do not work.

## 2. Prepare the game

Put the disc image in the project folder as `nsmbwii.iso`, then:

**① Extract the disc** into `game/`:

```bash
python tools/extract_disc.py nsmbwii.iso game
```

> If it says the image is encrypted, convert it in Dolphin first:
> right click the game → *Convert File…* → ISO.

**② Translate the game code** into `build/gen/` (a couple of minutes):

```bash
python -m recomp game build/gen
```

This also writes `build/gen/rel_image.bin`, which goes next to the disc image later on.

## 3. Windows

**① Compile** (about 10 minutes the first time, then only what changed):

```bash
python tools/build_pc.py
```

**② Put the game data in `pcdata/`**:

```
pcdata/
├── game.iso          your nsmbwii.iso, renamed
└── rel_image.bin     copied from build/gen/
```

> 💡 To avoid a second copy of the disc image, link it instead, from the Command Prompt:
> `mklink /H pcdata\game.iso nsmbwii.iso`

**③ Play**:

```bash
build\pc\nsmbw_pc.exe
```

Saves go to `%LOCALAPPDATA%\NSMBWii\`. Controls are in the
[README](../README.md#controls).

## 4. 3DS

You need a 3DS or 2DS with custom firmware (Luma3DS). There is **one `.cia` for every
model**: it sees at start whether it is on an Old or a New one.

**① Open the devkitPro shell**: Start menu → *devkitPro* → **MSYS2**. Git Bash and
PowerShell will not work. Go to the project folder (adjust the path):

```bash
cd /c/Users/YOURNAME/Documents/GitHub/NSMBWii-3DS-Recomp
```

**② Compile**:

```bash
make cia
```

The first build takes a while: the translated code is big. The choices are:

| Command | You get | Game data |
|---|---|---|
| `make cia` ⭐ | `nsmbw3ds.cia` (~12 MB) | on the SD card. Quick to install again after an update |
| `make cia-full` | `nsmbw3ds_full.cia` (~380 MB) | inside the CIA, nothing else to copy. Do [step 3 ②](#3-windows) first: it is taken from `pcdata/` |
| `make cxi` | `nsmbw3ds.cxi` | on the SD card; opens directly in Azahar |

For the logo and the sound of the Wii channel on the HOME Menu, run this once before
`make cia`, in the shell with Python (`build.bat` does it for you). They come from your
disc; without them there is a picture with no sound.

```bash
python tools/make_banner.py game/files/opening.bnr build/banner.bnr
```

> [!WARNING]
> Ignore the `.3dsx` that a plain `make` produces: the Homebrew Launcher only gives it
> 64 MB and the game does not fit.

**③ Copy the game data to the SD card** (not needed with `make cia-full`):

```
SD:/3ds/nsmbw/
├── game.iso        your nsmbwii.iso, renamed (FAT32: must be under 4 GB)
└── rel_image.bin   copied from build/gen/
```

**④ Install** the `.cia` with **FBI** and start it from the HOME Menu.

**Sound.** It needs `SD:/3ds/dspfirm.cdc` (dump it from your console with **DSP1**). On a New
3DS it is then on, and an empty file named `no_audio` in `SD:/3ds/nsmbw/` turns it off; on an
Old 3DS an empty file named `enable_audio` turns it on.

Saves go to `SD:/3ds/nsmbw/save/`, the log to `SD:/3ds/nsmbw/log.txt`.

## 5. Trying the 3DS build on a PC

In Azahar:

1. *Emulation → Configure → System*: **New 3DS mode** on for a New 3DS, off for an Old one.
2. **CPU clock speed**: 300% for a New 3DS (804 MHz), 100% for an Old one (268 MHz).
3. *File → Install CIA…*, or *File → Load File…* for the `.cxi`.
4. The game data goes in `%APPDATA%\Azahar\sdmc\3ds\nsmbw\`.

> [!NOTE]
> Azahar does not reproduce how slow the console's memory is, so it shows **more** frames
> per second than a console. On the title screen a real Old 3DS gives 5 - 7 where Azahar
> gives 18. Use it to compare two versions, not to know how the game will run.

One script does everything, from the disc to the files in Azahar's folder, and skips what
is already there:

```bash
tools/azahar_cpu_tl.sh /c/nsmbw/nsmbwii.iso
```

`CPU_TL=1` in front of it moves the vertex work to the CPU, to compare. `TRACE=1` keeps
the list of the last game functions called, for crash reports.

## 6. After an update

| What changed | What to do |
|---|---|
| only `runtime/` | compile again (`make cia` / `build_pc.py`) and reinstall the `.cia` |
| `recomp/` or `config/` | first `python -m recomp game build/gen` again, then compile |
| the log says `bad header` or `is of another version` | copy the new `build/gen/rel_image.bin` over the old one |

`game.iso` and the saves on the SD card never have to be touched.

## 7. Something went wrong?

| Problem | Fix |
|---|---|
| `build_pc.py` cannot find `vswhere` or `cl` | install Visual Studio with the C++ workload (step 1) |
| `make` complains about `DEVKITARM` | wrong shell: use devkitPro → MSYS2 |
| `makerom.exe: No such file` | the antivirus may have removed it: `git checkout tools/bin/makerom.exe` brings it back |
| the PC build closes saying `game.iso` is missing | check `pcdata/game.iso` |
| `bad header (rebuild with the same recompiler version)` | copy `rel_image.bin` again from `build/gen/` |
| "not enough memory" on 3DS | you started the `.3dsx`; use the `.cia` or `.cxi` |
| very slow on 3DS | expected for now, see the [performance report](3DS_PERFORMANCE_REPORT.md) |
| no sound on 3DS | `dspfirm.cdc` is missing, see [step 4](#4-3ds) |
| the log says `transform on the CPU (cpu_tl)` | delete the file `cpu_tl` from the data folder |

To boil a `log.txt` down to the numbers that say how fast it ran:

```bash
python tools/summarize_log.py log.txt
```

Still stuck? Open an issue with `log.txt` (and `crash.txt` / `hang.txt` on 3DS, if
present).

---

**In short**

```bash
python tools/extract_disc.py nsmbwii.iso game
python -m recomp game build/gen
python tools/build_pc.py          # Windows
make cia                          # 3DS, from the devkitPro MSYS2 shell
```

How it works, and the debug options: [DEVELOPMENT.md](DEVELOPMENT.md).
