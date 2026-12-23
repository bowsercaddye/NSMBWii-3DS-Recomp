#!/usr/bin/env bash
# Build NSMBWii-3DS-Recomp and set Azahar up to run it, in one go.
#
# Run it from the devkitPro MSYS2 shell (Start menu -> devkitPro -> MSYS2),
# in the project folder:
#
#     tools/azahar_cpu_tl.sh /c/nsmbw/nsmbwii.iso
#
# It changes to the project folder itself, so it can be started from anywhere:
#
#     /c/Documents/GitHub/NSMBWii-3DS-Recomp/tools/azahar_cpu_tl.sh /c/nsmbw/nsmbwii.iso
#
# Environment switches:
#   CPU_TL=1   force the CPU vertex transform (diagnostic; default is the GPU)
#   TRACE=0    drop the guest function-entry trace (faster, no guest backtrace)
#
# Every step is skipped if its output is already there, so it is safe to run
# again after a failure. Then in Azahar: Emulation -> Configure -> System ->
# New 3DS mode ON and CPU clock 300%, then File -> Load File... on the .cxi it
# prints at the end.
set -u

say()  { printf '\n\033[1m== %s\033[0m\n' "$*"; }
die()  { printf '\n\033[1;31m!! %s\033[0m\n' "$*" >&2; exit 1; }

ISO=${1:-}
[ -n "$ISO" ] || die "usage: tools/azahar_cpu_tl.sh /c/path/to/nsmbwii.iso"

