"""The builder's work: disc image or extracted disc in, nsmbw3ds_full.cia out.

    python tools/builder/build_cia.py <disc.iso or folder> <out.cia> --kit <folder>

Runs in the project folder, without make, msys or an installed devkitPro. The kit
is what tools/builder/make_builder.py packs: devkitARM/, libctru/ and bin/.
The compiler flags follow the Makefile: change both.
"""
import argparse
import ctypes
import glob
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor, as_completed

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import extract_disc  # noqa: E402

GAME_ID = b"SMNE01"
DOL_SHA1 = "26c5fae84e9a43cf39f101265bf03589e85e3bec"
WORK = os.path.join("build", "standalone")
GAME = os.path.join(WORK, "game")
GEN = os.path.join(WORK, "gen")
OBJ = os.path.join(WORK, "3ds")
ROMFS = os.path.join("build", "romfs")         # named in config/nsmbw3ds_full.rsf
PART, DATA = 0x50000, 0x28000                # where the packed image has its partition

HOW_TO_EXTRACT = """
  In Dolphin (dolphin-emu.org), with your own copy of the game:
    1. right-click the game > Properties > Filesystem
    2. right-click "Data Partition" > Extract Files... and pick an empty folder
    3. drop that folder on this program"""


class Stop(Exception):
    pass


def step(n, text):
    print(f"\n[{n}/5] {text}", flush=True)


def run(cmd, what, **kw):
    r = subprocess.run(cmd, capture_output=True, text=True, errors="replace", **kw)
    if r.returncode:
        raise Stop(f"{what} failed:\n{(r.stdout + r.stderr)[-3000:]}")
    return r.stdout


def find_extracted(folder):
    for d in [folder] + sorted(glob.glob(os.path.join(glob.escape(folder), "*", ""))):
        if os.path.isfile(os.path.join(d, "sys", "main.dol")) and os.path.isdir(os.path.join(d, "files")):
            return d
    raise Stop("this folder is not an extracted disc: it has no sys\\main.dol and files\\." + HOW_TO_EXTRACT)


def open_disc(path):
    """Returns the folder with sys/ and files/."""
    if os.path.isdir(path):
        return find_extracted(path)
    with open(path, "rb") as f:
        hdr = f.read(0x62)
    if hdr[:4] in (b"WBFS", b"RVZ\x01", b"WIA\x01", b"CISO") or hdr[:4] == b"\x01\xc0\x0b\xb1":
        raise Stop("this is a compressed disc image." + HOW_TO_EXTRACT)
    if len(hdr) < 0x62 or hdr[0x18:0x1C] != b"\x5d\x1c\x9e\xa3":
        raise Stop("this file is not a Wii disc image.")
    if not hdr[0x60] or not hdr[0x61]:
        raise Stop("this disc image is encrypted, like every direct copy of a disc." + HOW_TO_EXTRACT)
    shutil.rmtree(GAME, ignore_errors=True)
    extract_disc.extract(extract_disc.Disc(path), GAME)
    return GAME


def check_version(game):
    with open(os.path.join(game, "sys", "boot.bin"), "rb") as f:
        head = f.read(8)
    with open(os.path.join(game, "sys", "main.dol"), "rb") as f:
        sha = hashlib.sha1(f.read()).hexdigest()
    if head[:6] != GAME_ID or sha != DOL_SHA1:
        raise Stop(f"wrong game version: this is {head[:6].decode('ascii', 'replace')} revision {head[7]}.\n"
                   "  Only the American release, SMNE01 revision 2, works.")


