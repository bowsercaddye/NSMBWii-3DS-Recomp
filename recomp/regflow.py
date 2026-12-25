"""Guest registers as C variables, over the whole program.

Every guest register lives in the context struct, and a function that used r5
as a temporary had to store it there before it returned: the C compiler cannot
know that nobody will look. Functions also saved r14-r31 on the guest stack,
byte-swapped, only to load them back at the end. Here the lifted functions
(see crflow.py) are looked at together, as crflow does for the condition
register, and each keeps its registers in local variables. The context is
brought up to date only where somebody else reads it:

  - before a call, the registers the callee reads (for a function known only at
    run time, or one of ours in C, the ones that can carry an argument);
  - before a return, r3, r4 and f1, what callers are known to read, and the
    registers a function changes without saving them.

A register that a function saves in its prologue and restores before every
return is its own from end to end, so the save, the restore and, if nothing
else is in it, the stack frame are not needed. The C compiler does that job
again for the host's registers.

Most calls name the function they go to. Then the arguments need not go
through the context either: such a function is written as q_XXXXXXXX, which
takes the registers it reads as parameters and returns the one its callers
read, and x_XXXXXXXX is the way into it from the table of functions.
What a register is needed for is kept apart: "s" is read for certain, "w"
perhaps, by a function known only at run time, and "p" is read for certain by
this function or by one that it hands it on to.
(The idea of doing this to the whole program is from SonWauWau's port to the
New 3DS, https://github.com/SonWauWau/nsmbw-new-3ds.)

Bits: 0-31 r, 32-63 f (first half), 64-95 ps1 (second half), 96 lr, 97 ctr.
"""
import re

from . import crflow

LR, CTR = 96, 97


def _bits(*ranges):
    m = 0
    for a, b in ranges:
        m |= (1 << b + 1) - (1 << a)
    return m


R1 = 1 << 1
VOL = _bits((0, 0), (3, 12), (32, 45), (64, 77), (LR, CTR))
NV = _bits((1, 2), (13, 31), (46, 63))     # a callee gives them back unchanged
PNV = _bits((78, 95))                      # second halves of f14-f31
ALL = VOL | NV | PNV
R3, R4, F1, P1 = 1 << 3, 1 << 4, 1 << 33, 1 << 65
RET = R3 | R4 | F1 | P1                    # what a call may return
ARGS = R1 | _bits((3, 10), (33, 40))       # what a call may be given
FIRST = _bits((32, 63))
FARGS = _bits((33, 40), (65, 72))
PARAMS = _bits((3, 10)) | FARGS
INTS = 4                                   # what travels in the ARM's registers
FLOATS = 8

RET_TYPES = {0: "void", R3: "uint32_t", R3 | R4: "uint64_t", F1: "double", F1 | P1: "rt_pair"}
NAMED = re.compile(r"\bx_[0-9A-F]{8}\(c\);")
TOKEN = re.compile(r"\bc->(?:r\[(\d+)\]|f\[(\d+)\]\.(d|u)|ps1\[(\d+)\]|(lr|ctr)\b)")
ASSIGN = re.compile(r"\s*=(?!=)\s*")
# calls in a statement that do nothing but compute
PURE = re.compile(r"\b(?!(?:ld(?:8|16|32|64)(?:_o|_le)?|ldf32(?:_o)?|ROTL32|ppc_(?:clz|divw|sraw|sraw_ca|frsqrte)|"
                  r"sqrt|fabs|isnan|if|double|float|u?int\d+_t|else)\b)[A-Za-z_]\w*\s*\(")


CTX_ARG = re.compile(r"\(c[,)]")


def _bit(m):
    if m[1]:
        return int(m[1])
    if m[2]:
        return 32 + int(m[2])
    if m[4]:
        return 64 + int(m[4])
    return LR if m[5] == "lr" else CTR


def var(b):
    if b == LR:
        return "lr"
    if b == CTR:
        return "ctr"
    return f"{'rfp'[b >> 5]}{b & 31}"


def ctx(b):
    if b == LR:
        return "c->lr"
    if b == CTR:
        return "c->ctr"
    return (f"c->r[{b}]", f"c->f[{b & 31}].d", f"c->ps1[{b & 31}]")[b >> 5]


def use_def(text):
    """Registers a statement reads before it writes them, and those it writes."""
    use = d = 0
    for piece in text.split(";"):
        u = w = 0
        for m in TOKEN.finditer(piece):
            b = 1 << _bit(m)
            a = ASSIGN.match(piece, m.end())
            if a:
                w |= b
            else:
                u |= b
                if piece.startswith("--", m.end()) or piece.startswith("++", m.end()):
                    w |= b
        use |= u & ~d
        d |= w
    return use, d


