"""Makes dist/NSMBWii-3DS-Builder.exe, the drag-and-drop builder for releases.

    python tools/builder/make_builder.py <python-3.x-embed-amd64.zip>

Needs devkitPro (3ds-dev), tools/bin/makerom.exe, Pillow for the icon and the C#
compiler of Windows. Packs only files that git tracks, so nothing of the game.
"""
import glob
import os
import subprocess
import sys
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DKP = os.environ.get("DEVKITPRO", "")
if not DKP[1:2] == ":":
    DKP = r"C:\devkitPro"
CSC = os.path.join(os.environ["SystemRoot"], r"Microsoft.NET\Framework64\v4.0.30319\csc.exe")
SRC = ("recomp/", "runtime/", "config/", "assets/", "third_party/", "tools/extract_disc.py", "tools/builder/", "README.md")
NEVER = (".iso", ".wbfs", ".rvz", ".dol", ".rel", ".arc", ".cia", ".cxi", ".elf", ".3dsx")


def toolchain():
    arm = os.path.join(DKP, "devkitARM")
    ver = os.path.basename(glob.glob(os.path.join(arm, "lib/gcc/arm-none-eabi/*"))[0])
    lib, exe, t = f"lib/gcc/arm-none-eabi/{ver}", f"libexec/gcc/arm-none-eabi/{ver}", "arm-none-eabi"
    want = ["bin/arm-none-eabi-gcc.exe", f"{exe}/cc1.exe", f"{exe}/collect2.exe", f"{exe}/liblto_plugin.dll",
            f"{t}/bin/as.exe", f"{t}/bin/ld.exe", f"{t}/lib/3dsx.*", f"{t}/lib/armv6k/fpu/*", f"{lib}/*.specs",
            f"{lib}/armv6k/fpu/*", f"{lib}/include/**", f"{lib}/include-fixed/**", f"{t}/include/**"]
    for w in want:
        found = [p for p in glob.glob(os.path.join(arm, w), recursive=True) if os.path.isfile(p)]
        if not found:
            sys.exit(f"not found in devkitARM: {w}")
        for p in found:
            rel = os.path.relpath(p, arm).replace("\\", "/")
            if "/include/c++/" not in rel and "stdc++" not in rel and "supc++" not in rel:
                yield p, "devkitARM/" + rel
    for p in glob.glob(os.path.join(DKP, "libctru/include/**"), recursive=True):
        if os.path.isfile(p):
            yield p, "libctru/" + os.path.relpath(p, os.path.join(DKP, "libctru")).replace("\\", "/")
    for n in ("libctru.a", "libcitro3d.a"):
        yield os.path.join(DKP, "libctru/lib", n), "libctru/lib/" + n
    for n in ("picasso", "bin2s", "smdhtool"):
        yield os.path.join(DKP, "tools/bin", n + ".exe"), f"bin/{n}.exe"
    for p in glob.glob(os.path.join(DKP, "licenses/*/*")):
        yield p, "licenses/" + os.path.relpath(p, os.path.join(DKP, "licenses")).replace("\\", "/")


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    os.chdir(ROOT)
    os.makedirs("dist", exist_ok=True)
    kit = "build/kit.zip"
    os.makedirs("build", exist_ok=True)
    with zipfile.ZipFile(kit, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for p, name in toolchain():
            z.write(p, name)
        z.write("tools/bin/makerom.exe", "bin/makerom.exe")
        z.write("tools/builder/LICENSES.txt", "LICENSES.txt")
        with zipfile.ZipFile(sys.argv[1]) as py:
            for n in py.namelist():
                data = py.read(n)
                if n.endswith("._pth"):
                    data += b"\r\n..\\src\r\n"          # where `-m recomp` is
                z.writestr("python/" + n, data)
        for n in subprocess.check_output(["git", "ls-files", "-z"], text=True).split("\0"):
            if n.startswith(SRC):
                if n.lower().endswith(NEVER):
                    sys.exit(f"game or build file in git: {n}")
                z.write(n, "src/" + n)
    from PIL import Image
    Image.open("assets/icon.png").convert("RGBA").save("build/builder.ico", sizes=[(16, 16), (32, 32), (48, 48)])
    out = "dist\\NSMBWii-3DS-Builder.exe"
    subprocess.check_call([CSC, "/nologo", "/optimize", "/target:exe", "/platform:x64", "/out:" + out,
                           "/win32icon:build\\builder.ico", "/resource:build\\kit.zip,kit.zip",
                           "/r:System.IO.Compression.dll", "/r:System.IO.Compression.FileSystem.dll",
                           "/r:System.Windows.Forms.dll", "tools\\builder\\builder.cs"])
    print(f"{out}: {os.path.getsize(out) / 1e6:.0f} MB")


if __name__ == "__main__":
    main()