def pack_disc(game, out):
    """Writes an unencrypted image with only the files, back to back. A disc is
    4.7 GB with its padding, too much for a CIA."""
    def data(name):
        with open(os.path.join(game, "sys", name), "rb") as f:
            return f.read()

    def align(n, a):
        return (n + a - 1) & -a

    boot, bi2, dol, fst = bytearray(data("boot.bin")[:0x440]), data("bi2.bin"), data("main.dol"), bytearray(data("fst.bin"))
    n = struct.unpack_from(">I", fst, 8)[0]
    names = n * 12
    dol_off = 0x3000
    fst_off = align(dol_off + len(dol), 0x100)
    pos = align(fst_off + len(fst), 0x8000)
    files, stack = [], [(n, os.path.join(game, "files"))]
    for i in range(1, n):
        while i >= stack[-1][0]:
            stack.pop()
        kind, a, size = struct.unpack_from(">III", fst, i * 12)
        at = names + (kind & 0xFFFFFF)
        path = os.path.join(stack[-1][1], fst[at:fst.index(0, at)].decode("shift_jis"))
        if kind >> 24:
            stack.append((size, path))
            continue
        if not os.path.isfile(path) or os.path.getsize(path) != size:
            raise Stop(f"the extracted disc is damaged or changed: {path}")
        files.append((path, pos))
        struct.pack_into(">I", fst, i * 12 + 4, pos >> 2)
        pos = align(pos + size, 0x20)
    struct.pack_into(">III", boot, 0x420, dol_off >> 2, fst_off >> 2, len(fst) >> 2)
    if struct.unpack_from(">I", boot, 0x42C)[0] < len(fst) >> 2:
        struct.pack_into(">I", boot, 0x42C, len(fst) >> 2)

    base = PART + DATA
    with open(out, "wb") as w:
        def put(off, b):
            w.seek(off)
            w.write(b)
        head = bytearray(boot[:0x62])
        head[0x60] = head[0x61] = 1                               # no hashes, not encrypted
        put(0, head)
        put(0x40000, struct.pack(">II", 1, 0x40020 >> 2))         # one partition ...
        put(0x40020, struct.pack(">II", PART >> 2, 0))            # ... with the game
        put(PART + 0x2B8, struct.pack(">I", DATA >> 2))
        put(base, boot)
        put(base + 0x440, bi2[:0x2000])
        put(base + dol_off, dol)
        put(base + fst_off, fst)
        for path, off in files:
            w.seek(base + off)
            with open(path, "rb") as f:
                shutil.copyfileobj(f, w, 1 << 20)
        w.truncate(base + pos)


class Kit:
    def __init__(self, path):
        path = os.path.abspath(path)
        arm = os.path.join(path, "devkitARM")
        self.gcc = os.path.join(arm, "bin", "arm-none-eabi-gcc.exe")
        self.ctru = os.path.join(path, "libctru")
        self.bin = os.path.join(path, "bin")
        # nothing of an installed devkitPro may get in
        self.env = {k: v for k, v in os.environ.items()
                    if not k.upper().startswith(("DEVKIT", "GCC_", "C_INCLUDE", "CPATH", "LIBRARY_PATH", "COMPILER_PATH"))}
        self.env["PATH"] = os.path.join(arm, "bin") + os.pathsep + self.bin + os.pathsep + \
            os.path.join(os.environ["SystemRoot"], "System32")

    def tool(self, name):
        return os.path.join(self.bin, name + ".exe")


ARCH = ["-march=armv6k", "-mtune=mpcore", "-mfloat-abi=hard", "-mtp=soft"]
CFLAGS = ["-w", "-O2", "-DRT_LAZY_RAM", "-DRT_SMALL_CODE", "-std=gnu11", "-mword-relocations",
          "-ffunction-sections", *ARCH, "-Iruntime/include", "-I" + GEN, "-I" + OBJ, "-D__3DS__", "-DRT_NO_TRACE"]
GENFLAGS = ["-Os", "-fno-ivopts", "-fno-tree-sra"]


def jobs():
    """One compiler per CPU, but no more than the memory holds."""
    class Mem(ctypes.Structure):
        _fields_ = [("len", ctypes.c_ulong), ("load", ctypes.c_ulong)] + \
                   [(k, ctypes.c_ulonglong) for k in ("total", "avail", "a", "b", "c", "d", "e")]
    m = Mem()
    m.len = ctypes.sizeof(m)
    ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m))
    return max(1, min(os.cpu_count() or 1, int(m.avail / (600 << 20))))


