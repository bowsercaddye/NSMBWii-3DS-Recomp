#!/usr/bin/env python3
"""Boil a run's log.txt down to the few numbers that answer "is it fast enough?".

    python3 tools/summarize_log.py log.txt

Prints a short block meant to be pasted back into a conversation or an issue,
instead of attaching the whole log. The runtime writes one [prof] and one
[frame] line roughly every 10 seconds (see rt_prof_frame in runtime/src/hle_os.c),
so a few minutes of play gives a dozen or so windows.
"""
import re
import sys

# "[prof] 12.3 fps: T&L 41%, draw submit 22% (textures 7%), audio 9%, ..."
PROF = re.compile(
    r"\[prof\]\s+([\d.]+) fps: T&L (\d+)%, draw submit (\d+)% \(textures (\d+)%\), "
    r"audio (\d+)%, GPU wait (\d+)%, idle (\d+)%, game\+rest (\d+)%")
# "[frame] 614 frames, worst 180 ms; over 60/30/20/15/10/5/2 fps: a b c d e f g, slower h"
FRAME = re.compile(
    r"\[frame\]\s+(\d+) frames, worst (\d+) ms; over 60/30/20/15/10/5/2 fps: "
    r"(\d+) (\d+) (\d+) (\d+) (\d+) (\d+) (\d+), slower (\d+)")

# "[prof] guest thread blocked on the GX thread: 31% ring full, 4% GXDrawDone"
BLOCKED = re.compile(
    r"guest thread blocked on the GX thread: (\d+)% ring full, (\d+)% GXDrawDone")
# "[gx] 12.34 ms per VI frame on the GX thread"
GXBUSY = re.compile(r"\[gx\]\s+([\d.]+) ms per VI frame on the GX thread")

# bucket i holds frames in the band between these speeds, fastest first
BANDS = ["60+", "30-60", "20-30", "15-20", "10-15", "5-10", "2-5", "<2"]


def main(argv):
    if len(argv) != 2:
        sys.exit("usage: summarize_log.py <log.txt>")
    try:
        text = open(argv[1], encoding="utf-8", errors="replace").read()
    except OSError as e:
        sys.exit(f"cannot read {argv[1]}: {e}")

    profs = [tuple(float(x) for x in m.groups()) for m in PROF.finditer(text)]
    frames = [tuple(int(x) for x in m.groups()) for m in FRAME.finditer(text)]

    if not profs and not frames:
        sys.exit("no [prof] or [frame] lines in that file -- either the run was "
                 "shorter than ~10 s, or this is not the runtime's log.txt")

    out = []
    mode = "cpu_tl" if "transform on the CPU" in text else (
        "GPU transform" if "transform on the GPU" in text else "unknown mode")
    out.append(f"mode: {mode}")

    if frames:
        total = sum(f[0] for f in frames)
        buckets = [sum(f[2 + i] for f in frames) for i in range(8)]
        worst = max(f[1] for f in frames)
        # frames at 15 fps or better are the first four bands
        ok = sum(buckets[:4])
        w = "window" if len(frames) == 1 else "windows"
        out.append(f"frames: {total} over {len(frames)} {w}, worst {worst} ms")
        out.append(f"at 15 fps or better: {ok}/{total} ({100.0 * ok / total:.1f}%)")
        dist = ", ".join(f"{BANDS[i]}:{buckets[i]}"
                         for i in range(8) if buckets[i])
        out.append(f"distribution: {dist}")

    if profs:
        fps = sorted(p[0] for p in profs)
        mid = fps[len(fps) // 2] if len(fps) % 2 else (
            fps[len(fps) // 2 - 1] + fps[len(fps) // 2]) / 2
        out.append(f"fps per window: min {fps[0]:.1f}, median {mid:.1f}, max {fps[-1]:.1f}")
        n = len(profs)
        labels = ["T&L", "draw submit", "(of which textures)", "audio",
                  "GPU wait", "idle", "game+rest"]
        avg = [sum(p[1 + i] for p in profs) / n for i in range(7)]
        out.append("average cost: " + ", ".join(
            f"{l} {v:.0f}%" for l, v in zip(labels, avg)))

    # Which core is the critical path. The guest game and the GX thread run on
    # different cores, so the cost percentages overlap rather than sum; what
    # settles it is how long the guest thread sat waiting on the GX thread.
    blocked = [tuple(int(x) for x in m.groups()) for m in BLOCKED.finditer(text)]
    if blocked:
        rf = sum(b[0] for b in blocked) / len(blocked)
        gs = sum(b[1] for b in blocked) / len(blocked)
        out.append(f"guest blocked on GX thread: {rf:.0f}% ring full, {gs:.0f}% GXDrawDone")
        if rf + gs >= 25:
            out.append("  -> the GX thread is the critical path: rendering work pays, "
                       "guest-code work mostly does not")
        elif rf + gs <= 5:
            out.append("  -> the guest thread is the critical path: guest-code work pays, "
                       "rendering work mostly does not")
        else:
            out.append("  -> neither core clearly dominates; both halves pay something")

    gx = [float(m.group(1)) for m in GXBUSY.finditer(text)]
    if gx:
        out.append(f"GX thread busy: {sum(gx) / len(gx):.1f} ms per VI frame "
                   f"(min {min(gx):.1f}, max {max(gx):.1f})")

    # the batch-state counters, if the build logged them
    tl = [l.strip() for l in text.splitlines() if "[tl]" in l]
    if tl:
        out.append("last [tl]: " + tl[-1].split("[tl]", 1)[1].strip())

    # whole words only: "changes" contains "hang", and the [tl] line is full of them
    for kind in ("crash", "hang", "assert", "unimplemented"):
        word = re.compile(r"\b" + kind + r"\b", re.I)
        hits = [l.strip() for l in text.splitlines() if word.search(l)]
        if hits:
            out.append(f"{kind}: {len(hits)} line(s), last: {hits[-1][:160]}")

    print("\n".join(out))


if __name__ == "__main__":
    main(sys.argv)