def both(d):
    """fmr moves the first half alone, and nobody passes the second one on by
    itself: with a new first half, the old second one is not meant."""
    return d | (d & FIRST) << 32


class World:
    """What holds for every function known only at run time."""
    __slots__ = ("args", "need")

    def __init__(self):
        self.args = ARGS                   # and second halves, if one of them reads any
        self.need = R3 | F1                # and r4 and ps1[1], if a caller reads them


def _list(m):
    b = 0
    while m:
        if m & 1:
            yield b
        m >>= 1
        b += 1


class Regs:
    """What is known of the register use of one function."""
    __slots__ = ("body", "plain", "use", "dfn", "pure", "drop", "managed", "balanced", "frameless",
                 "s_in", "w_in", "ret_need", "clob", "after_s", "after_w", "adjust", "flushed", "dirty",
                 "lost", "r1def", "mdef", "taken", "world", "p_in", "p_ret", "odd", "wrote", "bare", "gives", "params", "ret", "fast")

    def __init__(self, body, plain):
        self.body = body
        self.plain = plain
        self.use, self.dfn, self.pure = [], [], []
        self.ret_need = 0
        self.s_in = self.w_in = 0
        self.lost = 0
        self.p_in = self.p_ret = self.odd = 0
        self.params, self.ret, self.fast = (), 0, False
        self.taken, self.world = True, World()
        self.wrote = 0
        self.gives = RET
        self.bare = set()
        self.mdef = VOL
        self.drop = set()
        for k, it in enumerate(body.items):
            u = d = 0
            pure = False
            if it[0] == "set":
                live = body.live_after[k]
                live |= live >> crflow.W
                for bit, expr in it[1]:
                    if live >> bit & 1:
                        u |= use_def(expr)[0]
            elif it[0] == "code" and not it[1].startswith("/*"):
                u, d = use_def(it[1])
                pure = bool(d) and it[2] is None and not CTX_ARG.search(it[1]) and not PURE.search(it[1])
                if it[2] == "poll":
                    u |= R1
            self.use.append(u)
            self.dfn.append(d)
            self.pure.append(pure)
            if it[0] == "code" and it[2] in ("call", "tail") and self._no_floats(k):
                self.bare.add(k)
        for d in self.dfn:
            self.wrote |= d
        self._frame()

    def _no_floats(self, k):
        """Is it a call with a variable list of arguments, and none in f1-f8?
        The caller says so in bit 6 of the condition register, right before."""
        items = self.body.items
        for j in range(k - 1, max(k - 40, -1), -1):
            it = items[j]
            if it[0] == "set":
                for bit, expr in it[1]:
                    if bit == 6:
                        return expr == "0"
            elif it[0] == "label" or it[2] is not None:
                return False
        return False

    # ------------------------------------------------------------- the frame
    def _frame(self):
        """Follow r1 and the values registers had on entry through the
        function, to find what it saves and gives back."""
        items, succ = self.body.items, self.body.succ
        n = len(items)
        entry = {1: ("sp", 0), LR: ("e", LR)}
        for b in _list(NV & ~R1 | PNV):
            entry[b] = ("e", b)
        state = [None] * (n + 1)
        state[0] = entry
        todo = [0]
        saves, restores, frame = {}, {}, {}
        while todo:
            k = todo.pop()
            if k >= n:
                continue
            st = dict(state[k])
            it = items[k]
            meta = it[4] if len(it) > 4 else None
            self._step(st, meta, self.dfn[k], it[2] == "call" if it[0] == "code" else False)
            for s in succ[k]:
                old = state[s]
                if old is None:
                    state[s] = dict(st)
                    todo.append(s)
                else:
                    gone = [a for a, v in old.items() if st.get(a) != v]
                    if gone:
                        for a in gone:
                            del old[a]
                        todo.append(s)
        # classify with the final states
        bad = 0
        exits = []
        others = []                      # (offset, size) of stack stores that are no saves
        slots = {}
        for k, it in enumerate(items):
            st = state[k]
            if st is None or it[0] != "code":
                continue
            meta = it[4] if len(it) > 4 else None
            if it[2] in ("ret", "tail"):
                exits.append(st)
            if not meta:
                continue
            kind = meta[0]
            if kind in ("st", "ld"):
                base = st.get(meta[2])
                if not base or base[0] != "sp":
                    continue
                at = base[1] + meta[3]
                if kind == "st":
                    vals = tuple(st.get(b) for b in meta[1])
                    if vals and all(v == ("e", b) and b != LR for v, b in zip(vals, meta[1])):
                        saves[k] = meta[1]
                        for i in range(meta[4]):
                            slots[at + i] = meta[1]
                    elif vals == (("e", LR),) and at == 4:
                        saves[k] = (LR,)
                    else:
                        others.append((k, at, meta[4]))
                else:
                    v = st.get(("m", at))
                    if v and v[0] == ("e", LR) and at == 4:
                        restores[k] = (LR,)      # on its way to mtlr
                    elif v and v[0] == meta[1]:
                        restores[k] = meta[1]
        # a store over a save slot: not a frame we understand
        for k, at, size in others:
            for i in range(size):
                if at + i in slots:
                    for b in slots[at + i]:
                        bad |= 1 << b
        self.balanced = bool(exits) and all(e.get(1) == ("sp", 0) for e in exits) or not exits
        ok = 0
        for b in _list(NV & ~R1 | PNV):
            if all(e.get(b) == ("e", b) for e in exits):
                ok |= 1 << b
        # read as it came in, for anything but a save: not ours to hide
        for k, it in enumerate(items):
            st = state[k]
            if st is None or k in saves:
                continue
            for b in _list(self.use[k] & (NV & ~R1 | PNV)):
                if st.get(b) == ("e", b) and k not in restores:
                    bad |= 1 << b
        # a register whose value on entry is lost on some path but read there
        self.managed = ok & ~bad
        for table in (saves, restores):
            for k, regs in table.items():
                m = 0
                for b in regs:
                    m |= 1 << b
                if regs == (LR,) or m & ~self.managed == 0:
                    self.use[k] = self.dfn[k] = 0
                    self.pure[k] = False
                    self.drop.add(k)
        # the frame itself: the back chain is read by nobody
        self.adjust = {}
        self.r1def = 0
        if self.balanced and not self.plain:
            for k, it in enumerate(items):
                meta = it[4] if len(it) > 4 else None
                if meta and meta[0] == "stwu" and state[k] is not None:
                    self.adjust[k] = f"c->r[1] = c->r[1] + {meta[1]};"
                elif meta and meta[0] == "addi" and meta[1] == meta[2] == 1:
                    self.adjust[k] = None
        chain = any(len(it) > 4 and it[4] and it[4][0] == "ld" and it[4][1] == (1,) for it in items)
        if chain:
            self.adjust = {}
        left = any(self.use[k] & R1 and k not in self.adjust and k not in self.drop and
                   not (items[k][0] == "code" and items[k][2] == "poll") for k in range(n))
        self.frameless = bool(self.adjust) and not left
        if self.frameless:
            for k in self.adjust:
                self.drop.add(k)
                self.use[k] = self.dfn[k] = 0
        for k in range(n):
            if self.dfn[k] & R1:
                self.r1def = 1
        writes = 0
        for k, d in enumerate(self.dfn):
            if state[k] is not None:
                writes |= d
        self.clob = writes & NV & ~self.managed
        if self.balanced:
            self.clob &= ~R1

    @staticmethod
    def _step(st, meta, dfn, call):
        kind = meta[0] if meta else None
        new = {}
        if kind == "stwu":
            v = st.get(1)
            if v and v[0] == "sp":
                new[1] = ("sp", v[1] + meta[1])
                new[("m", v[1] + meta[1])] = (v, 4)
        elif kind == "addi":
            v = st.get(meta[2])
            if v and v[0] == "sp":
                new[meta[1]] = ("sp", v[1] + meta[3])
        elif kind == "mr":
            v = st.get(meta[2])
            if v and (v[0] == "sp" or v == ("e", LR)):
                new[meta[1]] = v
        elif kind == "st":
            v = st.get(meta[2])
            if v and v[0] == "sp":
                at = v[1] + meta[3]
                vals = tuple(st.get(b) for b in meta[1])
                for i in range(-7, meta[4]):
                    old = st.get(("m", at + i))
                    if old and i + old[1] > 0:
                        del st[("m", at + i)]
                if vals and all(x == ("e", b) for x, b in zip(vals, meta[1])):
                    st[("m", at)] = (meta[1], meta[4])
                elif len(vals) == 1 and vals[0]:
                    st[("m", at)] = (vals[0], meta[4])
        elif kind == "ld":
            v = st.get(meta[2])
            if v and v[0] == "sp":
                m = st.get(("m", v[1] + meta[3]), (None,))[0]
                if m == meta[1]:
                    for b in meta[1]:
                        new[b] = ("e", b)
                elif len(meta[1]) == 1 and m and m[0] in ("sp", "e"):
                    new[meta[1][0]] = m
        for b in _list(dfn):
            st.pop(b, None)
        if call:
            for b in _list(VOL):
                st.pop(b, None)
        st.update(new)

    # --------------------------------------------------------------- liveness
    def callee(self, arg, regs, wrapped, k=None):
        """(read, read as an argument, changed for good) by a call. An
        argument is never older than the call before: by the calling
        convention nothing else survives in a volatile register."""
        t = regs.get(arg)
        if t is None:
            w = self.world.args if arg is None else ARGS
        else:
            w = t.w_in | t.s_in & VOL
            if arg in wrapped:
                w |= ARGS
        if k in self.bare:
            w &= ~FARGS
        return (t.s_in & ~VOL, w, t.clob) if t else (0, w, 0)

    def at_return(self):
        """What a caller may read when this function is done."""
        return (self.result() & ~self.through()) & ~self.managed | self.clob | (R1 if self.r1def else 0)

    def result(self):
        return (self.ret_need | (self.world.need if self.taken else 0)) & (self.gives | ~RET)

    def through(self):
        """What an unknown caller may read on return and this function never
        writes: if it is a result, it is that of the last function called
        from here, which leaves it in the context, or finish() puts it there."""
        return self.world.need & ~self.ret_need & ~self.wrote if self.taken else 0

    def must_define(self, regs, wrapped):
        """Volatile registers written on every way to a return."""
        items, succ = self.body.items, self.body.succ
        n = len(items)
        d = [VOL] * (n + 1)
        changed = True
        while changed:
            changed = False
            for k in range(n - 1, -1, -1):
                it = items[k]
                v = VOL
                for x in succ[k]:
                    v &= d[x]
                if it[0] == "code":
                    if it[2] == "ret":
                        v = 0
                    elif it[2] == "tail":
                        v &= self.defines(it[3][0], regs, wrapped)
                    elif it[2] == "call":
                        v |= self.defines(it[3], regs, wrapped)
                v |= self.dfn[k] & VOL
                if v != d[k]:
                    d[k] = v
                    changed = True
        return d[0]

    @staticmethod
    def defines(arg, regs, wrapped):
        return RET if arg not in regs or arg in wrapped else regs[arg].mdef

    def flow(self, regs, wrapped, need):
        items, succ, use, dfn = self.body.items, self.body.succ, self.use, self.dfn
        n = len(items)
        bs, bw = [0] * (n + 1), [0] * (n + 1)
        self.after_s, self.after_w = as_, aw = [0] * n, [0] * n
        leave = self.at_return()
        changed = True
        while changed:
            changed = False
            for k in range(n - 1, -1, -1):
                it = items[k]
                s = w = 0
                for x in succ[k]:
                    s |= bs[x]
                    w |= bw[x]
                if it[0] == "code":
                    flow = it[2]
                    if flow == "ret":
                        s |= leave
                    elif flow == "tail":
                        cs, cw, _ = self.callee(it[3][0], regs, wrapped, k)
                        s |= leave | cs
                        w |= cw
                    elif flow == "call":
                        as_[k], aw[k] = s, w
                        cs, cw, _ = self.callee(it[3], regs, wrapped, k)
                        # what the callee writes is not from before it; the
                        # rest may be, if it leaves it alone
                        s &= ~self.defines(it[3], regs, wrapped)
                        w &= ~VOL
                        s |= cs
                        w |= cw
                    if flow != "call":
                        as_[k], aw[k] = s, w
                    if not (self.pure[k] and not dfn[k] & (s | w)):
                        s = s & ~dfn[k] | use[k]
                        w &= ~both(dfn[k])
                else:
                    as_[k], aw[k] = s, w
                    s |= use[k]
                if s != bs[k] or w != bw[k]:
                    bs[k], bw[k] = s, w
                    changed = True
        self.s_in = bs[0] & ~(self.managed & (NV | PNV))
        self.w_in = bw[0] & ~self.managed
        self.lost = 0
        last = self.last_calls() if self.through() else ()
        for k, it in enumerate(items):
            if it[0] == "code" and it[2] in ("call", "tail"):
                t = it[3] if it[2] == "call" else it[3][0]
                late = (as_[k] | self.handed(aw[k], regs.get(t))) & (VOL | PNV) if it[2] == "call" else self.result() & (VOL | PNV)
                if k in last:
                    late |= self.through()
                if late:
                    if t in regs:
                        need(t, late)
                    else:
                        self.lost |= late & VOL & ~RET if it[2] == "call" else 0

    def last_calls(self):
        """The calls after which a return is reached without another one."""
        items, succ = self.body.items, self.body.succ
        near = [False] * (len(items) + 1)
        changed = True
        while changed:
            changed = False
            for k in range(len(items) - 1, -1, -1):
                flow = items[k][2] if items[k][0] == "code" else None
                v = flow == "ret" or flow not in ("call", "tail") and any(near[x] for x in succ[k]) or \
                    flow == "tail" and items[k][3][1] and near[k + 1]
                if v != near[k]:
                    near[k] = v
                    changed = True
        return {k for k, it in enumerate(items) if it[0] == "code" and it[2] == "call" and near[k + 1]}

    @staticmethod
    def handed(w, t):
        """Of what is perhaps read after a call to t, what t may have returned.
        r4 is the low half of a 64-bit result: some call of t makes use of it."""
        return w & (RET if t is None or t.p_ret & R4 else RET & ~R4)

    def convention(self):
        """How the q_ form takes and gives registers."""
        p = self.p_in & (self.s_in | self.w_in)
        ints = [b for b in range(3, 11) if p >> b & 1][:INTS]
        if p & R1 and len(ints) < INTS:
            ints.append(1)
        floats = [b for i in range(1, 9) for b in (32 + i, 64 + i) if p >> b & 1][:FLOATS]
        self.params = tuple(ints + floats)
        r = self.p_ret & ~self.managed
        self.ret = r & (R3 | R4) if r & R3 else r & (F1 | P1) if r & F1 else 0
        self.fast = bool(self.params or self.ret)

    def pbits(self):
        m = 0
        for b in self.params:
            m |= 1 << b
        return m

    def signature(self, addr):
        args = ", ".join(f"{'double' if 32 <= b < 96 else 'uint32_t'} {var(b)}" for b in self.params)
        return f"{RET_TYPES[self.ret]} q_{addr:08X}({'RT_CTX_ ' + args if args else 'RT_CTX'})"

    def call(self, addr, args):
        """args: the C text of each parameter."""
        return f"q_{addr:08X}({'RT_C_ ' + ', '.join(args) if args else 'RT_C'});"

    def door(self, addr):
        """x_XXXXXXXX: from the context to the parameters and back."""
        call = self.call(addr, [ctx(b) for b in self.params])
        return [f"void x_{addr:08X}(RT_CTX) {{", "\t" + self.take(call, self.ret, ctx), "}", ""]

    def take(self, call, want, name):
        """A call, and its result where it is wanted."""
        want &= self.ret
        if not want:
            return call
        if self.ret == R3 | R4:
            return "{ uint64_t t = " + call + "".join(
                f" {name(b)} = (uint32_t){'t' if b == 3 else '(t >> 32)'};" for b in _list(want)) + " }"
        if self.ret == F1 | P1:
            return "{ rt_pair t = " + call + "".join(
                f" {name(b)} = t.{'a' if b == 33 else 'b'};" for b in _list(want)) + " }"
        return f"{name(3 if self.ret == R3 else 33)} = {call}"

    def give(self, name):
        """The return statement of the q_ form."""
        if not self.ret:
            return "return;"
        if self.ret == R3 | R4:
            return f"return (uint64_t){name(4)} << 32 | {name(3)};"
        if self.ret == F1 | P1:
            return f"return (rt_pair){{{name(33)}, {name(65)}}};"
        return f"return {name(3 if self.ret == R3 else 33)};"

    # ----------------------------------------------------------------- output
    def finish(self, regs, wrapped):
        """Rewrite the items; returns the declarations."""
        body, items, succ = self.body, self.body.items, self.body.succ
        n = len(items)
        if self.plain:
            return []
        # registers whose variable may be newer than the context
        dirty = [0] * (n + 1)
        given = self.pbits() if self.fast else 0
        dirty[0] = given
        ret = self.ret if self.fast else 0
        passed = 0
        old = [0] * (n + 1)                # variables a call has spoiled since
        seen = [False] * (n + 1)
        seen[0] = True
        todo = [0]
        plan = {}
        lent = 0
        while todo:
            k = todo.pop()
            if k >= n:
                continue
            d = dirty[k]
            o = old[k]
            it = items[k]
            live = self.after_s[k] | self.after_w[k]
            if it[0] == "code":
                flow = it[2]
                if flow == "call":
                    cs, cw, clob = self.callee(it[3], regs, wrapped, k)
                    t = regs.get(it[3])
                    if t:
                        clob |= t.clob_p()
                    back = (self.after_s[k] | self.handed(self.after_w[k], t)) & VOL | live & clob
                    by_hand = result = kept = 0
                    if t and it[3] not in wrapped:
                        kept = RET & ~t.gives      # not touched, or nothing one could want
                        back &= ~kept
                    if t and t.fast:
                        by_hand = t.pbits()
                        result = back & t.ret
                        passed |= by_hand & R1
                    back &= ~result
                    out = d & ((cs | cw) & ~by_hand | back & ~by_hand & ~self.defines(it[3], regs, wrapped))
                    lent |= clob
                    plan[k] = plan.get(k, (0, 0))[0] | out, back
                    d = d & ~(out | VOL & ~kept | back) | result
                    o = (o | VOL & ~kept) & ~(back | result)
                elif flow == "poll":
                    plan[k] = plan.get(k, (0, 0))[0] | d & R1, 0
                    d &= ~R1
                elif flow in ("ret", "tail"):
                    out = self.at_return() & ~ret
                    if flow == "tail":
                        cs, cw, _ = self.callee(it[3][0], regs, wrapped, k)
                        t = regs.get(it[3][0])
                        if t and t.fast:
                            passed |= t.pbits() & R1
                            out |= (cs | cw) & ~t.pbits()
                        else:
                            out |= cs | cw | ret & ~self.defines(it[3][0], regs, wrapped)
                    plan[k] = plan.get(k, (0, 0))[0] | d & out, 0
                d |= self.dfn[k] & live
                o &= ~self.dfn[k]
            for s in succ[k]:
                new = dirty[s] | d
                if new != dirty[s] or o & ~old[s] or not seen[s]:
                    dirty[s] = new
                    old[s] |= o
                    seen[s] = True
                    todo.append(s)
        flushed = 0
        for k, (out, _) in plan.items():
            if items[k][2] not in ("ret", "tail"):
                flushed |= out
        # registers of ours that a callee is shown: put the caller's back
        lend = (flushed | lent) & self.managed & (NV | PNV)
        r1_out = self.balanced and self.r1def and (flushed | passed) & R1
        used = 0
        entry = self.after_in()
        through = self.through()
        last = self.last_calls() if through else ()
        for k, it in enumerate(items):
            if it[0] == "label":
                continue
            if it[0] == "set":
                live = body.live_after[k]
                live |= live >> crflow.W
                sets = []
                for bit, expr in it[1]:
                    if live >> bit & 1:
                        used |= use_def(expr)[0]
                        expr = rewrite(expr)
                    sets.append((bit, expr))
                items[k] = ("set", tuple(sets))
                continue
            _, text, flow, arg = it[:4]
            live = self.after_s[k] | self.after_w[k]
            if k in self.drop or self.pure[k] and not self.dfn[k] & live:
                items[k] = ("code", "", flow, arg)
                continue
            if k in self.adjust and self.adjust[k]:
                text = self.adjust[k]
            if not text.startswith("/*"):
                u, d = use_def(text)
                used |= u | d
                text = rewrite(text)
            pre = post = ""
            out, back = plan.get(k, (0, 0))
            to = regs.get(arg if flow == "call" else arg[0]) if flow in ("call", "tail") else None
            if to and to.fast:
                gone = old[k] & to.pbits()
                self.odd += gone.bit_count()
                call = to.call(arg if flow == "call" else arg[0],
                               [ctx(b) if gone >> b & 1 else var(b) for b in to.params])
                used |= to.pbits() & ~gone
            if flow == "call" and to and to.fast:
                want = (self.after_s[k] | self.handed(self.after_w[k], to)) & to.ret
                used |= want
                # the result of this one too, and not in the context by itself
                on = through & to.ret if k in last else 0
                call = to.take(call, want | on, lambda b: var(b) if want >> b & 1 else ctx(b))
                post = "".join(f" {ctx(b)} = {var(b)};" for b in _list(on & want))
                text, count = NAMED.subn(lambda m: call, text)
                assert count == 1, text
            elif flow == "tail" and to and to.fast:
                if ret and ret == to.ret:
                    call = "return " + call
                    text = text.replace(" return;", "")
                else:
                    # to the context what this one does not return itself
                    name = lambda b: var(b) if ret >> b & 1 else ctx(b)
                    call = to.take(call, (self.at_return() | through | ret) & to.ret, name)
                    used |= ret & to.ret
                    if ret:
                        call += " " + self.give(lambda b: var(b) if to.ret >> b & 1 else ctx(b))
                        text = text.replace(" return;", "")
                text, count = NAMED.subn(lambda m: call, text)
                assert count == 1, text
            elif flow == "tail" and ret:
                give = self.give(ctx)
                text = text.replace("return;", give) if "return;" in text else f"{text} {give}"
            elif flow == "ret" and ret:
                used |= ret
                text = text.replace("return;", self.give(var))
            if flow in ("ret", "tail"):
                if self.balanced:
                    # as it was on entry: the context has it, unless it was given by hand
                    if r1_out or flow == "ret" or not given & R1:
                        out &= ~R1
                    if r1_out:
                        pre += "c->r[1] = r1; "
                        used |= R1
                pre += "".join(f"{ctx(b)} = h{var(b)}; " for b in _list(lend))
            pre += "".join(f"{ctx(b)} = {var(b)}; " for b in _list(out))
            post += "".join(f" {var(b)} = {ctx(b)};" for b in _list(back))
            used |= out | back
            if pre and flow in ("ret", "tail") and text.startswith("if ("):
                cond, act = crflow._split_if(text)
                text = f"{cond} {{ {pre}{act} }}"
                pre = ""
            items[k] = ("code", pre + text + post, flow, arg)
        decls = []
        for kind, name in ((0, "uint32_t"), (32, "double"), (64, "double"), (96, "uint32_t")):
            v = [f"{var(b)} = {ctx(b) if entry >> b & 1 else '0'}"
                 for b in _list(used & ~given & _bits((kind, kind + 31)))]
            v += [f"h{var(b)} = {ctx(b)}" for b in _list(lend & _bits((kind, kind + 31)))]
            if v:
                decls.append(f"\t{name} {', '.join(v)};")
        return decls

    def after_in(self):
        """Live on entry, with the context holding the value."""
        return self.s_in | self.w_in

    def clob_p(self):
        """Second halves of f14-f31 this function was asked to return."""
        return self.ret_need & PNV & ~self.managed