# Resolve the ISO before changing directory, so a relative path still works.
case $ISO in
    /*) ;;
    *) ISO="$PWD/$ISO" ;;
esac
[ -f "$ISO" ] || die "no such file: $ISO"

# Work from the project folder whatever directory this was started in: the
# script lives in <project>/tools, so the root is one level up from it.
SELF=$(cd "$(dirname "$0")" && pwd) || die "cannot resolve $0"
cd "$SELF/.." || die "cannot enter the project folder above $SELF"
[ -f Makefile ] && [ -d recomp ] || die "$PWD does not look like the project folder"
[ -n "${DEVKITARM:-}" ] || die "DEVKITARM is not set: use the devkitPro MSYS2 shell, not Git Bash"
# DEVKITARM is set globally by the installer, so it is set in Git Bash too --
# which has none of the tools. Check for the tools themselves.
missing=
for t in make gcc git; do
    command -v "$t" >/dev/null 2>&1 || missing="$missing $t"
done
[ -z "$missing" ] || die "DEVKITARM is set but these are not on PATH:$missing
   DEVKITARM is a global variable, so Git Bash passes that check and then fails
   at the build. Use the devkitPro MSYS2 shell (Start menu -> devkitPro)."
[ -x "$DEVKITARM/bin/arm-none-eabi-gcc" ] || [ -x "$DEVKITARM/bin/arm-none-eabi-gcc.exe" ] \
    || die "no arm-none-eabi-gcc under \$DEVKITARM ($DEVKITARM): is the 3ds-dev group installed?"
PY=""
for c in python python3 py; do command -v "$c" >/dev/null 2>&1 && { PY=$c; break; }; done
[ -n "$PY" ] || die "no python on PATH; install Python 3.10+ and reopen the shell"

# --- 0. makerom, which packs the .cxi ----------------------------------------
# A third-party tool, so it is not in this repository. Every dependency is
# vendored in its source tree, so a shallow clone and a plain make is enough --
# no submodules, no package manager.
if [ ! -f tools/bin/makerom.exe ]; then
    say "building makerom"
    command -v git >/dev/null 2>&1 || die "no git on PATH"
    command -v gcc >/dev/null 2>&1 || die "no gcc on PATH (the devkitPro MSYS2 shell has one)"
    mkdir -p tools/bin
    SRC=build/project_ctr
    if [ ! -d "$SRC" ]; then
        mkdir -p build
        git clone --depth 1 https://github.com/3DSGuy/Project_CTR "$SRC" \
            || die "could not clone Project_CTR; download makerom yourself from
   https://github.com/3DSGuy/Project_CTR/releases and put makerom.exe in tools/bin/"
    fi
    ( cd "$SRC/makerom" && make -j"$(nproc)" ) || die "makerom failed to build"
    # MSYS2/mingw name it makerom.exe, a unix gcc names it makerom
    if   [ -f "$SRC/makerom/bin/makerom.exe" ]; then cp -f "$SRC/makerom/bin/makerom.exe" tools/bin/
    elif [ -f "$SRC/makerom/bin/makerom"     ]; then cp -f "$SRC/makerom/bin/makerom"     tools/bin/makerom.exe
    else die "makerom built but produced no binary"
    fi
    chmod +x tools/bin/makerom.exe
fi

# --- 1. extract the disc -----------------------------------------------------
if [ -d game ] && [ -n "$(ls -A game 2>/dev/null)" ]; then
    say "disc already extracted (delete 'game/' to redo it)"
else
    say "extracting the disc"
    "$PY" tools/extract_disc.py "$ISO" game || die "extraction failed"
fi

# --- 2. recompile ------------------------------------------------------------
if [ -f build/gen/rel_image.bin ]; then
    say "already recompiled (delete 'build/gen/' to redo it)"
else
    say "recompiling PowerPC to C -- this takes a while"
    "$PY" -m recomp game build/gen || die "recompilation failed"
fi

# --- 3. compile --------------------------------------------------------------
say "compiling for the 3DS"
# cia builds the cxi on the way, so this gets both: Azahar loads the .cxi
# directly, and the .cia is what installs on real hardware.
#
# TRACE=0 drops the guest function-entry trace: -11 % instructions across the
# generated code, at the cost of the guest backtrace in a crash report. Keep it
# on for a first run, turn it off once the thing is stable:
#     TRACE=0 tools/azahar_cpu_tl.sh /c/nsmbw/nsmbwii.iso
make cia -j"$(nproc)" TRACE="${TRACE:-}" || die "the build failed"
CXI=$(ls -t *.cxi 2>/dev/null | head -1)
[ -n "$CXI" ] || die "no .cxi was produced"
CIA=$(ls -t *.cia 2>/dev/null | head -1)

# --- 4. put the data where Azahar looks for it -------------------------------
# ${APPDATA:?...} inside a command substitution only kills that subshell, and
# there is no set -e here -- so an unset APPDATA used to leave APP empty and the
# data was installed to /Azahar/sdmc/3ds/nsmbw instead. A login shell (bash -l)
# does not inherit APPDATA, so this happens in practice. Check it here instead.
APP=${APPDATA:-}
[ -n "$APP" ] || die "APPDATA is not set, so I cannot find Azahar's data folder.
   A login shell (bash -l) drops it. Either start a normal devkitPro MSYS2
   shell, or pass it yourself:
       APPDATA='C:/Users/<you>/AppData/Roaming' $0 $ISO"
APP=$(cygpath -u "$APP" 2>/dev/null || printf '%s' "$APP")
[ -d "$APP" ] || die "APPDATA does not resolve to a folder that exists: $APP"
DATA="$APP/Azahar/sdmc/3ds/nsmbw"
say "installing the game data in $DATA"
case $APP in
    */AppData/*|*/Application?Data/*) ;;
    *) die "that does not look like Azahar's data folder: $DATA
   APPDATA resolved to $APP. Refusing to copy the disc image there." ;;
esac
mkdir -p "$DATA" || die "could not create $DATA"
cp -f build/gen/rel_image.bin "$DATA/" || die "could not copy rel_image.bin"
if [ ! -f "$DATA/game.iso" ] || [ "$ISO" -nt "$DATA/game.iso" ]; then
    echo "copying the disc image (this is the slow part)"
    cp -f "$ISO" "$DATA/game.iso" || die "could not copy the disc image"
fi
# cpu_tl forces the CPU vertex transform. That is a diagnostic mode, not what
# ships, and it is NOT what you want to measure -- the default GPU transform
# path is. Set CPU_TL=1 to turn it on deliberately.
if [ "${CPU_TL:-0}" = 1 ]; then
    : > "$DATA/cpu_tl"
    MODE="cpu_tl (CPU vertex transform)"
else
    rm -f "$DATA/cpu_tl"
    MODE="default (GPU vertex transform)"
fi
rm -f "$DATA/log.txt"       # so the log holds only this run

say "ready"
cat <<EOM
  Mode:                  $MODE
  Load this in Azahar:   $(pwd)/$CXI
${CIA:+  Installable CIA:       $(pwd)/$CIA
}  First check Emulation -> Configure -> System:
      New 3DS mode        ON
      CPU clock speed     300%
  Play a level for a minute or two, then quit. For the short version:
      $PY tools/summarize_log.py "$DATA/log.txt"
  Paste that back -- it is the few numbers that matter. The whole
  $DATA/log.txt is still worth keeping if anything crashed.
EOM
