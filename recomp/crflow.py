"""Which condition register bits have to exist, over the whole program.

A PowerPC compare writes four bits (lt, gt, eq, so) and the branch after it
reads one. Written out in full, every compare of the game became a call that
stored four bytes in the context. Here the lifted functions are looked at
together, before they become text, to find the bits something reads.

A lifted function is a list of items:

    ("label", addr)
    ("set", ((bit, expr), ...))      condition register bits, all at once
    ("code", text, flow, arg)        a statement; flow says where it can go:
        None       the next item
        "goto"     arg = (label, conditional)
        "ret"      arg = conditional
        "tail"     arg = (function or None, conditional)
        "call"     arg = function or None
        "getcr"    reads the whole register from the context
        "setcr"    arg = mask of bits it writes in the context

In texts and expressions @n@ stands for bit n (field n >> 2; 0..3 are lt, gt,
eq, so) and @32@ for the carry of XER, which most shifts right and
subtractions write and next to nothing reads. None as a function is one only known at run time.

Fields 2-4 belong to the caller, which gets them back unchanged: they stay in
the context. The others hold nothing across a call by the calling convention,
so a function keeps them in C variables. Code that breaks the convention (it
is there: functions cut in two by a branch into their middle, and hand-written
ones) is found by following the bits through calls and returns, and only for
those bits is the context brought up to date.
"""
import re

BIT_RE = re.compile(r"@(\d+)@")
SAVED = 0x000FFF00                    # bits of fields 2-4
CARRY = 32                            # XER.CA, followed like one more bit
ALL = (1 << 33) - 1
LOCAL = ALL & ~SAVED
W = 40                                # shift of the second half in _flow()
VARARGS = 1 << 6                      # cr1.eq: float arguments in registers


def bits_in(text):
    m = 0
    for b in BIT_RE.findall(text):
        m |= 1 << int(b)
    return m


class Body:
    """One lifted function and what is known of its condition register use."""
    __slots__ = ("items", "uses", "succ", "in_memory", "livein", "cr_in", "ret_need",
                 "live_after", "calls", "tails", "lost")

    def __init__(self, items, in_memory):
        self.items = items
        self.in_memory = in_memory    # keeps everything in the context (setjmp)
        self.livein = 0               # bits read before they are written
        self.cr_in = 0                # the same for reads of the whole register
        self.ret_need = 0             # bits a caller reads after the return
        self.lost = 0
        labels = {it[1]: k for k, it in enumerate(items) if it[0] == "label"}
        self.uses, self.succ, self.calls, self.tails = [], [], [], []
        for k, it in enumerate(items):
            use, succ = 0, (k + 1,)
            if it[0] == "code":
                use = bits_in(it[1])
                flow, arg = it[2], it[3]
                if flow == "goto":
                    t = labels[arg[0]]
                    succ = (t, k + 1) if arg[1] else (t,)
                elif flow == "ret":
                    succ = (k + 1,) if arg else ()
                elif flow == "tail":
                    succ = (k + 1,) if arg[1] else ()
                    self.tails.append(arg[0])
                elif flow == "call":
                    self.calls.append(arg)
            self.uses.append(use)
            self.succ.append(succ)
        self.live_after = [0] * len(items)


def _entry(t, tail):
    """What a call to t reads, in the two halves _flow() uses. The varargs bit
    only ever comes from right before the call: it goes in the second."""
    if t is None:
        return VARARGS << W
    va = (t.livein | t.cr_in if tail else t.livein) & VARARGS
    return t.livein & ~VARARGS | va << W


def _flow(body, bodies, need):
    """Backward liveness over one function. Low half: read by a branch or
    another bit; high half (<< W): read by an mfcr, or perhaps by a function only known at
run time, neither of which can mean bits from before a call. need() is told of bits that a
    function called from here has to return."""
    items, uses, succ = body.items, body.uses, body.succ
    n = len(items)
    before = [0] * (n + 1)
    after = body.live_after
    full = ALL << W
    changed = True
    while changed:
        changed = False
        for k in range(n - 1, -1, -1):
            it = items[k]
            live = 0
            for s in succ[k]:
                live |= before[s]
            kind = it[0]
            if kind == "set":
                after[k] = live
                both = live | live >> W
                use = 0
                for bit, expr in it[1]:
                    live &= ~((1 << W | 1) << bit)
                    if both >> bit & 1 and "@" in expr:
                        use |= bits_in(expr)
                live |= use
            elif kind == "code":
                flow, arg = it[2], it[3]
                if flow == "ret":
                    live |= SAVED | body.ret_need
                elif flow == "tail":
                    t = bodies.get(arg[0])
                    live |= SAVED | body.ret_need | _entry(t, True)
                elif flow == "call":
                    t = bodies.get(arg)
                    live &= ~(LOCAL << W)
                    after[k] = live
                    live |= _entry(t, False)
                elif flow == "getcr":
                    live |= full
                elif flow == "setcr":
                    after[k] = live
                    live &= ~(arg << W | arg)
                live |= uses[k]
            if before[k] != live:
                before[k] = live
                changed = True
    first = before[0] if n else 0
    body.livein = first & ALL | (first >> W) & SAVED
    body.cr_in = first >> W
    for k, it in enumerate(items):
        if it[0] == "code" and it[2] == "call":
            late = after[k] & LOCAL
            if late:
                if it[3] in bodies:
                    need(it[3], late)
                elif it[3] is None:
                    body.lost |= late