def rewrite(text):
    out, at = [], 0
    for m in TOKEN.finditer(text):
        if m.start() < at:
            continue
        out.append(text[at:m.start()])
        at = m.end()
        name = var(_bit(m))
        if m[3] == "u":
            a = ASSIGN.match(text, at)
            if a:                              # c->f[n].u = expr;
                end = text.index(";", a.end())
                out.append(f"{name} = u2d({rewrite(text[a.end():end])})")
                at = end
                continue
            name = f"d2u({name})"
        out.append(name)
    out.append(text[at:])
    return "".join(out)


def blocks(r):
    """A function as basic blocks of what matters to parameters and results:
    ([(registers read, written, flow, function, no floats passed)], next)."""
    items, succ = r.body.items, r.body.succ
    n = len(items)
    first = {0}
    for k in range(n):
        if succ[k] != (k + 1,):
            first.update(succ[k])
            first.add(k + 1)
    first = sorted(k for k in first if k < n)
    index = {k: i for i, k in enumerate(first)}
    out = []
    for i, k in enumerate(first):
        end = first[i + 1] if i + 1 < len(first) else n
        seq = []
        for j in range(k, end):
            it = items[j]
            flow = it[2] if it[0] == "code" and it[2] in ("call", "tail", "ret") else None
            use, d = r.use[j] & (PARAMS | R1), r.dfn[j] & (PARAMS | R1)
            if use or d or flow:
                to = it[3] if flow == "call" else it[3][0] if flow == "tail" else None
                seq.append((use, d, flow, to, j in r.bare))
        out.append((seq, [index[s] for s in succ[end - 1] if s < n]))
    seen, todo = set(), [0]
    while todo:
        i = todo.pop()
        if i not in seen and i < len(out):
            seen.add(i)
            todo += out[i][1]
    return [b if i in seen else ([], []) for i, b in enumerate(out)]


