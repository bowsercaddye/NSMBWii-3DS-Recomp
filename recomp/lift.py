"""PowerPC (Gekko/Broadway) -> C lifter.

Every guest function becomes `void x_XXXXXXXX(RT_CTX)`: the guest state lives in
the context struct c, which on a 3DS is in a register of its own and not passed
(see RT_CTX_REG in ppc_context.h). Memory goes through the big-endian accessors
defined there too. Most functions have a second form, q_XXXXXXXX, with
parameters: see regflow.py.
"""
import contextlib
import re

from . import crflow, regflow
from .analyze import resolve_const
from .ppc import mask


def R(n):
    return f"c->r[{n}]"


def RA0(n):
    return "0" if n == 0 else f"c->r[{n}]"


def F(n):
    return f"c->f[{n}].d"


def FU(n):
    return f"c->f[{n}].u"


def P1(n):
    return f"c->ps1[{n}]"


def h32(v):
    return f"0x{v & 0xFFFFFFFF:08X}u"


CALL = re.compile(r"\b(x_[0-9A-F]{8})\(c\)")


class Unhandled(Exception):
    pass


# Revolution SDK libraries (AI..IPC/NAND). Their drivers reach hardware through
# pointer variables (__piReg, __cpReg, ...) or base + chan*stride, so every
# access there is checked at runtime.
SDK_RANGE = (0x8019F000, 0x80230000)
# The parts of it that the game calls for every triangle and every letter, and
# that are known well enough to do without: the matrix library, GX, and the
# strings and fonts of nw4r::ut. In GX the hardware is behind four pointers
# that GXInit writes (__piReg, __cpReg, __peReg, __memReg): the functions that
# load one of them, and GXInit itself, stay checked.
NO_HW_RANGES = ((0x801C0610, 0x801CA000), (0x80229170, 0x80230000))
HW_POINTERS = range(0x8042A890, 0x8042A8A0, 4)
SDA_BASE = 0x8042F680               # r13


def touches_hw(fn):
    """True if the function may be handed a hardware address at runtime."""
    if any(i.opcd == 15 and ((i.simm << 16) & 0xFE000000) == 0xCC000000 and
           not (i.simm & 0xFFFF == 0xCC01 and in_ranges(fn.start, NO_HW_RANGES))
           for i in fn.insns):
        return True
    if in_ranges(fn.start, NO_HW_RANGES):
        return any(i.opcd == 32 and i.rA == 13 and SDA_BASE + i.d in HW_POINTERS
                   for i in fn.insns)
    return SDK_RANGE[0] <= fn.start < SDK_RANGE[1]


def in_ranges(a, ranges):
    return any(lo <= a < hi for lo, hi in ranges)


