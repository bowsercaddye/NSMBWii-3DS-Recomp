"""Do two versions of the PC build play the game exactly alike?

    python tools/compare_runs.py <old.exe> <new.exe> [--frames N] [--warp "900:4:1 ..."]
                                 [--save DIR] [--dump N,N..]

Runs both without a window, with a clock that does not depend on the computer
(NSMBW_FAKE_CLOCK), lets them play by themselves and compares all of the guest's
memory, frame by frame (NSMBW_HASH). --warp is NSMBW_WARP: "step:world:course ...".

Two runs of one version still differ in a few pages: sound, and what is left on the
stacks. So the result to look for is that the count stays as low as it starts, and
--dump lists the words that differ at some frames. Needs numpy and the disc.
"""
import argparse
import os
import shutil
import subprocess
import sys

import numpy as np

FIRST, LAST = 0x8000, 0x84D0             # 64 KiB pages, as in platform_pc.c
FIFO = 0x806E, 0x8077                    # the ring with the graphics commands: may differ in how, not in what
OUT = os.path.join("build", "compare")


def start(tag, exe, a):
    d = os.path.abspath(os.path.join(OUT, tag))
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(os.path.join(d, "data"))
    shutil.copytree(a.save, os.path.join(d, "save")) if a.save else os.makedirs(os.path.join(d, "save"))
    for f in ("game.iso", "rel_image.bin"):
        os.link(os.path.join("pcdata", f), os.path.join(d, "data", f))
    for f, text in (("autoplay", ""), ("one_step", ""), ("skip_intro", "6000")):
        with open(os.path.join(d, "data", f), "w") as h:
            h.write(text)
    env = dict(os.environ, NSMBW_DATA=os.path.join(d, "data"), NSMBW_SAVE=os.path.join(d, "save"),
               NSMBW_NOAUDIO="1", NSMBW_NOWINDOW="1", NSMBW_GX_THREAD="0", NSMBW_FAKE_CLOCK="1",
               NSMBW_MAX_FRAMES=str(a.frames), NSMBW_HASH=os.path.join(d, "hash"),
               NSMBW_HASH_DUMP=a.dump, NSMBW_WARP=a.warp)
    return subprocess.Popen([os.path.abspath(exe)], env=env, stdout=open(os.path.join(d, "run.log"), "w"),
                            stderr=subprocess.STDOUT)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("old")
    ap.add_argument("new")
    ap.add_argument("--frames", type=int, default=4000)
    ap.add_argument("--warp", default="")
    ap.add_argument("--save", help="folder with a save to start from")
    ap.add_argument("--dump", default="")
    a = ap.parse_args()
    for p in [start("old", a.old, a), start("new", a.new, a)]:
        p.wait()
    x, y = (np.fromfile(os.path.join(OUT, t, "hash"), dtype="<u4").reshape(-1, LAST - FIRST) for t in ("old", "new"))
    n = min(len(x), len(y))
    ring = slice(FIFO[0] - FIRST, FIFO[1] - FIRST)
    x[:, ring] = y[:, ring] = 0
    differ = (x[:n] != y[:n]).sum(1)
    print(f"{len(x)} and {len(y)} frames; pages that differ: median {int(np.median(differ))}, most {differ.max()} "
          f"(frame {differ.argmax()}), at the end {differ[-1]}")
    for f in filter(None, a.dump.split(",")):
        u, v = (np.fromfile(os.path.join(OUT, t, f"hash.{f}"), dtype=">u4") for t in ("old", "new"))
        at = np.nonzero(u != v)[0]
        at = at[(at * 4 >> 16 < FIFO[0] - FIRST) | (at * 4 >> 16 >= FIFO[1] - FIRST)]
        print(f"frame {f}: {len(at)} words differ")
        for i in at[:40]:
            print(f"  {0x80000000 + 4 * int(i):08X}  {u[i]:08X}  {v[i]:08X}")
    sys.exit(0 if len(x) == len(y) and differ.max() < 32 else 1)


if __name__ == "__main__":
    main()