def by_hand(regs, callers, wrapped, world):
    """Finds the arguments that are really read, p_in, and the results that
    are really used, p_ret. Values that only pass through do not count: with
    them, any f1 left over from some computation would be a result that half
    of the game hands on."""
    flows = {a: blocks(r) for a, r in regs.items()}
    known = {a for a in regs if a not in wrapped}

    def rounds(step):
        todo = set(regs)
        while todo:
            again = set()
            for a in sorted(todo):
                if step(a, again):
                    again |= callers.get(a, set())
            todo = again

    # may a function leave something new in r3, r4, f1 for its caller?
    for a in known:
        regs[a].gives = RET if regs[a].plain else 0
    def supply(a, again):
        bb = flows[a]
        state = [None] * len(bb)
        state[0] = out = 0
        todo = [0]
        while todo:
            i = todo.pop()
            d = state[i]
            for _, w, flow, to, _ in bb[i][0]:
                d |= w
                if flow in ("call", "tail"):
                    d = regs[to].gives if to in known else RET
                if flow in ("ret", "tail"):
                    out |= d
            for s in bb[i][1]:
                if state[s] is None or d & ~state[s]:
                    state[s] = d | (state[s] or 0)
                    todo.append(s)
        r = regs[a]
        old = r.gives
        if not r.plain:
            r.gives = out & RET
        return old != r.gives
    rounds(supply)

    def backward(a, reads, wanted, result):
        """What is read before the function, going back from its returns."""
        bb = flows[a]
        start = [0] * len(bb)
        changed = True
        while changed:
            changed = False
            for i in range(len(bb) - 1, -1, -1):
                p = 0
                for s in bb[i][1]:
                    p |= start[s]
                for use, d, flow, to, bare in reversed(bb[i][0]):
                    if flow == "ret":
                        p |= result
                    elif flow == "tail":
                        p |= reads(to, bare)
                        wanted(to, result)
                    elif flow == "call":
                        wanted(to, p)
                        p = p & R1 | reads(to, bare)
                    p = p & ~both(d) | use
                if p != start[i]:
                    start[i] = p
                    changed = True
        return start[0]

    def demand(a, again):
        def wanted(to, p):
            p &= RET
            if to in known:
                p &= regs[to].gives & ~regs[to].p_ret
                if p:
                    regs[to].p_ret |= p
                    again.add(to)

        def reads(to, bare):
            return regs[to].p_in & (~FARGS if bare else -1) if to in known else 0
        r = regs[a]
        old, r.p_in = r.p_in, backward(a, reads, wanted, r.p_ret) & worth[a]
        return old != r.p_in
    # with a variable list of arguments, f1-f8 are there now and then
    worth = {a: ~FARGS if r.body.livein & crflow.VARARGS else -1 for a, r in regs.items()}
    rounds(demand)

    # A parameter is worth it where most callers have just made its value.
    votes = {}
    for a, r in regs.items():
        bb = flows[a]
        state = [None] * len(bb)
        state[0] = 0
        todo = [0]
        while todo:
            i = todo.pop()
            gone = state[i]
            for _, d, flow, to, _ in bb[i][0]:
                gone &= ~d
                if flow == "call":
                    gone = PARAMS & ~(regs[to].p_ret if to in known else RET)
            for s in bb[i][1]:
                if state[s] is None or gone & ~state[s]:
                    state[s] = gone | (state[s] or 0)
                    todo.append(s)
        for i, (seq, _) in enumerate(bb):
            gone = state[i]
            for _, d, flow, to, _ in seq:
                gone &= ~d
                if to in known:
                    n = votes.setdefault(to, {})
                    n[None] = n.get(None, 0) + 1
                    for b in _list(gone & regs[to].p_in):
                        n[b] = n.get(b, 0) + 1
                if flow == "call":
                    gone = PARAMS & ~(regs[to].p_ret if to in known else RET)
    for to, n in votes.items():
        for b, k in n.items():
            if b is not None and 2 * k > n[None]:
                worth[to] &= ~(1 << b)
    for r in regs.values():
        r.p_in = r.p_ret = 0
    rounds(demand)

    # The functions that nobody names. r4 of their result (the low half of 64
    # bits) and the second half of f1 count where the caller itself reads them.
    def from_unknown(to, p):
        if to is None:
            world.need |= p & (R4 | P1)
    halves = PARAMS & ~ARGS
    for a, r in regs.items():
        if None in r.body.calls:
            backward(a, lambda to, bare: 0, from_unknown, 0)
        if r.taken and r.p_in & halves != halves:       # all eight: saves the context, never called so
            world.args |= r.p_in & PARAMS


