"""Lift the kernels in kernels.s to C, compile for ARMv6k, and count the
instructions GCC produces for each.  Any lifter change can be measured by
running this before and after."""
import os, re, struct, subprocess, sys
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, ROOT)
from recomp.ppc import Insn
from recomp.analyze import Function
from recomp.lift import lift_function
from recomp.analyze import _labels

HERE = os.path.dirname(os.path.abspath(__file__))
BASE = 0x80004000          # outside SDK_RANGE, so hw_func stays off

def sh(*a, **k):
    return subprocess.run(a, capture_output=True, text=True, cwd=HERE, **k)

sh("powerpc-linux-gnu-as", "-mbroadway", "-mregnames", "-o", "kernels.o", "kernels.s")
sh("powerpc-linux-gnu-objcopy", "-O", "binary", "-j", ".text", "kernels.o", "kernels.bin")
blob = open(os.path.join(HERE, "kernels.bin"), "rb").read()
words = list(struct.unpack(">%dI" % (len(blob) // 4), blob))

syms = {}
for line in sh("powerpc-linux-gnu-nm", "kernels.o").stdout.splitlines():
    p = line.split()
    if len(p) == 3:
        syms[p[2]] = int(p[0], 16)
names = sorted({n[:-4] for n in syms if n.endswith("_end")}, key=lambda n: syms[n])

class Prog:
    def __init__(self, insns): self.insns_list = insns
    def stream_at(self, addr):
        idx = max(0, min((addr - BASE) // 4, len(self.insns_list) - 1))
        return self.insns_list, idx

all_insns = [Insn(BASE + 4 * i, w) for i, w in enumerate(words)]
prog = Prog(all_insns)
starts = {BASE + syms[n] for n in names}

src = ['#include "ppc_context.h"', "jmp_buf *rt_save_context(PPCContext *c);", ""]
for n in names:
    a, b = syms[n], syms[n + "_end"]
    fn = Function(BASE + a, BASE + b, all_insns[a // 4:b // 4])
    _labels(fn)                    # the real pipeline does this; goto vs indirect call
    src += lift_function(prog, fn, starts, {}, ())
    src.append("")
open(os.path.join(HERE, "gen.c"), "w").write("\n".join(src) + "\n")

CC = ["arm-none-eabi-gcc", "-O2", "-std=gnu11", "-march=armv6k", "-mtune=mpcore",
      "-mfpu=vfp", "-mfloat-abi=hard", "-marm", "-c",
      "-I", ROOT + "/runtime/include", "-o", "gen.o", "gen.c"] + sys.argv[1:]
r = sh(*CC)
if r.returncode:
    print(r.stderr[:3000]); sys.exit(1)

dis = sh("arm-none-eabi-objdump", "-d", "gen.o").stdout
counts, cur = {}, None
for line in dis.splitlines():
    m = re.match(r"^[0-9a-f]+ <(f_[0-9A-F]+)>:", line)
    if m: cur = m.group(1); counts[cur] = [0, 0, 0]
    elif cur and re.match(r"^\s+[0-9a-f]+:\s+[0-9a-f]+\s+\S", line):
        counts[cur][0] += 1
        op = line.split("\t")[2].split()[0] if len(line.split("\t")) > 2 else ""
        if re.match(r"^(ldr|ldrb|ldrh|ldrsb|ldrsh|ldm|vldr)", op): counts[cur][1] += 1
        if re.match(r"^(str|strb|strh|stm|vstr)", op): counts[cur][2] += 1

print(f"{'kernel':<10} {'insns':>6} {'loads':>6} {'stores':>7}")
tot = [0, 0, 0]
for n in names:
    k = "f_%08X" % (BASE + syms[n])
    c = counts.get(k, [0, 0, 0])
    print(f"{n:<10} {c[0]:>6} {c[1]:>6} {c[2]:>7}")
    tot = [t + x for t, x in zip(tot, c)]
print(f"{'TOTAL':<10} {tot[0]:>6} {tot[1]:>6} {tot[2]:>7}")
