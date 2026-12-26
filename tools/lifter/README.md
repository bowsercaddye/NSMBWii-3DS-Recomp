# Lifter test tools

The *lifter* (`recomp/lift.py`, with `recomp/crflow.py`) turns PowerPC functions into C.
These tools judge a change to it before anyone waits for a full build. Only `abtest.py`
needs the disc image, none needs a console.

| Tool | Question it answers | Needs |
|---|---|---|
| `difftest.py` | does the new code still do the same thing? | `binutils-powerpc-linux-gnu`, a host `gcc` |
| `abtest.py` | does every function of the game still do the same thing? | the generated code of both versions, Visual Studio |
| `codegen_cost.py` | is the new code smaller? | the same binutils, `arm-none-eabi-gcc` (devkitARM's works) |
| `biascheck.c` | do guest addresses still land in the right place? | a host `gcc` |

The PowerPC binutils are a package on Linux and WSL; devkitPro does not bring them.

## `difftest.py`

Makes random PowerPC programs, translates each with **two** checkouts of the project, runs
both on the same random state and compares everything a program can leave behind: all
integer and float registers with their paired halves, the condition register, LR, CTR,
XER, FPSCR, and a hash of guest memory.

```bash
git worktree add /tmp/ref HEAD~1          # the version to compare against
python3 tools/lifter/difftest.py /tmp/ref . 400
```

- Every guest page is mapped onto one scratch page, so any address is valid and both
  versions see the same aliasing.
- `bl` goes to a stub that overwrites the volatile registers and the condition register,
  and `rt_poll` always fires into a handler that does the same: the places where a value
  kept in a C variable must be written back are really exercised.
- Every access gets a valid base register first, so the test is about the lifter and not
  about wild pointers. Half of the programs start with a hardware address, which puts the
  whole function on the checked accessors.
- The programs cover plain, checked and hardware accesses, 32 and 64 bit floats, condition
  register logic, `mfcr`/`mtcrf`/`mcrf`/`mcrxr`, float compares, and backward loops.

A mismatch prints the lines that differ and leaves the program in `fail_<n>.s`.

## `abtest.py`

The same on the game's own functions, all 39,000, in two versions of `build/gen`:

```bash
python tools/lifter/abtest.py <old_gen> <new_gen> <work_dir> <chunk>
```

It takes one `ppc_recomp_<chunk>.c` at a time and compares memory, the calls made with the
registers they read, and what a caller may read afterwards. Its output contains game code:
keep it out of the repository.

The input is random, so a few functions differ in registers that hold nothing: `f1` after a
function that never sets it, or `r3` after one that returns nothing. When the functions got
parameters it was 93 of 39,007; each kind was looked at.

`tools/compare_runs.py` asks the same of the whole game while it plays. Do both: `abtest.py` does
not look at the stack, and a run only sees the courses it goes to.

## `codegen_cost.py`

Translates the kernels in `kernels.s`, compiles them for the 3DS's ARM11 and counts
instructions, loads and stores. Run it before and after a change.

```bash
python3 tools/lifter/codegen_cost.py            # compiler flags can be added
```

The kernels are the shapes that matter in this game: a leaf full of compares, 4x4 matrix
math, a copy loop, C++ calls, stack traffic, compares between calls.

## What they do not see

- `difftest.py` and `codegen_cost.py` work on **one function at a time**, through
  `lift_function()`. A real build looks at the whole program (`crflow.py`, `regflow.py`) and
  drops what no function reads, not even across calls. That part is checked on the game's
  own functions, with `abtest.py`.
- They show that two versions **agree**, not that either is right.
- Fewer instructions is not always faster: on an Old 3DS, which has 16 KiB of instruction
  cache and no second level, total code *size* counted for more.
