"""Whole-program register liveness over the lifted C.

The lifter writes every guest register as a field of the context, so each
guest instruction ends in a store, and a store the C compiler can never drop:
as far as it can tell, whoever is called or returned to next might read it.
The PowerPC ABI says otherwise. r0, r3-r12, f0-f13, ctr and most of the
condition register are scratch, dead across every call and return except for
the few that carry arguments and results, and the lifter sees the entire
program, so it can work out exactly which those are.

This pass runs after every function has been lifted. It computes which scratch
registers ("lanes") each function reads on entry and which its callers read
after it returns, to a fixed point, and then holds the lanes in C locals: read
from the context on entry if live there, written back before a call or return
only if changed and wanted, read again after a call only if live.

The invariant is that a lane's local and its context field agree except where
the local is "dirty", and that a dirty lane is flushed before anything that
could read the field. Correctness needs no assumption about the ABI for direct
calls -- a register a caller really does read after a call stays live through
the callee. For indirect calls and calls from C the result set is INDIRECT_OUT,
widened by whatever any indirect call site is seen to read.

Reads come in two strengths. A "hard" read is one seen in the code. A callee's
reads (any argument register, if it is called indirectly or written in C) are
"soft": whatever was put there since the last call is flushed, but it does not keep the register alive across that call, because
nothing but a result survives one. Treating those as hard would make r3-r12
live nearly everywhere and undo the point of the pass.
"""
import re

# ------------------------------------------------------------------ lanes
LANES = [f"r{n}" for n in (0, *range(3, 13))]
LANES += [f"f{n}" for n in range(14)]
LANES += [f"p{n}" for n in range(14)]
LANES += [f"cr{n}" for n in range(8)]
LANES += ["ctr", "ca", "lr"]
BIT = {n: 1 << k for k, n in enumerate(LANES)}
ALL = (1 << len(LANES)) - 1


def bits(*names):
    m = 0
    for n in names:
        m |= BIT[n]
    return m


CR_ALL = bits(*(f"cr{n}" for n in range(8)))
KEPT = bits("cr2", "cr3", "cr4")             # callee-saved fields
# f2: small float pairs (nw4r VEC2) come back in f1 and f2
INDIRECT_OUT = bits("r3", "r4", "f1", "p1", "f2") | KEPT
# Second paired-single slots are never a result. Where one looks live after a
# call it is an uninitialised operand of a ps_sum or a merge.
NOT_RESULT = bits(*(f"p{n}" for n in range(2, 14)))
INDIRECT_IN = bits(*(f"r{n}" for n in range(3, 13)),
                   *(f"f{n}" for n in range(1, 9)),
                   *(f"p{n}" for n in range(1, 9)), "cr1", "lr") | KEPT

REF = re.compile(r"c->(?:r\[(\d+)\]|f\[(\d+)\]\.([du])|ps1\[(\d+)\]|cr\[(\d)\]|(ctr|ca|lr)\b)")
ASSIGN = re.compile(r"\s*=(?!=)")
CALL = re.compile(r"\b(\w+)\(\*?c(?=[,)])")
DIRECT = re.compile(r"f_([0-9A-F]{8})$")
GOTO = re.compile(r"goto (L_[0-9A-F]{8});")
LABEL = re.compile(r"(L_[0-9A-F]{8}):;")
# take the context but leave every lane as it was
TRANSPARENT = {"rt_poll", "ppc_fctiw", "ppc_mtmsr"}


def lane_of(m):
    r, f, _, p, cr, sp = m.groups()
    if r is not None:
        return BIT.get("r" + r), "r_" + r
    if f is not None:
        return BIT.get("f" + f), "f_" + f
    if p is not None:
        return BIT.get("p" + p), "p_" + p
    if cr is not None:
        return BIT["cr" + cr], "cr_" + cr
    return BIT[sp], sp + "_"