def compile_all(kit):
    shutil.rmtree(OBJ, ignore_errors=True)
    os.makedirs(OBJ)
    objs = []
    for src in sorted(glob.glob("runtime/src/*.v.pica")):
        name = os.path.basename(src)[:-len(".v.pica")]
        shbin, asm = os.path.join(OBJ, name + ".shbin"), os.path.join(OBJ, name + ".s")
        run([kit.tool("picasso"), "-o", shbin, src], name, env=kit.env)
        text = run([kit.tool("bin2s"), "-a", "4", "-H", os.path.join(OBJ, name + "_shbin.h"), shbin], name, env=kit.env)
        with open(asm, "w", newline="\n") as f:
            f.write(text)
        objs.append(os.path.join(OBJ, name + ".shbin.o"))
        run([kit.gcc, "-x", "assembler-with-cpp", *ARCH, "-c", asm, "-o", objs[-1]], name, env=kit.env)

    def cc(src):
        obj = os.path.join(OBJ, os.path.basename(src)[:-2] + ".o")
        extra = GENFLAGS if os.path.basename(src).startswith("ppc_recomp_") else []
        run([kit.gcc, *CFLAGS, *extra, "-I" + os.path.join(kit.ctru, "include"), "-c", src, "-o", obj], src, env=kit.env)
        return obj

    # the big files first, so that no CPU waits for one at the end
    srcs = sorted(glob.glob("runtime/src/*.c") + glob.glob(os.path.join(GEN, "*.c")), key=os.path.getsize, reverse=True)
    n = jobs()
    with ThreadPoolExecutor(n) as ex:
        todo = [ex.submit(cc, s) for s in srcs]
        try:
            for i, t in enumerate(as_completed(todo), 1):
                objs.append(t.result())
                print(f"\r      {i} of {len(srcs)} files, {n} at a time ", end="", flush=True)
        except BaseException:
            ex.shutdown(cancel_futures=True)
            raise
    print()
    return sorted(objs)


def link(kit, objs):
    elf = os.path.join(OBJ, "nsmbw3ds.elf")
    rsp = os.path.join(OBJ, "objs.rsp")
    with open(rsp, "w") as f:
        f.write("\n".join(o.replace("\\", "/") for o in objs))
    run([kit.gcc, "-specs=3dsx.specs", *ARCH, "-Wl,--gc-sections", "-Wl,--wrap=__system_allocateHeaps",
         "@" + rsp, "-L" + os.path.join(kit.ctru, "lib"), "-lcitro3d", "-lctru", "-lm", "-o", elf], "linking", env=kit.env)
    return elf


def package(kit, elf, out):
    smdh, cxi, cia = (os.path.join(OBJ, "nsmbw3ds" + e) for e in (".smdh", ".cxi", ".cia"))
    run([kit.tool("smdhtool"), "--create", "New Super Mario Bros. Wii", "Nintendo 3DS port", "nsmbw3ds",
         os.path.join("assets", "icon.png"), smdh], "the icon", env=kit.env)
    run([kit.tool("makerom"), "-f", "cxi", "-o", cxi, "-rsf", "config/nsmbw3ds_full.rsf", "-target", "t", "-elf", elf,
         "-icon", smdh, "-banner", "assets/banner.bnr"], "makerom", env=kit.env)
    run([kit.tool("makerom"), "-f", "cia", "-o", cia, "-content", cxi + ":0:0"], "makerom", env=kit.env)
    os.remove(cxi)
    part = out + ".part"
    shutil.copyfile(cia, part)
    os.replace(part, out)


def clean():
    for d in (GAME, GEN, OBJ, ROMFS):
        shutil.rmtree(d, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("disc")
    ap.add_argument("out")
    ap.add_argument("--kit", required=True)
    ap.add_argument("--keep", action="store_true", help="keep the intermediate files")
    args = ap.parse_args()
    disc, out = os.path.abspath(args.disc), os.path.abspath(args.out)
    kit = Kit(args.kit)
    os.chdir(ROOT)
    t0 = time.time()
    try:
        if shutil.disk_usage(ROOT).free < 2 << 30:
            raise Stop("not enough free disk space: 2 GB are needed.")
        clean()
        step(1, "Reading the disc")
        game = open_disc(disc)
        check_version(game)
        os.makedirs(ROMFS)
        pack_disc(game, os.path.join(ROMFS, "game.iso"))
        step(2, "Translating the game code (1 to 3 minutes)")
        run([sys.executable, "-m", "recomp", game, GEN], "translating the game code")
        shutil.copyfile(os.path.join(GEN, "rel_image.bin"), os.path.join(ROMFS, "rel_image.bin"))
        step(3, "Compiling (the longest step)")
        objs = compile_all(kit)
        step(4, "Linking")
        elf = link(kit, objs)
        step(5, "Making the CIA")
        package(kit, elf, out)
    except Stop as e:
        print(f"\nSTOPPED: {e}", flush=True)
        return 1
    except SystemExit as e:
        print(f"\nSTOPPED: {e}", flush=True)
        return 1
    except OSError as e:
        print(f"\nSTOPPED: {e}", flush=True)
        return 1
    finally:
        if not args.keep:
            clean()                          # no game data stays behind
    print(f"\nDONE in {int(time.time() - t0) // 60} min {int(time.time() - t0) % 60} s\n  {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