def solve(bodies, plain=(), wrapped=(), taken=None):
    """bodies: address -> crflow.Body, after crflow.solve(). taken: the
    functions something may call without naming them; None: any of them."""
    regs = {a: Regs(b, a in plain or b.in_memory) for a, b in bodies.items()}
    world = World()
    for a, r in regs.items():
        r.world = world
        r.taken = taken is None or a in taken
    callers = {}
    for a, b in bodies.items():
        for t in b.calls + b.tails:
            if t in regs:
                callers.setdefault(t, set()).add(a)
    # a register changed for good by a callee, and not looked at again, is
    # changed for good by the caller too -- unless it gives back its own
    todo = [a for a, r in regs.items() if r.clob]
    while todo:
        a = todo.pop()
        for p in callers.get(a, ()):
            r = regs[p]
            new = regs[a].clob & ~r.managed & ~r.clob
            if r.balanced:
                new &= ~R1
            if new:
                r.clob |= new
                todo.append(p)
    todo = set(regs)
    while todo:
        again = set()
        for a in sorted(todo, reverse=True):
            m = regs[a].must_define(regs, wrapped)
            if m != regs[a].mdef:
                regs[a].mdef = m
                again |= callers.get(a, set())
        todo = again

    by_hand(regs, callers, wrapped, world)
    todo = set(regs)
    while todo:
        again = set()

        def need(t, bits):
            if bits & ~regs[t].ret_need:
                regs[t].ret_need |= bits
                again.add(t)
        for a in sorted(todo):
            r = regs[a]
            old = r.s_in, r.w_in
            r.flow(regs, wrapped, need)
            if (r.s_in, r.w_in) != old:
                again |= callers.get(a, set())
        todo = again
    for a, r in regs.items():
        if a in callers and not r.plain and a not in wrapped:
            r.convention()
    return regs