class FunctionLifter:
    def __init__(self, prog, fn, func_starts, overrides, returns_twice=()):
        self.prog = prog
        self.fn = fn
        self.starts = func_starts
        self.overrides = overrides
        self.returns_twice = returns_twice
        self.items = []             # see crflow.py
        self.has_setjmp = False
        self.saving = False         # inside a _savegpr_N
        self.plain = False          # registers stay in the context
        self.sum_temps = False      # needs t0, t1, t2
        self.const_at = None, None  # last answer of const_base()
        self.hw_func = touches_hw(fn)

    # ------------------------------------------------------------------ utils
    def emit(self, s, flow=None, arg=None, meta=None):
        """meta: what regflow follows the stack frame by."""
        self.items.append(("code", s, flow, arg, meta))

    def crbit(self, n):
        """Bit n of the condition register, in a text that crflow finishes."""
        return f"@{n}@"

    def cr_set(self, f, lt, gt, eq, so="c->so"):
        """Condition register field f; crflow drops the bits nothing reads."""
        self.items.append(("set", tuple((4 * f + k, e) for k, e in enumerate((lt, gt, eq, so)))))

    def cr_cmp(self, f, a, b):
        self.cr_set(f, f"{a} < {b}", f"{a} > {b}", f"{a} == {b}")

    def cr_fcmp(self, f, a, b):
        self.cr_set(f, f"{a} < {b}", f"{a} > {b}", f"{a} == {b}", f"isnan({a}) || isnan({b})")

    def cr0(self, reg_expr):
        self.cr_cmp(0, f"(int32_t){reg_expr}", "0")

    def cr1(self):
        self.cr_set(1, *(f"c->fpscr >> {n} & 1" for n in (31, 30, 29, 28)))

    def carry(self, expr):
        """XER.CA, dropped like the condition bits when nothing reads it."""
        self.items.append(("set", ((crflow.CARRY, expr),)))

    def rc0(self, i, reg_expr):
        if i.rc:
            self.cr0(reg_expr)

    def ea(self, i, update=False):
        if update:
            return f"(c->r[{i.rA}] + {i.d})"
        return f"({RA0(i.rA)} + {i.d})" if i.rA else h32(i.d)

    def eax(self, i):
        return f"({RA0(i.rA)} + c->r[{i.rB}])"

    def const_base(self, i):
        """Value of the base register, if it is a constant."""
        if i.rA == 0:
            return None
        # walk the section, not just this function: a split function keeps
        # its `lis rX,0xCC01` in the previous piece
        if i.addr != self.const_at[0]:
            stream, idx = self.prog.stream_at(i.addr)
            self.const_at = i.addr, resolve_const(stream, idx, i.rA, stop_at_return=True)
        return self.const_at[1]

    def mmio_base(self, i):
        """True if the base register is a constant pointing at hardware regs."""
        v = self.const_base(i)
        return v is not None and 0xCC000000 <= v < 0xCE000000

    def wgpipe(self, i):
        """True for a D-form access to the GX FIFO, 0xCC008000."""
        v = self.const_base(i)
        return v is not None and (v + i.d) & 0xFFFFFFF8 == 0xCC008000

    def save_helper(self, target):
        """The instructions of _savegpr_N and its kind: registers up to r31 or
        f31 stored below r11, or loaded from there."""
        cache = self.prog.__dict__.setdefault("save_helpers", {})
        if target not in cache:
            out = []
            stream, idx = self.prog.stream_at(target)
            while idx < len(stream):
                i = stream[idx]
                size = {36: 4, 32: 4, 54: 8, 50: 8}.get(i.opcd)
                if not size or i.rA != 11 or i.d != (i.rD - 32) * size:
                    break
                out.append(i)
                idx += 1
            ok = out and out[0].addr == target and out[-1].rD == 31 and stream[idx].w == 0x4E800020
            cache[target] = out if ok else None
        return cache[target]

    def call(self, target, ret_addr):
        saves = target in self.starts and self.save_helper(target)
        if saves:
            self.saving = True
            for i in saves:
                self.insn(i)
            self.saving = False
            return
        if target in self.starts and target not in self.overrides and target not in self.returns_twice:
            # nothing but reports reads it: see RT_LR in ppc_context.h
            self.emit(f"RT_LR(c, {h32(ret_addr)});")
        else:
            self.emit(f"(c)->lr = {h32(ret_addr)};")     # the context's own
        if target in self.returns_twice:
            # OSSaveContext: the setjmp must live in this (caller's) frame so a
            # later OSLoadContext can resume here with r3 = 1.
            self.has_setjmp = True
            self.emit("if (setjmp(*rt_save_context(c))) {}")
        elif target in self.starts:
            self.emit(f"{self.fname(target)}(c);", "call", target)
        else:
            self.emit(f"ppc_call_indirect(c, {h32(target)});", "call")

    def fname(self, target):
        """C name to call a function by: its replacement, if it has one."""
        o = self.overrides.get(target, "")
        return o if o and not o.startswith("wrap:") else f"x_{target:08X}"

    def is_spin_loop(self, i):
        """Backward branch over a body without stores or calls: a busy-wait on
        memory that only an interrupt can change (e.g. the scheduler idle loop)."""
        t = i.target
        if not (self.fn.start <= t <= i.addr):
            return False
        if (i.addr - t) // 4 > 24:
            return False
        for a in range(t, i.addr, 4):
            j = self.fn.insns[(a - self.fn.start) // 4]
            op = j.opcd
            if op in (36, 37, 38, 39, 44, 45, 47, 52, 53, 54, 55, 60, 61):
                return False
            if op == 31 and j.xo10 in (151, 183, 215, 247, 407, 439, 662, 663, 695, 727, 759, 918, 983, 150):
                return False
            if (j.is_b or j.is_bc or j.is_bclr or j.is_bcctr) and (j.lk or (j.is_b and not self.fn.contains(j.target))):
                return False
        return True

    def tail(self, target, cond=None):
        some = cond is not None
        if self.fn.contains(target) and target in self.fn.labels:
            jump, flow, arg = f"goto L_{target:08X};", "goto", (target, some)
        elif target in self.starts:
            jump, flow, arg = f"{{ {self.fname(target)}(c); return; }}", "tail", (target, some)
        else:
            jump, flow, arg = f"{{ ppc_call_indirect(c, {h32(target)}); return; }}", "tail", (None, some)
        self.emit(f"if ({cond}) {jump}" if some else jump, flow, arg)

    @contextlib.contextmanager
    def only_if(self, cond, i):
        """What is emitted inside runs if cond holds: a jump around it, which
        crflow and regflow can follow."""
        after = i.addr | 1
        if cond:
            self.emit(f"if (!({cond})) goto L_{after:08X};", "goto", (after, True))
        yield
        if cond:
            self.items.append(("label", after))

    def bcond(self, i):
        """C expression for the BO/BI condition (decrements CTR if needed)."""
        bo, bi = i.BO, i.BI
        parts = []
        if not bo & 0x04:
            self.emit("c->ctr--;")
            parts.append("c->ctr == 0" if bo & 0x02 else "c->ctr != 0")
        if not bo & 0x10:
            parts.append(self.crbit(bi) if bo & 0x08 else f"!{self.crbit(bi)}")
        return " && ".join(parts) if parts else None

    # --------------------------------------------------------------- lifting
    def header(self):
        # A function whose frame holds a setjmp keeps the plain pointer: the
        # context must be re-read after a longjmp resumes it, and that is one
        # place where promising no aliasing could let the compiler keep a stale
        # guest register in a host one.
        return f"void x_{self.fn.start:08X}({'RT_CTX_AGAIN' if self.has_setjmp else 'RT_CTX'}) {{"

    def lift(self):
        """First half: the function as items, or None if it is replaced."""
        fn = self.fn
        self.override = self.overrides.get(fn.start, "")
        self.wrap = self.override[5:] if self.override.startswith("wrap:") else None
        if self.override and not self.wrap:
            return None
        self.emit(f"RT_TRACE({h32(fn.start)});")
        # trim trailing padding after the last block-ending instruction
        insns = fn.insns
        last = len(insns)
        while last > 0 and insns[last - 1].w == 0:
            last -= 1
        for i in insns[:last]:
            if i.addr in fn.labels:
                self.items.append(("label", i.addr))
            try:
                self.insn(i)
            except Unhandled:
                self.emit(f"ppc_unimplemented(c, {h32(i.addr)}, {h32(i.w)});")
        if last == 0 or not insns[last - 1].ends_block:
            if fn.end in self.starts:
                self.emit(f"{self.fname(fn.end)}(c);", "tail", (fn.end, False))
            else:
                self.emit(f"ppc_fell_off(c, {h32(fn.end)});")
        # labels in the padding that was cut off
        self.items += [("label", i.addr) for i in insns[last:] if i.addr in fn.labels]
        self.small_data()
        return crflow.Body(self.items, self.has_setjmp)

    def small_data(self):
        """r2 and r13 point at the small data areas from the first function on
        and never change: their values, which make fixed addresses."""
        known = self.prog.small_data()
        if any(it[0] == "code" and f"c->r[{n}] = " in it[1] for n in known for it in self.items):
            return
        for n, v in known.items():
            old, new = f"c->r[{n}]", h32(v)
            for k, it in enumerate(self.items):
                if it[0] == "code" and old in it[1]:
                    self.items[k] = (it[0], it[1].replace(old, new)) + it[2:]
                elif it[0] == "set" and any(old in e for _, e in it[1]):
                    self.items[k] = ("set", tuple((b, e.replace(old, new)) for b, e in it[1]))

    def text(self, body, bodies, regs=None, wrapped=()):
        """Second half, once crflow.solve() knows every function."""
        name = f"x_{self.fn.start:08X}"
        if body is None:
            return [self.header(), f"\tRT_TRACE({h32(self.fn.start)});",
                    f"\t{self.override}(c);", "}", ""]
        r = regs[self.fn.start] if regs else None
        own = r.finish(regs, wrapped) if r else []
        decls, lines = crflow.render(body, bodies)
        decls = own + decls
        lines = [CALL.sub(r"\1(RT_C)", l) for l in lines]
        if self.sum_temps:
            decls.append("\tuint32_t t0, t1, t2;")
        if r and r.fast:
            end = ["\t" + r.give(lambda b: "0")] if r.ret else []
            return [r.signature(self.fn.start) + " {"] + decls + lines + end + ["}", ""] + r.door(self.fn.start)
        out = [self.header()] + decls + lines + ["}", ""]
        if self.wrap:
            # the recompiled body moves to g_XXXXXXXX; the hook decides when to run it
            g, o = "g" + name[1:], "o" + name[1:]
            out[0] = "static " + out[0].replace(name, g, 1)
            out += [f"static void {o}(PPCContext *k) {{ RT_ENTER(k, {g}); }}",
                    f"void {name}(RT_CTX) {{", f"\t{self.wrap}(c, {o});", "}", ""]
        return out

    def insn(self, i):
        op = i.opcd
        self.emit(f"/* {i.addr:08X} {i.w:08X} */")
        h = getattr(self, f"op{op}", None)
        if h is None:
            raise Unhandled
        h(i)

    # ---- branches
    def op18(self, i):          # b / bl
        if i.lk:
            if i.target == i.addr + 4:
                self.emit(f"c->lr = {h32(i.addr + 4)};")
            else:
                self.call(i.target, i.addr + 4)
        else:
            if self.is_spin_loop(i):
                self.emit("rt_poll(c);", "poll")
            self.tail(i.target)

    def op16(self, i):          # bc
        if not i.lk and self.is_spin_loop(i):
            self.emit("rt_poll(c);", "poll")
        cond = self.bcond(i)
        if i.lk:
            with self.only_if(cond, i):
                self.call(i.target, i.addr + 4)
        else:
            self.tail(i.target, cond)

    def op19(self, i):
        xo = i.xo10
        if xo == 16:            # bclr
            cond = self.bcond(i)
            if i.lk:
                with self.only_if(cond, i):
                    self.emit(f"{{ uint32_t t = c->lr; RT_LR(c, {h32(i.addr + 4)}); ppc_call_indirect(c, t); }}", "call")
            else:
                self.emit("return;" if cond is None else f"if ({cond}) return;", "ret", cond is not None)
        elif xo == 528:         # bcctr
            cond = None if i.BO & 0x10 else self.bcond(i)
            if i.lk:
                with self.only_if(cond, i):
                    self.emit(f"RT_LR(c, {h32(i.addr + 4)}); ppc_call_indirect(c, c->ctr);", "call")
                return
            jt = self.fn.jump_tables.get(i.addr)
            if cond:
                self.emit(f"if ({cond}) {{")
            if jt:
                self.emit("switch (c->ctr) {")
                for t in sorted(set(jt)):
                    self.emit(f"case {h32(t)}: goto L_{t:08X};", "goto", (t, True))
                self.emit("}")
            self.emit("ppc_call_indirect(c, c->ctr); return;", "tail", (None, bool(cond)))
            if cond:
                self.emit("}")
        elif xo == 0:           # mcrf
            self.cr_set(i.crfD, *(self.crbit(4 * i.crfS + k) for k in range(4)))
        elif xo in (33, 129, 193, 225, 257, 289, 417, 449):
            a, b = self.crbit(i.rA), self.crbit(i.rB)
            expr = {33: f"!({a} | {b})", 129: f"{a} & !{b}", 193: f"{a} ^ {b}",
                    225: f"!({a} & {b})", 257: f"{a} & {b}", 289: f"!({a} ^ {b})",
                    417: f"{a} | !{b}", 449: f"{a} | {b}"}[xo]
            if i.rA == i.rB and xo in (193, 289):       # crclr, crset
                expr = "0" if xo == 193 else "1"
            self.items.append(("set", ((i.rD, expr),)))
        elif xo == 150:         # isync
            pass
        elif xo == 50:          # rfi
            self.emit("ppc_rfi(c); return;", "ret", False)
        else:
            raise Unhandled

    def op17(self, i):
        self.emit(f"ppc_syscall(c, {h32(i.addr)});")

    def op3(self, i):           # twi
        self.emit(f"ppc_trap(c, {h32(i.addr)});")

    # ---- integer immediate
    def op7(self, i):
        self.emit(f"{R(i.rD)} = (uint32_t)((int32_t){R(i.rA)} * {i.simm});")

    def op8(self, i):
        # no borrow: read before rD, which can be the same register
        self.carry(f"{R(i.rA)} <= {h32(i.simm)}")
        self.emit(f"{R(i.rD)} = {h32(i.simm)} - {R(i.rA)};")

    def op10(self, i):
        self.cr_cmp(i.crfD, R(i.rA), h32(i.uimm))

    def op11(self, i):
        self.cr_cmp(i.crfD, f"(int32_t){R(i.rA)}", i.simm)

    def op12(self, i, rec=False):
        self.emit(f"{R(i.rD)} = {R(i.rA)} + {h32(i.simm)};")
        self.carry(f"{R(i.rD)} < {h32(i.simm)}")
        if rec:
            self.cr0(R(i.rD))

    def op13(self, i):
        self.op12(i, True)

    def op14(self, i):
        self.emit(f"{R(i.rD)} = {RA0(i.rA)} + {h32(i.simm)};" if i.rA else f"{R(i.rD)} = {h32(i.simm)};",
                  meta=("addi", i.rD, i.rA, i.simm) if i.rA else None)

    def op15(self, i):
        v = h32(i.simm << 16)
        self.emit(f"{R(i.rD)} = {RA0(i.rA)} + {v};" if i.rA else f"{R(i.rD)} = {v};")

    def op20(self, i):
        m = mask(i.mb, i.me)
        self.emit(f"{R(i.rA)} = (ROTL32({R(i.rS)}, {i.sh}) & {h32(m)}) | ({R(i.rA)} & {h32(~m)});")
        self.rc0(i, R(i.rA))

    def op21(self, i):
        m = mask(i.mb, i.me)
        self.emit(f"{R(i.rA)} = ROTL32({R(i.rS)}, {i.sh}) & {h32(m)};")
        self.rc0(i, R(i.rA))

    def op23(self, i):
        m = mask(i.mb, i.me)
        self.emit(f"{R(i.rA)} = ROTL32({R(i.rS)}, {R(i.rB)}) & {h32(m)};")
        self.rc0(i, R(i.rA))

    def op24(self, i):
        if i.w == 0x60000000:
            return              # nop
        self.emit(f"{R(i.rA)} = {R(i.rS)} | {h32(i.uimm)};")

    def op25(self, i):
        self.emit(f"{R(i.rA)} = {R(i.rS)} | {h32(i.uimm << 16)};")

    def op26(self, i):
        self.emit(f"{R(i.rA)} = {R(i.rS)} ^ {h32(i.uimm)};")

    def op27(self, i):
        self.emit(f"{R(i.rA)} = {R(i.rS)} ^ {h32(i.uimm << 16)};")

    def op28(self, i):
        self.emit(f"{R(i.rA)} = {R(i.rS)} & {h32(i.uimm)};")
        self.cr0(R(i.rA))

    def op29(self, i):
        self.emit(f"{R(i.rA)} = {R(i.rS)} & {h32(i.uimm << 16)};")
        self.cr0(R(i.rA))

    # ---- loads / stores (D-form)
    def acc(self, fn, i=None):
        """Accessor name for a memory op: static MMIO, checked, or plain.
        Stack (r1) and small-data (r2, r13) bases never point at hardware."""
        if i is not None and i.rA in (1, 2, 13) or self.saving:
            return fn
        if i is not None and self.mmio_base(i):
            return "mmio_" + fn
        if self.hw_func:
            return "chk_" + fn
        return fn

    def dform(self, i):
        """"base, displacement" for a D-form access, kept apart so the page
        lookup comes from the base alone and several accesses off one base
        share it. None when the address must be computed whole: no base
        register, or a base that is a constant hardware address."""
        if i.rA == 0 or self.mmio_base(i):
            return None
        return f"{R(i.rA)}, {i.d}"

    def _load(self, i, fn, sign_cast="", update=False):
        fn = self.acc(fn, i)
        args = None if update else self.dform(i)
        if args:
            self.emit(f"{R(i.rD)} = {sign_cast}{fn}_o({args});",
                      meta=("ld", (i.rD,), i.rA, i.d) if fn == "ld32" else None)
            return
        ea = self.ea(i, update)
        if update:
            self.emit(f"{{ uint32_t ea = {ea}; {R(i.rD)} = {sign_cast}{fn}(ea); c->r[{i.rA}] = ea; }}")
        else:
            self.emit(f"{R(i.rD)} = {sign_cast}{fn}({ea});")

    def _store(self, i, fn, val, update=False, ea=None):
        if not update and not ea and fn in ("st8", "st16", "st32", "stf32") and self.wgpipe(i):
            self.emit(f"wg_{fn}({'(float)' if fn == 'stf32' else ''}{val});")
            return
        fn = self.acc(fn, i)
        args = None if (update or ea) else self.dform(i)
        if args:
            size = {"8": 1, "6": 2, "4": 8}.get(fn[-1], 4)
            regs = {36: (i.rS,), 54: (32 + i.rS,)}.get(i.opcd, ())
            self.emit(f"{fn}_o({args}, {val});", meta=("st", regs, i.rA, i.d, size))
            return
        ea = ea or self.ea(i, update)
        if update:
            self.emit(f"{{ uint32_t ea = {ea}; {fn}(ea, {val}); c->r[{i.rA}] = ea; }}",
                      meta=("stwu", i.d) if i.w >> 16 == 0x9421 else None)
        else:
            self.emit(f"{fn}({ea}, {val});")

    def op32(self, i): self._load(i, "ld32")
    def op33(self, i): self._load(i, "ld32", update=True)
    def op34(self, i): self._load(i, "ld8")
    def op35(self, i): self._load(i, "ld8", update=True)
    def op40(self, i): self._load(i, "ld16")
    def op41(self, i): self._load(i, "ld16", update=True)
    def op42(self, i): self._load(i, "ld16", "(uint32_t)(int16_t)")
    def op43(self, i): self._load(i, "ld16", "(uint32_t)(int16_t)", True)
    def op36(self, i): self._store(i, "st32", R(i.rS))
    def op37(self, i): self._store(i, "st32", R(i.rS), True)
    def op38(self, i): self._store(i, "st8", f"(uint8_t){R(i.rS)}")
    def op39(self, i): self._store(i, "st8", f"(uint8_t){R(i.rS)}", True)
    def op44(self, i): self._store(i, "st16", f"(uint16_t){R(i.rS)}")
    def op45(self, i): self._store(i, "st16", f"(uint16_t){R(i.rS)}", True)

    def op46(self, i):          # lmw
        base = R(i.rA)
        if i.rA >= i.rD:
            self.emit(f"t0 = {base};")
            self.sum_temps = True
            base = "t0"
        for n, k in enumerate(range(i.rD, 32)):
            self.emit(f"{R(k)} = ld32_o({base}, {i.d + 4 * n});",
                      meta=("ld", (k,), i.rA, i.d + 4 * n) if base != "t0" else None)

    def op47(self, i):          # stmw
        for n, k in enumerate(range(i.rS, 32)):
            self.emit(f"st32_o({R(i.rA)}, {i.d + 4 * n}, {R(k)});", meta=("st", (k,), i.rA, i.d + 4 * n, 4))

    def _lfs(self, i, ea, update, indexed=False):
        # indexed (lfsx/lfsux): the address needs rB, so it cannot be split
        # into base+displacement -- the D-form field is not a displacement.
        args = None if (update or indexed) else self.dform(i)
        if args:
            self.emit(f"{F(i.rD)} = {P1(i.rD)} = ldf32_o({args});")
            return
        self.emit(f"{{ uint32_t ea = {ea}; {F(i.rD)} = {P1(i.rD)} = ldf32(ea);"
                  + (f" c->r[{i.rA}] = ea;" if update else "") + " }")

    def _lfd(self, i, ea, update, indexed=False):
        args = None if (update or indexed) else self.dform(i)
        if args:
            self.emit(f"{FU(i.rD)} = ld64_o({args});", meta=("ld", (32 + i.rD,), i.rA, i.d))
            return
        self.emit(f"{{ uint32_t ea = {ea}; {FU(i.rD)} = ld64(ea);"
                  + (f" c->r[{i.rA}] = ea;" if update else "") + " }")

    def op48(self, i): self._lfs(i, self.ea(i), False)
    def op49(self, i): self._lfs(i, self.ea(i, True), True)
    def op50(self, i): self._lfd(i, self.ea(i), False)
    def op51(self, i): self._lfd(i, self.ea(i, True), True)
    def op52(self, i): self._store(i, "stf32", F(i.rS))
    def op53(self, i): self._store(i, "stf32", F(i.rS), True)
    def op54(self, i): self._store(i, "st64", FU(i.rS))
    def op55(self, i): self._store(i, "st64", FU(i.rS), True)

    # ---- paired-single quantized load/store
    def _psq(self, store, ea, w, gqr, frn, update_ra=None, at=None):
        """Inline fast path for float (unquantized) GQR types 0-3, which the
        SDK's matrix and vector code uses; the runtime handles the rest."""
        upd = f" c->r[{update_ra}] = ea;" if update_ra is not None else ""
        if store:
            # checked: GX matrix uploads psq_st into the write-gather pipe
            fast = (f"chk_stf32(ea, {F(frn)});" if w else
                    f"chk_stf32x2(ea, {F(frn)}, {P1(frn)});")
            cond = f"!(c->gqr[{gqr}] & 4u)"
            slow = f"{{ (c)->f[{frn}].d = {F(frn)}; (c)->ps1[{frn}] = {P1(frn)}; ppc_psq_st(c, ea, {w}, {gqr}, {frn}); }}"
        else:
            fast = f"{F(frn)} = ldf32(ea); {P1(frn)} = {'1.0' if w else 'ldf32(ea + 4)'};"
            cond = f"!(c->gqr[{gqr}] & 0x40000u)"
            slow = f"{{ ppc_psq_l(c, ea, {w}, {gqr}, {frn}); {F(frn)} = (c)->f[{frn}].d; {P1(frn)} = (c)->ps1[{frn}]; }}"
        if gqr == 0:        # always 0, "float": the SDK sets it once, at start
            meta = None
            if at and not w:
                both = (32 + frn, 64 + frn)
                meta = ("st", both, *at, 8) if store else ("ld", both, *at)
            self.emit(f"{{ uint32_t ea = {ea}; {fast}{upd} }}", meta=meta)
        else:
            self.emit(f"{{ uint32_t ea = {ea}; if ({cond}) {{ {fast} }} else {slow}{upd} }}")

    def op56(self, i):
        self._psq(False, f"({RA0(i.rA)} + {i.ps_d})", i.ps_w, i.ps_i, i.rD, at=(i.rA, i.ps_d))

    def op57(self, i):
        self._psq(False, f"(c->r[{i.rA}] + {i.ps_d})", i.ps_w, i.ps_i, i.rD, i.rA)

    def op60(self, i):
        self._psq(True, f"({RA0(i.rA)} + {i.ps_d})", i.ps_w, i.ps_i, i.rS, at=(i.rA, i.ps_d))

    def op61(self, i):
        self._psq(True, f"(c->r[{i.rA}] + {i.ps_d})", i.ps_w, i.ps_i, i.rS, i.rA)

    # ---- opcode 31
    def op31(self, i):
        xo = i.xo10
        d, a, b, s = i.rD, i.rA, i.rB, i.rS
        arith = xo & 0x1FF   # strip OE
        simple = {
            28: f"{R(a)} = {R(s)} & {R(b)};",
            60: f"{R(a)} = {R(s)} & ~{R(b)};",
            124: f"{R(a)} = ~({R(s)} | {R(b)});",
            284: f"{R(a)} = ~({R(s)} ^ {R(b)});",
            316: f"{R(a)} = {R(s)} ^ {R(b)};",
            412: f"{R(a)} = {R(s)} | ~{R(b)};",
            444: f"{R(a)} = {R(s)} | {R(b)};",
            476: f"{R(a)} = ~({R(s)} & {R(b)});",
            24: f"{R(a)} = ({R(b)} & 0x20) ? 0 : {R(s)} << ({R(b)} & 31);",
            536: f"{R(a)} = ({R(b)} & 0x20) ? 0 : {R(s)} >> ({R(b)} & 31);",
            26: f"{R(a)} = ppc_clz({R(s)});",
            922: f"{R(a)} = (uint32_t)(int16_t){R(s)};",
            954: f"{R(a)} = (uint32_t)(int8_t){R(s)};",
        }
        arith_ops = {
            266: f"{R(d)} = {R(a)} + {R(b)};",
            40: f"{R(d)} = {R(b)} - {R(a)};",
            104: f"{R(d)} = -{R(a)};",
            235: f"{R(d)} = (uint32_t)((int32_t){R(a)} * (int32_t){R(b)});",
            75: f"{R(d)} = (uint32_t)(((int64_t)(int32_t){R(a)} * (int32_t){R(b)}) >> 32);",
            11: f"{R(d)} = (uint32_t)(((uint64_t){R(a)} * {R(b)}) >> 32);",
            491: f"{R(d)} = ppc_divw({R(a)}, {R(b)});",
            459: f"{R(d)} = {R(b)} ? {R(a)} / {R(b)} : 0;",
        }
        if xo in simple:
            self.emit(simple[xo], meta=("mr", a, s) if xo == 444 and s == b else None)
            self.rc0(i, R(a))
            return
        if arith in arith_ops and (arith == xo or arith not in (11, 75)):
            self.emit(arith_ops[arith])
            self.rc0(i, R(d))
            return
        if xo in (792, 824):    # sraw, srawi
            n = R(b) if xo == 792 else i.sh
            self.carry(f"ppc_sraw_ca({R(s)}, {n})")
            self.emit(f"{R(a)} = ppc_sraw({R(s)}, {n});" if xo == 792 else
                      f"{R(a)} = (uint32_t)((int32_t){R(s)} >> {n});")
            self.rc0(i, R(a))
            return
        # addc, subfc, adde, subfe, addze, subfze, addme, subfme
        x, y, k = {10: (R(a), R(b), 0), 8: (f"~{R(a)}", R(b), 1),
                   138: (R(a), R(b), None), 136: (f"~{R(a)}", R(b), None),
                   202: (R(a), "0u", None), 200: (f"~{R(a)}", "0u", None),
                   234: (R(a), "0xFFFFFFFFu", None), 232: (f"~{R(a)}", "0xFFFFFFFFu", None),
                   }.get(arith, (None, None, None))
        if x:
            k = self.crbit(crflow.CARRY) if k is None else k
            # the sum of two registers and a carry, kept until the carry is out
            self.emit(f"t0 = {x}; t1 = {y}; t2 = {k};")
            self.emit(f"{R(d)} = t0 + t1 + t2;")
            self.carry("((uint64_t)t0 + t1 + t2) >> 32")
            self.sum_temps = True
            self.rc0(i, R(d))
            return
        X = self.eax(i)
        loads = {23: ("ld32", ""), 87: ("ld8", ""), 279: ("ld16", ""),
                 343: ("ld16", "(uint32_t)(int16_t)"), 534: ("ld32_le", ""),
                 790: ("ld16_le", ""), 20: ("ld32", "")}
        loads_u = {55: ("ld32", ""), 119: ("ld8", ""), 311: ("ld16", ""),
                   375: ("ld16", "(uint32_t)(int16_t)")}
        stores = {151: ("st32", R(s)), 215: ("st8", f"(uint8_t){R(s)}"),
                  407: ("st16", f"(uint16_t){R(s)}"), 662: ("st32_le", R(s)),
                  918: ("st16_le", f"(uint16_t){R(s)}"), 983: ("st32", f"(uint32_t){FU(s)}"),
                  663: ("stf32", F(s)), 727: ("st64", FU(s))}
        stores_u = {183: ("st32", R(s)), 247: ("st8", f"(uint8_t){R(s)}"),
                    439: ("st16", f"(uint16_t){R(s)}"), 695: ("stf32", F(s)),
                    759: ("st64", FU(s))}
        if xo in loads:
            fn, cast = loads[xo]
            self.emit(f"{R(d)} = {cast}{self.acc(fn)}({X});")
        elif xo in loads_u:
            fn, cast = loads_u[xo]
            self.emit(f"{{ uint32_t ea = {X}; {R(d)} = {cast}{self.acc(fn)}(ea); c->r[{a}] = ea; }}")
        elif xo in stores:
            fn, val = stores[xo]
            self.emit(f"{self.acc(fn)}({X}, {val});")
        elif xo == 150:         # stwcx.
            self.emit(f"st32({X}, {R(s)});")
            self.cr_set(0, "0", "0", "1")
        elif xo in stores_u:
            fn, val = stores_u[xo]
            self.emit(f"{{ uint32_t ea = {X}; {self.acc(fn)}(ea, {val}); c->r[{a}] = ea; }}")
        elif xo == 535:
            self._lfs(i, X, False, indexed=True)
        elif xo == 567:
            self._lfs(i, X, True, indexed=True)
        elif xo == 599:
            self._lfd(i, X, False, indexed=True)
        elif xo == 631:
            self._lfd(i, X, True, indexed=True)
        elif xo == 0:
            self.cr_cmp(i.crfD, f"(int32_t){R(a)}", f"(int32_t){R(b)}")
        elif xo == 32:
            self.cr_cmp(i.crfD, R(a), R(b))
        elif xo == 339:
            self.emit(self.mfspr(d, i.spr), "getcr" if i.spr == 1 else None,
                      meta=("mr", d, regflow.LR) if i.spr == 8 else None)
        elif xo == 467:
            self.emit(self.mtspr(s, i.spr), *(("setcr", 1 << crflow.CARRY) if i.spr == 1 else ()))
        elif xo == 371:
            self.emit(f"{R(d)} = ppc_mftb(c, {i.spr});")
        elif xo == 19:
            self.emit(f"{R(d)} = ppc_get_cr(c);", "getcr")
        elif xo == 144:
            fields = (i.w >> 12) & 0xFF
            self.emit(f"ppc_set_cr(c, {R(s)}, 0x{fields:02X});", "setcr",
                      sum(0xF << 4 * n for n in range(8) if fields & 0x80 >> n))
        elif xo == 83:
            self.emit(f"{R(d)} = c->msr;")
        elif xo == 146:
            self.emit(f"ppc_mtmsr(c, {R(s)});")
        elif xo == 512:
            self.cr_set(i.crfD, "c->so", "c->ov", self.crbit(crflow.CARRY), "0")
            self.emit("c->so = c->ov = 0;")
            self.carry("0")
        elif xo == 1014:
            self.emit(f"ppc_dcbz({X});")
        elif xo in (54, 86, 246, 278, 470, 982, 598, 854, 306, 566):
            pass                # cache / sync / tlb: no-op
        elif xo == 4:
            self.emit(f"ppc_trap(c, {h32(i.addr)});")
        elif xo == 597:
            self.plain = True
            self.emit(f"ppc_lswi(c, {RA0(a)}, {d}, {b or 32});")
        elif xo == 725:
            self.plain = True
            self.emit(f"ppc_stswi(c, {RA0(a)}, {s}, {b or 32});")
        elif xo in (210, 242, 595, 659):
            pass                # segment registers: unused on Wii
        else:
            raise Unhandled

    def mfspr(self, d, spr):
        if spr == 8:
            return f"{R(d)} = c->lr;"
        if spr == 9:
            return f"{R(d)} = c->ctr;"
        if spr == 1:
            return f"{R(d)} = ppc_get_xer(c);"
        if 912 <= spr <= 919:
            return f"{R(d)} = c->gqr[{spr - 912}];"
        return f"{R(d)} = ppc_mfspr(c, {spr});"

    def mtspr(self, s, spr):
        if spr == 8:
            return f"c->lr = {R(s)};"
        if spr == 9:
            return f"c->ctr = {R(s)};"
        if spr == 1:
            return f"ppc_set_xer(c, {R(s)});"
        if 912 <= spr <= 919:
            return f"c->gqr[{spr - 912}] = {R(s)};"
        return f"ppc_mtspr(c, {spr}, {R(s)});"

    # ---- floating point
    def _fr(self, i, expr, single, ps1_from_ps0=None):
        d = i.rD
        if single:
            self.emit(f"{F(d)} = {P1(d)} = (double)(float)({expr});")
        else:
            self.emit(f"{F(d)} = {expr};")
        if i.rc:
            self.cr1()

    def _fp_arith(self, i, single):
        a, b, cc = F(i.rA), F(i.rB), F(i.rC)
        xo = i.xo5
        e = {18: f"{a} / {b}", 20: f"{a} - {b}", 21: f"{a} + {b}", 25: f"{a} * {cc}",
             28: f"{a} * {cc} - {b}", 29: f"{a} * {cc} + {b}",
             30: f"-({a} * {cc} - {b})", 31: f"-({a} * {cc} + {b})",
             23: f"({a} >= 0.0) ? {cc} : {b}", 24: f"1.0 / {b}",
             26: f"ppc_frsqrte({b})", 22: f"sqrt({b})"}.get(xo)
        if e is None:
            return False
        if xo == 23:
            single = False
        self._fr(i, e, single)
        return True

    def op59(self, i):
        if not self._fp_arith(i, True):
            raise Unhandled

    def op63(self, i):
        xo = i.xo10
        d, b = i.rD, i.rB
        if xo & 0x10 and self._fp_arith(i, False):
            return
        if xo in (0, 32):
            self.cr_fcmp(i.crfD, F(i.rA), F(b))
        elif xo == 12:
            self.emit(f"{F(d)} = {P1(d)} = (double)(float){F(b)};")
        elif xo in (14, 15):
            self.emit(f"{FU(d)} = ppc_fctiw(c, {F(b)}, {1 if xo == 15 else 0});")
        elif xo == 40:
            self.emit(f"{FU(d)} = {FU(b)} ^ 0x8000000000000000ull;")
        elif xo == 72:
            self.emit(f"{FU(d)} = {FU(b)};")
        elif xo == 136:
            self.emit(f"{FU(d)} = {FU(b)} | 0x8000000000000000ull;")
        elif xo == 264:
            self.emit(f"{FU(d)} = {FU(b)} & 0x7FFFFFFFFFFFFFFFull;")
        elif xo == 583:
            self.emit(f"{FU(d)} = c->fpscr;")
        elif xo == 711:
            self.emit(f"ppc_mtfsf(c, 0x{(i.w >> 17) & 0xFF:02X}, (uint32_t){FU(b)});")
        elif xo == 38:
            self.emit(f"c->fpscr |= 0x80000000u >> {d};")
        elif xo == 70:
            self.emit(f"c->fpscr &= ~(0x80000000u >> {d});")
        elif xo == 134:
            sh = (7 - i.crfD) * 4
            self.emit(f"c->fpscr = (c->fpscr & ~(0xFu << {sh})) | ({(i.w >> 12) & 0xF}u << {sh});")
        elif xo == 64:
            self.emit(f"ppc_mcrfs(c, {i.crfD}, {i.crfS});", "setcr", 0xF << 4 * i.crfD)
        else:
            raise Unhandled
        if i.rc and xo not in (0, 32, 64):
            self.cr1()

    # ---- paired singles (opcode 4)
    def op4(self, i):
        d, a, b, cc = i.rD, i.rA, i.rB, i.rC
        xo10, xo6, xo5 = i.xo10, (i.w >> 1) & 0x3F, i.xo5
        A0, A1, B0, B1, C0, C1 = F(a), P1(a), F(b), P1(b), F(cc), P1(cc)
        if xo6 in (6, 7, 38, 39):
            store, upd = xo6 & 1, xo6 >= 38
            reg = i.rS if store else d
            self._psq(store, self.eax(i), i.ps_wx, i.ps_ix, reg, a if upd else None)
            return
        pair = None
        if xo10 in (0, 32, 64, 96):
            v = (A0, B0) if xo10 in (0, 32) else (A1, B1)
            self.cr_fcmp(i.crfD, *v)
            return
        if xo10 == 40:
            pair = (f"-{B0}", f"-{B1}")
        elif xo10 == 72:
            pair = (B0, B1)
        elif xo10 == 136:
            pair = (f"-fabs({B0})", f"-fabs({B1})")
        elif xo10 == 264:
            pair = (f"fabs({B0})", f"fabs({B1})")
        elif xo10 == 528:
            pair = (A0, B0)
        elif xo10 == 560:
            pair = (A0, B1)
        elif xo10 == 592:
            pair = (A1, B0)
        elif xo10 == 624:
            pair = (A1, B1)
        elif xo10 == 1014:
            self.emit(f"ppc_dcbz({self.eax(i)});")
            return
        rnd = True
        if pair is not None:
            rnd = xo10 >= 528    # merges round to single, moves do not
        else:
            pair = {
                10: (f"{A0} + {B1}", C1),
                11: (C0, f"{A0} + {B1}"),
                12: (f"{A0} * {C0}", f"{A1} * {C0}"),
                13: (f"{A0} * {C1}", f"{A1} * {C1}"),
                14: (f"{A0} * {C0} + {B0}", f"{A1} * {C0} + {B1}"),
                15: (f"{A0} * {C1} + {B0}", f"{A1} * {C1} + {B1}"),
                18: (f"{A0} / {B0}", f"{A1} / {B1}"),
                20: (f"{A0} - {B0}", f"{A1} - {B1}"),
                21: (f"{A0} + {B0}", f"{A1} + {B1}"),
                23: (f"({A0} >= 0.0) ? {C0} : {B0}", f"({A1} >= 0.0) ? {C1} : {B1}"),
                24: (f"1.0 / {B0}", f"1.0 / {B1}"),
                25: (f"{A0} * {C0}", f"{A1} * {C1}"),
                26: (f"ppc_frsqrte({B0})", f"ppc_frsqrte({B1})"),
                28: (f"{A0} * {C0} - {B0}", f"{A1} * {C1} - {B1}"),
                29: (f"{A0} * {C0} + {B0}", f"{A1} * {C1} + {B1}"),
                30: (f"-({A0} * {C0} - {B0})", f"-({A1} * {C1} - {B1})"),
                31: (f"-({A0} * {C0} + {B0})", f"-({A1} * {C1} + {B1})"),
            }.get(xo5)
            if pair is None:
                raise Unhandled
        cast = "(double)(float)" if rnd else ""
        self.emit(f"{{ double t0 = {cast}({pair[0]}), t1 = {cast}({pair[1]}); {F(d)} = t0; {P1(d)} = t1; }}")
        if i.rc:
            self.cr1()


def lift_function(prog, fn, starts, overrides, returns_twice=()):
    """One function by itself; nothing is known of the ones it calls."""
    f = FunctionLifter(prog, fn, starts, overrides, returns_twice)
    body = f.lift()
    bodies = {fn.start: body} if body else {}
    crflow.solve(bodies)
    return f.text(body, bodies)