FIELD = {}
LOCAL = {}
CTYPE = {}
for _n in LANES:
    if _n.startswith("cr"):
        FIELD[BIT[_n]], LOCAL[BIT[_n]], CTYPE[BIT[_n]] = f"c->cr[{_n[2:]}]", f"cr_{_n[2:]}", "crf_t"
    elif _n in ("ctr", "ca", "lr"):
        FIELD[BIT[_n]], LOCAL[BIT[_n]], CTYPE[BIT[_n]] = f"c->{_n}", f"{_n}_", "uint32_t"
    elif _n[0] == "r":
        FIELD[BIT[_n]], LOCAL[BIT[_n]], CTYPE[BIT[_n]] = f"c->r[{_n[1:]}]", f"r_{_n[1:]}", "uint32_t"
    elif _n[0] == "f":
        FIELD[BIT[_n]], LOCAL[BIT[_n]], CTYPE[BIT[_n]] = f"c->f[{_n[1:]}].d", f"f_{_n[1:]}", "double"
    else:
        FIELD[BIT[_n]], LOCAL[BIT[_n]], CTYPE[BIT[_n]] = f"c->ps1[{_n[1:]}]", f"p_{_n[1:]}", "double"


def each(mask):
    while mask:
        b = mask & -mask
        yield b
        mask ^= b


# -------------------------------------------------------------- statements
class Op:
    """One statement. `start`/`end` index into its line."""
    __slots__ = ("start", "end", "use", "defs", "kill", "call", "target",
                 "hard", "soft", "clear", "scope", "cond", "goto", "ret")

    def __init__(self, start, end):
        self.start, self.end = start, end
        self.use = self.defs = self.kill = 0
        self.call = None        # helper or function name taking the context
        self.target = None      # guest address of a direct callee
        self.hard = 0           # what the call reads through the context
        self.soft = 0           # what it might
        self.clear = False      # and whether it leaves every lane alone
        self.scope = ALL        # the lanes it can touch at all
        self.cond = False
        self.goto = None
        self.ret = False


def call_reads(name):
    """(hard reads, soft reads, leaves the lanes alone) of a helper."""
    if name.startswith(("hle_savegpr_", "hle_restgpr_", "hle_savefpr_", "hle_restfpr_")):
        return BIT["r11"], 0, True
    if name == "hle_nop" or name.startswith(("hook_", "skip_")):    # hooks run on entry
        return 0, 0, True
    if name == "hle_OSRestoreInterrupts":
        return BIT["r3"], BIT["lr"], False
    if name in ("ppc_get_cr", "ppc_set_cr"):
        return KEPT, CR_ALL, False
    if name.startswith("ppc_") and name != "ppc_call_indirect":
        return 0, ALL, False
    return 0, INDIRECT_IN, False


def scan_refs(op, text):
    """Uses and defs of one statement. Uses are taken to come first."""
    for m in REF.finditer(text):
        b, _ = lane_of(m)
        if not b:
            continue
        rest = text[m.end():]
        if ASSIGN.match(rest):
            op.defs |= b
            op.kill |= b
        elif rest.startswith("--") or re.match(r"\s*[|&+-]=|\.\w+ =(?!=)", rest):
            op.defs |= b
            op.use |= b
        else:
            op.use |= b


def parse_line(line, depth):
    """Split a line into statements. Returns (ops, depth)."""
    body = line.strip()
    if not body or body.startswith("/*") or body.startswith("L_"):
        return [], depth
    if body == "}":
        return [], depth - 1
    ops = []
    # psq: both arms of its if/else define the same lanes, so it is as good as
    # straight-line code
    both = " else {" in body
    cond = depth > 0
    pos = 0
    n = len(line)
    k = 0
    paren = 0
    started = 0
    while k < n:
        ch = line[k]
        if ch == "(":
            paren += 1
        elif ch == ")":
            paren -= 1
        if paren == 0 and ch in ";{}" or k == n - 1:
            text = line[started:k + 1]
            stripped = text.strip()
            if stripped not in ("", "{", "}", ";"):
                op = Op(started, k + 1)
                scan_refs(op, text)
                op.cond = cond
                g = GOTO.search(text)
                if g:
                    op.goto = g.group(1)
                # the only braceless conditionals are "if (x) goto/return"
                if re.search(r"\breturn;", text):
                    op.ret = True
                if stripped.startswith("if (") and (g or op.ret):
                    op.cond = True
                if text.lstrip().startswith("case "):
                    op.cond = True
                for m in CALL.finditer(text):
                    name = m.group(1)
                    if name in TRANSPARENT:
                        continue
                    assert op.call is None, line
                    op.call = name
                    op.hard, op.soft, op.clear = call_reads(name)
                    if name in ("ppc_get_cr", "ppc_set_cr"):
                        op.scope = CR_ALL
                    d = DIRECT.match(name)
                    if d:
                        op.target = int(d.group(1), 16)
                ops.append(op)
                if stripped.startswith("if (") and ch == "{" and not both:
                    cond = True
                if stripped.startswith("switch (") and ch == "{":
                    cond = True
            started = k + 1
        k += 1
    if body.endswith("{"):
        depth += 1
    return ops, depth


