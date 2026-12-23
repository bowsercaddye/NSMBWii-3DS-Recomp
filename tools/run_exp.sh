#!/bin/bash
# usage: run_exp.sh <label> <seconds> [flagfile[:value] ...]
D="/c/Users/conor/AppData/Roaming/Azahar/sdmc/3ds/nsmbw"
S="C:/devkitPro/msys2/tmp/claude/s/844762536511/scratchpad"
APP="/c/Users/conor/AppData/Roaming/Azahar/sdmc/Nintendo 3DS/00000000000000000000000000000000/00000000000000000000000000000000/title/00040000/0f5a3c00/content/00000000.app"
label="$1"; secs="$2"; shift 2
# Clear every flag rather than a hand-kept list: a stale flag file silently
# contaminates a run, and two of them (aud_per_frame, idle_sleep) were found
# left over from an earlier session because the list had not been updated.
for f in "$D"/*; do
    case "${f##*/}" in
        game.iso|rel_image.bin|save|log.txt|hang.txt) ;;
        *) rm -f "$f" ;;
    esac
done
for spec in "$@"; do
    name="${spec%%:*}"; val="${spec#*:}"
    if [ "$name" = "$val" ]; then : > "$D/$name"; else printf '%s' "$val" > "$D/$name"; fi
done
rm -f "$D/log.txt" "$D/hang.txt"
"/c/Program Files/Azahar/azahar.exe" "$APP" > /dev/null 2>&1 &
pid=$!
sleep "$secs"
cp "$D/log.txt" "$S/log-$label.txt" 2>/dev/null
if [ -f "$D/hang.txt" ]; then echo "HANG in $label"; cp "$D/hang.txt" "$S/hang-$label.txt"; fi
kill "$pid" 2>/dev/null; sleep 2; kill -9 "$pid" 2>/dev/null
sleep 2
echo "done $label"