def solve(bodies):
    """bodies: address -> Body. Repeats until no function learns anything new
    from the ones it calls or the ones that call it."""
    callers = {}
    for a, b in bodies.items():
        for t in b.calls + b.tails:
            callers.setdefault(t, set()).add(a)
    todo = set(bodies)
    while todo:
        again = set()

        def need(t, bits):
            if bits & ~bodies[t].ret_need:
                bodies[t].ret_need |= bits
                again.add(t)
        for a in sorted(todo):
            b = bodies[a]
            old = b.livein, b.cr_in & VARARGS
            _flow(b, bodies, need)
            if b.ret_need:
                for t in b.tails:
                    if t in bodies:
                        need(t, b.ret_need)
            if (b.livein, b.cr_in & VARARGS) != old:
                again |= callers.get(a, set())
        todo = again


def _ctx(bit):
    if bit == CARRY:
        return "c->ca"
    return f"c->cr[{bit >> 2}].{('lt', 'gt', 'eq', 'so')[bit & 3]}"


def render(body, bodies):
    """The C statements of a function: (declarations, lines)."""
    def name(m):
        bit = int(m.group(1))
        return _ctx(bit) if body.in_memory or SAVED >> bit & 1 else f"b{bit}"

    def text(s):
        return BIT_RE.sub(name, s) if "@" in s else s

    local = 0 if body.in_memory else LOCAL
    # variables written anywhere: only those can differ from the context
    dirty = 0
    for k, it in enumerate(body.items):
        live = body.live_after[k]
        live |= live >> W
        if it[0] == "set":
            for bit, _ in it[1]:
                dirty |= live & 1 << bit
        elif it[0] == "code" and it[2] == "setcr":
            dirty |= live & it[3]
        elif it[0] == "code" and it[2] == "call" and it[3] in bodies:
            dirty |= live & LOCAL
    dirty &= local

    def flush(m):
        m &= dirty
        return "".join(f"{_ctx(b)} = b{b}; " for b in range(33) if m >> b & 1)

    def back(m):
        m &= local
        return "".join(f" b{b} = {_ctx(b)};" for b in range(33) if m >> b & 1)

    used = 0
    out = []
    for k, it in enumerate(body.items):
        if it[0] == "label":
            out.append(f"L_{it[1]:08X}:;")
            continue
        live = body.live_after[k]
        live |= live >> W
        if it[0] == "set":
            for bit, expr in it[1]:
                if live >> bit & 1:
                    out.append("\t" + text(f"@{bit}@ = {expr};"))
                    used |= 1 << bit | bits_in(expr)
            continue
        _, line, flow, arg = it[:4]
        if not line:
            continue
        used |= bits_in(line)
        line = text(line)
        pre = post = ""
        if flow == "ret":
            pre = flush(body.ret_need)
        elif flow == "tail":
            t = bodies.get(arg[0])
            pre = flush(body.ret_need | (t.livein | t.cr_in & VARARGS if t else VARARGS))
        elif flow == "call":
            t = bodies.get(arg)
            pre = flush((t.livein if t else VARARGS) | (live if t else 0))
            post = back(live) if t else ""
        elif flow == "getcr":
            pre = flush(LOCAL)
        elif flow == "setcr":
            post = back(live & arg)
        if pre and line.startswith("if ("):
            # "if (cond) return;" and "if (cond) { f_X(c); return; }": the
            # path that stays here has nothing to store
            cond, act = _split_if(line)
            line = f"{cond} {{ {pre}{act} }}"
            pre = ""
        out.append("\t" + pre + line + post)
    entry = body.livein | body.cr_in
    names = []
    for bit in range(33):
        if local >> bit & 1 and (used | dirty) >> bit & 1:
            names.append(f"b{bit} = {_ctx(bit)}" if entry >> bit & 1 else f"b{bit} = 0")
    decls = [f"\tuint32_t {', '.join(names)};"] if names else []
    return decls, out


def _split_if(line):
    depth = 0
    for k, ch in enumerate(line):
        depth += (ch == "(") - (ch == ")")
        if ch == ")" and depth == 0:
            return line[:k + 1], line[k + 2:]
    raise ValueError(line)
