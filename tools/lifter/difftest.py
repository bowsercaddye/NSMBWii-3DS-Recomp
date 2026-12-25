"""Differential test for recomp/lift.py.

Needs binutils-powerpc-linux-gnu (the assembler) and a host gcc.

Both variants are built against *this* copy of harness.c, so they see exactly
the same guest memory. If a change to the runtime headers stops the reference
tree from compiling against it, move the reference to a commit that does.

Generates random PowerPC programs, lifts each with two checkouts of the
recompiler, compiles both with the real runtime headers, runs both on the same
random guest state and compares every observable byte afterwards.

    python3 difftest.py <ref_tree> <new_tree> [count] [--keep]

Each tree is a checkout of the project (a git worktree for the reference).
"""
import os, random, struct, subprocess, sys, tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gen_prog

HERE = os.path.dirname(os.path.abspath(__file__))
BASE = 0x80004000

def sh(*a, **k):
    r = subprocess.run(a, capture_output=True, text=True, cwd=k.pop("cwd", HERE), **k)
    return r

LIFT = r'''
import struct, sys
sys.path.insert(0, %(tree)r)
from recomp.ppc import Insn
from recomp.analyze import Function, _labels
from recomp.lift import lift_function
BASE = %(base)d
blob = open(sys.argv[1], "rb").read()
words = list(struct.unpack(">%%dI" %% (len(blob)//4), blob))
entry, callee, end = int(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4])
insns = [Insn(BASE + 4*i, w) for i, w in enumerate(words)]
class P:
    def stream_at(self, a):
        i = max(0, min((a - BASE)//4, len(insns)-1)); return insns, i
fn = Function(BASE+entry, BASE+end, insns[entry//4:end//4])
_labels(fn)
out = lift_function(P(), fn, {BASE+entry, BASE+callee}, {}, ())
open(sys.argv[5], "w").write("\n".join(out) + "\n")
'''

def build(tree, asm, workdir, tag):
    """Lift the program in `asm` with the recompiler in `tree`, build it."""
    o, binf = f"{workdir}/{tag}.o", f"{workdir}/{tag}.bin"
    r = sh("powerpc-linux-gnu-as", "-mbroadway", "-mregnames", "-o", o, asm)
    if r.returncode:
        return None, "assembler: " + r.stderr[:400]
    sh("powerpc-linux-gnu-objcopy", "-O", "binary", "-j", ".text", o, binf)
    syms = {}
    for line in sh("powerpc-linux-gnu-nm", o).stdout.splitlines():
        p = line.split()
        if len(p) == 3:
            syms[p[2]] = int(p[0], 16)
    lifter = f"{workdir}/lift_{tag}.py"
    open(lifter, "w").write(LIFT % {"tree": tree, "base": BASE})
    gen = f"{workdir}/gen_{tag}.c"
    r = sh(sys.executable, "-I", lifter, binf, str(syms["k"]), str(syms["f_callee"]),
           str(syms["k_end"]), gen)
    if r.returncode:
        return None, "lifter: " + r.stderr[-1500:]
    # functions were called f_XXXXXXXX before they had parameters (regflow.py)
    pre = "x" if "void x_" in open(gen).read() else "f"
    exe = f"{workdir}/run_{tag}"
    r = sh("gcc", "-O2", "-std=gnu11", "-w",
           "-I", f"{tree}/runtime/include",
           f"-DENTRY_SYM={pre}_{BASE + syms['k']:08X}",
           f"-DCALLEE_SYM={pre}_{BASE + syms['f_callee']:08X}",
           f'-DGEN_FILE="{gen}"', f"{HERE}/harness.c", "-o", exe, "-lm")
    if r.returncode:
        return None, "cc: " + r.stderr[-1500:]
    return exe, None

def main():
    ref_tree = os.path.abspath(sys.argv[1])
    new_tree = os.path.abspath(sys.argv[2])
    count = int(sys.argv[3]) if len(sys.argv) > 3 else 200
    work = tempfile.mkdtemp(prefix="difftest_")
    rng = random.Random(0xC0FFEE)
    bad = 0
    for n in range(count):
        body = gen_prog.prog(rng, rng.randrange(8, 40))
        asm = f"{work}/p.s"
        open(asm, "w").write(
            "\t.text\n\t.globl k\nk:\n" + "\n".join(body) +
            "\nk_end:\nf_callee:\n\tblr\n")
        outs = {}
        for tag, tree in (("ref", ref_tree), ("new", new_tree)):
            exe, err = build(tree, asm, work, tag)
            if err:
                print(f"[{n}] BUILD FAILED ({tag}): {err}")
                open(f"fail_{n}.s", "w").write(open(asm).read())
                bad += 1
                outs = None
                break
            outs[tag] = exe
        if not outs:
            continue
        for seed in (1, 2, 3, 4, 5):
            ra, rb = sh(outs["ref"], str(seed)), sh(outs["new"], str(seed))
            a, b = ra.stdout, rb.stdout
            if a != b or ra.returncode != rb.returncode:
                print(f"[{n}] MISMATCH at seed {seed} "
                      f"(exit {ra.returncode}/{rb.returncode}, "
                      f"{len(a)}/{len(b)} bytes)")
                for la, lb in zip(a.splitlines(), b.splitlines()):
                    if la != lb:
                        print(f"   ref {la}   new {lb}")
                open(f"fail_{n}.s", "w").write(open(asm).read())
                bad += 1
                break
        if (n + 1) % 25 == 0:
            print(f"  {n+1}/{count} programs, {bad} bad", flush=True)
    print(f"\n{count} programs x 5 seeds: {'OK' if not bad else str(bad) + ' FAILURES'}")
    return 1 if bad else 0

if __name__ == "__main__":
    sys.exit(main())