class Fn:
    __slots__ = ("start", "lines", "ops", "succ", "pred", "opaque", "live_in", "live_out",
                 "soft_in", "after", "soft_after", "refs", "callers")


def build(start, lines, opaque):
    """lines: the lifted function, header first, closing brace last."""
    f = Fn()
    f.start, f.lines, f.opaque = start, lines, opaque
    f.ops = []                  # (line index, Op)
    labels = {}
    depth = 0
    for k, line in enumerate(lines[1:], 1):
        if line.startswith("}"):
            break
        m = LABEL.match(line.strip())
        if m:
            labels[m.group(1)] = len(f.ops)
            continue
        ops, depth = parse_line(line, depth)
        f.ops += [(k, op) for op in ops]
    n = len(f.ops)              # index n is the exit
    f.succ = []
    f.refs = 0
    for k, (_, op) in enumerate(f.ops):
        f.refs |= op.use | op.defs
        if op.goto:
            s = [labels.get(op.goto, n)]
            if op.cond:
                s.append(k + 1)
        elif op.ret:
            s = [n, k + 1] if op.cond else [n]
        else:
            s = [k + 1]
        f.succ.append(s)
    f.live_in = f.soft_in = 0
    f.live_out = INDIRECT_OUT
    f.after = [0] * n
    f.soft_after = [0] * n
    f.callers = set()
    return f


def flow(f, fns):
    """Backward liveness of one function. Fills f.after and f.soft_after and
    returns what is hard and soft live on entry."""
    n = len(f.ops)
    before = [0] * (n + 1)
    soft = [0] * (n + 1)
    before[n] = f.live_out
    after, soft_after = f.after, f.soft_after
    changed = True
    while changed:
        changed = False
        for k in range(n - 1, -1, -1):
            op = f.ops[k][1]
            a = sa = 0
            for s in f.succ[k]:
                a |= before[s]
                sa |= soft[s]
            after[k], soft_after[k] = a, sa
            if op.call and not op.clear:
                g = fns.get(op.target)
                if g is not None:
                    # What the callee wants is soft here even though it was
                    # seen: a variadic function stores every argument
                    # register, passed or not. A register read after the call
                    # that no call returns has to come through it, so that one
                    # stays hard.
                    live = a if op.cond else a & ~(INDIRECT_OUT & ~KEPT)
                    sl = g.live_in | g.soft_in | (sa if op.cond else 0)
                else:
                    live = a & ~op.kill | op.hard
                    sl = op.soft | (sa if op.cond else sa & ~op.scope & ~op.kill)
            else:
                keep = -1 if op.cond else ~op.kill
                live, sl = a & keep | op.hard, sa & keep
            live |= op.use
            if live != before[k] or sl != soft[k]:
                before[k], soft[k] = live, sl
                changed = True
    return before[0], soft[0]


def analyse(fns):
    work = list(fns)
    queued = set(work)
    for f in fns.values():
        for _, op in f.ops:
            if op.call and op.target in fns:
                fns[op.target].callers.add(f.start)
    ind_out = INDIRECT_OUT
    while True:
        while work:
            a = work.pop()
            queued.discard(a)
            f = fns[a]
            li, si = flow(f, fns)
            if li != f.live_in or si != f.soft_in:
                f.live_in, f.soft_in = li, si
                for s in f.callers:
                    if s not in queued:
                        queued.add(s)
                        work.append(s)
            for k, (_, op) in enumerate(f.ops):
                g = fns.get(op.target) if op.call else None
                if g is not None and f.after[k] & ~g.live_out:
                    g.live_out |= f.after[k]
                    if g.start not in queued:
                        queued.add(g.start)
                        work.append(g.start)
        seen = 0
        for f in fns.values():
            for k, (_, op) in enumerate(f.ops):
                if op.call == "ppc_call_indirect":
                    seen |= f.after[k] & ~NOT_RESULT
        if not seen & ~ind_out:
            return ind_out
        ind_out |= seen
        for f in fns.values():
            if ind_out & ~f.live_out:
                f.live_out |= ind_out
                queued.add(f.start)
                work.append(f.start)


