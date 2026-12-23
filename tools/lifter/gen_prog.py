"""Random PowerPC program generator for the lifter differential test.

Every program is straight-line or forward-branching, so it terminates, and it
ends in blr.  Addresses are unconstrained: the harness maps every page of
g_memmap onto one scratch page, so any guest address is valid and both lifter
variants see identical aliasing.
"""
import random

GPR = [3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 30, 31]
CRF = [0, 1, 2, 6, 7]

def anchor(reg):
    """Force a base register into the low 1 MiB of the harness's mapped region,
    so the access that follows is well inside it whatever the program did to the
    register. Without this a base in unmapped space plus a displacement lands
    somewhere different for the two accessor forms -- which is the one behaviour
    this change does alter, and is not what the test is for."""
    return ["\trlwinm r%d, r%d, 0, 12, 31" % (reg, reg),
            "\toris r%d, r%d, 0x8000" % (reg, reg),
            # and off the first page, so a negative displacement stays in too
            "\tori r%d, r%d, 0x1000" % (reg, reg)]


def prog(rng, n=24, callee="f_callee", with_calls=True):
    # see below: a program may open with a hardware base, which puts the whole
    # function on the checked accessors
    """Return a list of asm lines plus the set of forward label numbers used."""
    lines, pending = [], []
    nlab = 0
    # A function that computes any hardware address is lifted with the checked
    # accessors throughout (Lifter.hw_func), which is 44,365 sites in the game
    # and a different code path for every access. Half the programs open with
    # one so that path is covered, and some then read through it, which the
    # lifter recognises as a constant hardware base and routes to mmio_*.
    if rng.random() < 0.5:
        hw = rng.choice(GPR)
        lines.append("\tlis r%d, 0xCC01" % hw)
        if rng.random() < 0.5:
            lines.append("\tlwz r%d, 0x24(r%d)" % (rng.choice(GPR), hw))
            lines.append("\tstw r%d, 0x28(r%d)" % (rng.choice(GPR), hw))
    for k in range(n):
        # close any label whose turn has come
        for lab in [l for l, at in pending if at == k]:
            lines.append("%d:" % lab)
        pending = [(l, at) for l, at in pending if at != k]
        d, a, b = (rng.choice(GPR) for _ in range(3))
        f = rng.choice(CRF)
        # a bounded backward loop: the lifter emits rt_poll there, which is one
        # of the points a CR local has to be flushed and re-read
        if rng.random() < 0.08 and k + 4 < n:
            nlab += 1
            lines += ["\tli r%d, %d" % (rng.choice(GPR), rng.randrange(1, 4)),
                      "\tmtctr r%d" % rng.choice(GPR),
                      "\tli r9, 3", "\tmtctr r9", "%d:" % nlab]
            for _ in range(rng.randrange(1, 4)):
                d2, a2 = rng.choice(GPR), rng.choice(GPR)
                lines.append(rng.choice([
                    "\tadd. r%d, r%d, r%d" % (d2, a2, rng.choice(GPR)),
                    "\tcmpw cr%d, r%d, r%d" % (rng.choice(CRF), a2, rng.choice(GPR)),
                    "\n".join(anchor(a2) + ["\tlwz r%d, 0(r%d)" % (d2, a2)]),
                    "\n".join(anchor(a2) + ["\tstw r%d, 4(r%d)" % (d2, a2)])]))
            lines.append("\tbdnz %db" % nlab)
            continue
        pick = rng.randrange(20 if with_calls else 19)
        if pick == 0:
            lines.append("\tadd%s r%d, r%d, r%d" % (rng.choice(["", "."]), d, a, b))
        elif pick == 1:
            lines.append("\tsubf%s r%d, r%d, r%d" % (rng.choice(["", "."]), d, a, b))
        elif pick == 2:
            lines.append("\t%s%s r%d, r%d, r%d" % (rng.choice(["and", "or", "xor"]),
                                                   rng.choice(["", "."]), d, a, b))
        elif pick == 3:
            lines.append("\taddi r%d, r%d, %d" % (d, a, rng.randrange(-32768, 32768)))
        elif pick == 4:
            lines.append("\t%s r%d, r%d, %d" % (rng.choice(["andi.", "ori", "xori"]),
                                                d, a, rng.randrange(0, 65536)))
        elif pick == 5:
            lines.append("\t%s r%d, r%d, %d" % (rng.choice(["slwi", "srwi", "srawi"]),
                                                d, a, rng.randrange(0, 32)))
        elif pick == 6:
            lines.append("\trlwinm%s r%d, r%d, %d, %d, %d" % (
                rng.choice(["", "."]), d, a, rng.randrange(32),
                *sorted((rng.randrange(32), rng.randrange(32)))))
        elif pick == 7:
            lines.append("\tcmp%s cr%d, r%d, r%d" % (rng.choice(["w", "lw"]), f, a, b))
        elif pick == 8:
            lines.append("\tcmp%si cr%d, r%d, %d" % (rng.choice(["w", "lw"]), f, a,
                                                     rng.randrange(0, 32768)))
        elif pick == 9:
            lines += anchor(a)
            lines.append("\t%s r%d, %d(r%d)" % (
                rng.choice(["lwz", "lhz", "lha", "lbz"]), d, rng.randrange(-4, 5) * 4, a))
        elif pick == 10:
            lines += anchor(a)
            lines.append("\t%s r%d, %d(r%d)" % (
                rng.choice(["stw", "sth", "stb"]), d, rng.randrange(-4, 5) * 4, a))
        elif pick == 11 and k + 2 < n:
            nlab += 1
            lines.append("\t%s cr%d, %df" % (rng.choice(
                ["beq", "bne", "blt", "bgt", "ble", "bge"]), f, nlab))
            pending.append((nlab, rng.randrange(k + 1, n)))
        elif pick == 12:
            if rng.random() < .25:
                lines.append("\tmfcr r%d" % d)
            elif rng.random() < .15:
                lines.append("\tmtcrf %d, r%d" % (rng.randrange(1, 256), a))
            else:
                lines.append("\t%s%s r%d, r%d" % (
                    rng.choice(["neg", "extsb", "extsh", "cntlzw"]),
                    rng.choice(["", "."]), d, a))
        elif pick == 13:                       # CR logical ops, via crbit()
            lines.append("\t%s %d, %d, %d" % (
                rng.choice(["crand", "cror", "crxor", "crnand", "crnor", "creqv",
                            "crandc", "crorc"]),
                rng.randrange(32), rng.randrange(32), rng.randrange(32)))
        elif pick == 14:
            lines.append("\tmcrf cr%d, cr%d" % (rng.choice(CRF), rng.choice(CRF)))
        elif pick == 15:
            lines.append("\tmcrxr cr%d" % rng.choice(CRF))
        elif pick == 16:                       # float compares write a CR field
            lines += anchor(a)
            lines.append("\t%s f%d, %d(r%d)" % (rng.choice(["lfs", "lfd"]),
                                               rng.randrange(8), rng.randrange(-2, 3) * 8, a))
        elif pick == 17:
            lines.append("\t%s cr%d, f%d, f%d" % (rng.choice(["fcmpu", "fcmpo"]),
                                                  rng.choice(CRF), rng.randrange(8),
                                                  rng.randrange(8)))
        elif pick == 18:
            if rng.random() < 0.5:
                lines += anchor(a)
                lines.append("\t%s f%d, %d(r%d)" % (rng.choice(["stfs", "stfd"]),
                                                   rng.randrange(8), rng.randrange(-2, 3) * 8, a))
            else:
                # the rc form writes cr1 from the FPSCR exception bits
                fd, fa, fb = (rng.randrange(8) for _ in range(3))
                lines.append(rng.choice([
                    "\tfadds. f%d, f%d, f%d" % (fd, fa, fb),
                    "\tfmuls. f%d, f%d, f%d" % (fd, fa, fb),
                    "\tfsubs. f%d, f%d, f%d" % (fd, fa, fb),
                    "\tfabs. f%d, f%d" % (fd, fa),
                    "\tfneg. f%d, f%d" % (fd, fa),
                    "\tfmr. f%d, f%d" % (fd, fa)]))
        else:
            lines.append("\tbl %s" % callee)
        if len(lines) > 400:
            break
    for lab, _ in pending:
        lines.append("%d:" % lab)
    lines.append("\tblr")
    return lines
