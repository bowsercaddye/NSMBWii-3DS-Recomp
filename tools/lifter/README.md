# Lifter test tools

Two tools for working on `recomp/lift.py` without a disc image or a console.

## `difftest.py` — is the change semantics-preserving?

Generates random PowerPC programs, lifts each one with **two** checkouts of the
recompiler, compiles both against the real runtime headers, runs both on the
same random guest state and compares every observable byte afterwards: all 32
GPRs, all 32 FPRs and their paired-single halves, the eight condition register
fields, LR, CTR, the XER bits, FPSCR, and a hash of guest memory.

```bash
git worktree add /tmp/ref HEAD~1          # whatever you are comparing against
python3 tools/lifter/difftest.py /tmp/ref . 400
```

Every guest page is mapped onto one scratch page, so any address a program
computes is valid and both variants see identical aliasing. `bl` goes to a stub
that clobbers the volatile registers and rewrites the condition register, and
`rt_poll` always fires into a handler that does the same, so the points where
a cached register has to be written back are actually exercised.

Generated programs anchor every base register into the mapped region before
each access, so the test is about the lifter and not about where a wild pointer
lands. Half of them open with a hardware base, which puts the whole function on
the checked accessors. Between them the programs cover the plain, checked and
MMIO accessors, 32- and 64-bit float accesses, both sides of the condition
register heuristic, CR logical ops, `mfcr`/`mtcrf`/`mcrf`/`mcrxr`, float
compares and rc-forms, and backward loops (where `rt_poll` fires).

A mismatch prints the differing lines and leaves the program in `fail_<n>.s`.

Needs `binutils-powerpc-linux-gnu` and a host `gcc`.

## `codegen_cost.py` — did the change make the code smaller?

Lifts the kernels in `kernels.s`, compiles them for ARMv6k and counts the
instructions, loads and stores GCC emits for each. Run it before and after a
change. The kernels stand for the shapes that matter in this game: a
compare-heavy leaf, 4x4 matrix math, a copy loop, C++ call dispatch, stack
traffic, and compares interleaved with calls.

```bash
python3 tools/lifter/codegen_cost.py            # add compiler flags if you like
```

Needs `arm-none-eabi-gcc` (devkitARM's `arm-none-eabi-gcc` works too).

Neither tool proves the lifter itself is right — only that two versions of it
agree, and which produces less code. They are there so a change to the
generated code can be judged before anyone waits an hour for a full rebuild.