# ------------------------------------------------------------------ rewrite
FU_DEF = re.compile(r"c->f\[(\d+)\]\.u = (.*);")


def localise(text, lanes):
    """Context fields -> locals for the given lanes."""
    m = FU_DEF.search(text)
    if m and BIT.get("f" + m.group(1), 0) & lanes:
        text = (text[:m.start()] + f"c->f[{m.group(1)}].d = u2d({m.group(2)});" +
                text[m.end():])

    def sub(m):
        b, name = lane_of(m)
        if not b or not b & lanes:
            return m.group(0)
        if m.group(3) == "u":
            return f"d2u({name})"
        return name
    return REF.sub(sub, text)


def store(mask):
    return " ".join(f"{FIELD[b]} = {LOCAL[b]};" for b in each(mask))


def load(mask):
    return " ".join(f"{LOCAL[b]} = {FIELD[b]};" for b in each(mask))


def rewrite(f, fns):
    if f.opaque or not f.refs:
        return f.lines
    lanes = f.refs
    n = len(f.ops)
    # forward: which locals may differ from their field
    dirty = [0] * (n + 1)
    changed = True
    while changed:
        changed = False
        for k in range(n):
            op = f.ops[k][1]
            d = dirty[k]
            if op.call and not op.clear:
                out = op.defs | (d if op.cond else d & ~op.scope)
            else:
                out = d | op.defs
            for s in f.succ[k]:
                if out & ~dirty[s]:
                    dirty[s] |= out
                    changed = True
    by_line = {}
    for k, (ln, op) in enumerate(f.ops):
        by_line.setdefault(ln, []).append((k, op))
    out = [f.lines[0]]
    groups = {}
    for b in each(lanes):
        init = f" = {FIELD[b]}" if b & (f.live_in | f.soft_in) else ""
        groups.setdefault(CTYPE[b], []).append(LOCAL[b] + init)
    for t, names in groups.items():
        out.append(f"\t{t} {', '.join(names)};")
    for ln in range(1, len(f.lines)):
        line = f.lines[ln]
        if line.startswith("}"):
            # falling off the end returns
            m = store(dirty[n] & f.live_out & lanes) if n and not (
                f.ops[-1][1].ret or f.ops[-1][1].goto) else ""
            if m:
                out.append("\t" + m)
            out += f.lines[ln:]
            break
        if line.strip().startswith("/*") or ln not in by_line:
            out.append(line)
            continue
        res, pos = [], 0
        for k, op in by_line[ln]:
            res.append(line[pos:op.start])
            text = line[op.start:op.end]
            pos = op.end
            pre = post = ""
            if op.call:
                g = fns.get(op.target)
                reads = g.live_in | g.soft_in if g is not None else op.hard | op.soft
                if op.clear:
                    pre = store(dirty[k] & reads & lanes)
                else:
                    pre = store(dirty[k] & (reads | f.after[k]) & lanes & op.scope)
                    back = f.after[k] | f.soft_after[k] & INDIRECT_OUT
                    post = load(back & lanes & ~op.defs & op.scope)
            text = localise(text, lanes)
            if op.ret:
                m = store(dirty[k] & f.live_out & lanes)
                if m:
                    if re.search(r"\bif \(", text):
                        text = text.replace("return;", "{ " + m + " return; }")
                    else:
                        text = text.replace("return;", m + " return;")
            lead = text[:len(text) - len(text.lstrip())]
            res.append(lead + (pre + " " if pre else "") + text.lstrip() +
                       (" " + post if post else ""))
        res.append(line[pos:])
        out.append("".join(res))
    return out


def run(bodies, opaque):
    """bodies: {start: lines}. Rewrites them all; returns a line of statistics."""
    fns = {}
    for a, lines in bodies.items():
        fns[a] = build(a, lines, a in opaque)
    ind = analyse(fns)
    for a, f in fns.items():
        bodies[a] = rewrite(f, fns)
    wide = [n for n in LANES if BIT[n] & ind & ~INDIRECT_OUT]
    avg = sum(bin(f.live_in).count("1") for f in fns.values()) / max(1, len(fns))
    return (f"lanes: {len(fns)} functions, {avg:.1f} live in on average, "
            f"extra indirect results: {' '.join(wide) or 'none'}")
