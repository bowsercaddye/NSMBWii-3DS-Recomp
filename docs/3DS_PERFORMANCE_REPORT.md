# New 3DS performance and stability report

Scope: the static recompilation of NSMBW (SMNE01) running on the New 3DS
through `runtime/` (citro3d backend `gfx_c3d.c`). This report covers the
working tree as of 2026-10-30, including the then-uncommitted GPU transform path
(`vshader_tl.v.pica`, `gfx_draw_raw`).

> **§2.1 is stale.** Its CPU-transform fallback counts were overtaken hours
> later by commit `1257919`, which took them to zero. See [§9](#9-the-gpu-transform-path-is-already-complete)
> before planning any GPU-transform work.

Every number is tagged:
- **[measured]**: from a log in this repository's runs (Azahar `log.txt`,
  PC `NSMBW_PROFILE` sampling, generated-code statistics);
- **[estimate]**: an engineering estimate with the reasoning given; not measured.

Azahar numbers are not hardware numbers. Azahar fixes its own emulated CPU
speed (the log shows `ConfigureNew3DSCPU` unimplemented), and SVCs are
expensive there. Relative shares are still meaningful; absolute FPS must be
measured on a console.

---

## 1. Architecture assessment

```
game.iso ──► recomp/ (Python)            build/gen/ppc_recomp_*.c   3.48 M lines, 39,007 functions
              analyze.py: functions,
              lift.py:   PPC → C, one C function per guest function

runtime/
  cpu.c         SPR/MSR, psq_l/psq_st, indirect calls (binary search), LC DMA
  memory.c      88 MiB guest RAM, 64 KiB page table g_memmap[65536]
  hle_os.c      OS threads = host threads with a baton (one runs at a time),
                interrupts polled (rt_poll), virtual guest clock
  hw.c / gx.c   MMIO, VI/PI/DSP/AI, GX FIFO parser (BP/CP/XF registers)
  gx_vertex.c   vertex loader, CPU transform/lighting/texgen (fallback)
  gx_texture.c  texture decode + cache (half size above 512 on 3DS)
  gfx_c3d.c     GX → citro3d: TEV → PICA combiners, EFB copies as render
                targets, GPU transform (vshader_tl.v.pica)
  ax_hle.c dsp.c  audio
```

Design decisions that matter for performance:

1. **Guest registers live in memory** (`PPCContext *c`, `c->r[]`, `c->f[]`,
   `c->cr[]`). Every guest instruction reads and writes that struct.
2. **All memory accesses go through `host_ptr()`**, which returns `uint8_t *`
   (`runtime/include/ppc_context.h`). A `char` pointer may alias anything, so
   after every guest store the C compiler must assume `c->r[]` changed and
   reload it. This is the single biggest code-quality problem in the
   generated code (§3, P3).
3. **One GX primitive = one 3DS draw.** `gx_draw_primitive` (gx_vertex.c) ends
   in `gfx_draw_raw` / `gfx_draw_indexed`, each doing the full per-draw setup
   (textures, TEV program, fragment ops, scissor, uniforms, `C3D_DrawElements`).
   The PC OpenGL backend merges draws; the 3DS backend does not.
4. **Everything runs on core 0.** `plat_cpu_count()` returns 1 on 3DS
   (`platform_3ds.c`), so `hw.c` never starts the GX thread: FIFO parsing,
   vertex work and citro3d submission run inline with the game.

## 2. Measured profile

### 2.1 3DS (Azahar, your session of 2026-10-30 19:00–19:30, heavy scene)

From `sdmc:/3ds/nsmbw/log.txt`, `[prof]` and `[tl]` lines (counters per 120
presented frames, divided by 120) **[measured]**:

| Per frame | Value |
|---|---|
| FPS | 0.6 |
| draws sent through the GPU transform | ~7,550 |
| draws falling back to the CPU transform: texture matrix index per vertex | ~4,255 *(now 0, see §9)* |
| draws falling back to the CPU transform: lit color channel | ~391 *(now 0, see §9)* |
| **total draws** | **~12,200** |
| CPU time: draw submission | 38–40 % |
| CPU time: vertex transform (the CPU fallbacks) | 25–26 % |
| CPU time: game + everything else | 27–30 % |
| GPU wait | 0–1 % |
| guest clock | 9 % of real time |

Lighter scenes in my runs (boot, title): 3–11 FPS, transform 0–1 %,
submission 5–7 %, game 55–80 %.

### 2.2 PC build, same C code, level 1-1 (sampling profiler, `NSMBW_PROFILE`)

**[measured]**, share of all samples on all threads:

| Share | Function | Meaning |
|---|---|---|
| 28–30 % | `f_801B4EA0` `SelectThread` | guest idle loop spinning for the next interrupt |
| 7–8 % | `f_801A3880` (AX library, near `__AXOutInit`) | guest audio library |
| 11 % | `QueryPerformanceCounter` + `plat_time_us` | host time queries |
| 4–6 % each | `texgen_regular`, `mul34`, `read_comps`, `load_vertex`, `transform` | CPU vertex path |
| 1.6 % | `ppc_call_indirect` | binary search per indirect call |

### 2.3 Generated code statistics (`build/gen`, **[measured]**)

| Construct | Occurrences |
|---|---|
| `c->r[...]` references | 2,198,746 |
| `c->f[...]` / `c->ps1[...]` | 267,395 / 103,848 |
| compares writing a CR field (`ppc_cmp`/`ppc_cmpl`/`ppc_fcmp`/`set_cr0`) | 83,165 |
| CR bit reads | 93,423 |
| guest loads / stores (int) | 245,887 / 222,223 |
| float loads/stores (`ldf32`/`stf32`) | 124,190 |
| `ppc_psq_l` / `ppc_psq_st` (out-of-line) | 11,244 |
| `chk_*` checked accessors | 44,365 |
| `ppc_call_indirect` sites | 20,826 |
| `c->lr = ...` stores (one per call) | 145,374 |

---

## 3. Bottlenecks, ranked by expected impact

### P1. Draw-call explosion on 3DS (**measured**: ~12,200 draws/frame, submission 38–40 %)

- **Where:** `gx_draw_primitive` (`runtime/src/gx_vertex.c`), `gfx_draw_raw`
  and `gfx_draw_indexed` (`runtime/src/gfx_c3d.c`).
- **Why it costs:** every primitive repeats:
  - `setup_textures` (texture cache lookups);
  - `cached_program` (hash of ~90 words);
  - `apply_program`: 6 combiners marked dirty;
  - `apply_fragment_ops`, `set_scissor`;
  - uniform uploads;
  - a `C3D_DrawElements`, which emits a full GPU command sequence.

  At 12k draws the command buffer fills several times per frame, and
  `ensure_space` then flushes and waits on the GPU in the middle of the frame.
  The primitives are mostly tiny: tile quads, model strips.
- **Fix:** batch consecutive primitives while the state is unchanged.
  - `gx.c` already funnels every BP/CP/XF register write through
    `bp`/`cp_write`/`xf_write`; add a state generation counter bumped there
    (and on texture changes and XF matrix-memory writes).
  - In the backend, keep an open batch (vertex range, index range, state
    generation). Append when the generation matches; flush on mismatch, EFB
    copy, present, or buffer full.
  - The GPU transform path complicates this: matrix rows are uniforms. Either
    flush when a referenced matrix row changes, or (better) include the
    position-matrix row index per vertex, which the shader already supports
    (`inidx`). Then draws that only change `pnmtx` still batch.
  - The OpenGL backend (`gfx_gl.c`, draw merging) is the reference.
- **Impact [estimate]:** the PC backend reduces the same scenes to 100–225
  draws/frame **[measured on PC]**. A 20–50× reduction in 3DS draws should
  remove most of the 38–40 % submission share, and with it the mid-frame GPU
  waits. This is the largest single win available.
- **Risk:** low, provided the state key is complete. A missed state bit shows
  up as wrong textures or blending on part of the frame, so it is easy to see.
  Verify with the PC build: compare frame dumps with batching on and off.

### P2. CPU transform fallbacks (**measured**: 25 % in heavy scenes)

- **Where:** `gfx_draw_raw` returns 0 for `texmtx_direct` (4,255 draws/frame)
  and for lit channels (391/frame), so `transform()` / `light_channel()` /
  `texgen_regular()` in `gx_vertex.c` run on the CPU.
- **Fix:**
  - **Per-vertex texture matrices:** the matrix mirror `mtx[66]` in
    `vshader_tl.v.pica` already holds the texture matrix rows (GX keeps
    position and texture matrices in the same memory). Pass each unit's
    texture matrix row as a vertex attribute and address it with `a0.y` /
    a second `mova`, as is already done for positions. PICA has `a0.x`,
    `a0.y` and the loop register; three units need sequential `mova`s.
  - **Lighting:** GX vertex lighting (ambient + diffuse, distance/angle
    attenuation) fits a vertex shader: light parameters as uniforms (each GX
    light is about 4 vec4), loop over at most 8 lights with `loop`. NSMBW
    lights mostly through light textures, so 1–2 hardware lights per lit draw
    is the expected case **[estimate]**; check with a counter first.
- **Impact [estimate]:** removes most of the 25 %. Each fallback draw also
  costs a `transform()` per vertex (~62 ns/vertex on PC **[measured]**, about
  10–20× that on the ARM11 **[estimate]**).
- **Risk:** medium, because the shader has 96 float uniforms and the matrix
  mirror uses 66. Lighting uniforms must fit (8 lights × 4 = 32 is too many
  with everything else). Upload only the enabled lights, or a reduced form
  (colour, position/direction, 2 attenuation vectors), and fall back for
  more than ~4 lights.

### P3. Recompiled code keeps guest state in memory and defeats the optimizer (**measured** structure, impact **[estimate]**)

- **Where:** `recomp/lift.py` (every emitter uses `c->r[n]`, `c->f[n]`,
  `c->cr[n].x`); `ppc_context.h` (`host_ptr` returns `uint8_t *`; `RD`/`WR`
  use `memcpy`).
- **Why it costs on ARM11:**
  1. **Aliasing.** A store through `uint8_t *` (or `memcpy` to it) can alias
     `*c`, so GCC must write back every dirty `c->r[]` before each guest
     store and reload after it. There are ~468k guest loads/stores among 2.2M
     register references: in practice almost every register access is a real
     load/store to the context. The ARM11 has a 16 KiB L1 D-cache and an
     in-order pipeline with a load-use stall.
  2. **CR as 4 separate bytes.** Each of the 83k compares writes 4 bytes
     (`lt`, `gt`, `eq`, `so`), even when the next branch reads one of them.
     The compiler cannot remove dead flag stores because they are memory
     stores into `*c`.
  3. **Every call stores `c->lr`** (145k sites) and goes through `c`. The
     callee reloads every argument from memory.
- **Fix: register caching in the lifter.**
  - Hold the GPRs, FPRs and CR fields a function uses in C local variables
    (`uint32_t r3`, …; CR as one `uint32_t` or separate locals).
  - **Write back** to `c` before every call, indirect call, `rt_poll`,
    `setjmp` site, return, and any runtime helper that reads `c`
    (`ppc_psq_*`, `ppc_mfspr`/`mtspr`, `ppc_lswi`…).
  - **Reload after** each call. Volatile registers must be reloaded; the
    non-volatile ones too, because `_restgpr_*`/`_restfpr_*` helpers and the
    runtime's context switches (`OSLoadContext` via `longjmp`) can change
    them.
  - Locals whose address is never taken cannot alias memory, so GCC keeps
    them in ARM registers and removes dead CR stores on its own.
  - This is the approach of XenonRecomp's "non-volatile registers as locals"
    option and of N64Recomp, which uses locals throughout.
- **Impact [estimate]:**
  - **Leaf functions:** matrix math (`PSMTX*`), collision, the actor update
    code that is not call-heavy, 1.5–3× faster.
  - **Call-heavy code** (C++ virtual dispatch everywhere in NSMBW) gains less,
    because every call forces a flush and reload.
  - The game share is 27–80 % of the frame **[measured]**, so this is the
    main lever once P1/P2 are done.
- **Risk:** the highest of this list.
  - `OSSaveContext` call sites (`returns_twice`): the `setjmp` already lives
    in the caller's frame, so locals must be flushed before it and reloaded
    after.
  - Interrupt dispatch from `rt_poll` reads and writes the whole context.
  - Functions split across `goto`/tail calls.
  - **Mitigation:** an A/B check needs a deterministic mode, see §6.3.

### P4. Single-core execution (**measured**: `plat_cpu_count() == 1`, GX inline)

- **Where:** `plat_cpu_count` (`platform_3ds.c`); `gx_put` in `hw.c` falls
  back to `gx_feed` inline; all `threadCreate(..., -2, ...)` calls run on the
  default core.
- **What the New 3DS supports:**
  - in New 3DS mode (`CpuSpeed: 804MHz`, `SystemModeExt`, already in
    `config/nsmbw3ds.rsf`) applications can create threads on **core 2**,
    which is dedicated to the application;
  - **core 1** is shared with the system: usable up to the limit set with
    `APT_SetAppCpuTimeLimit` (max 80 %), which suits audio;
  - core 3 is reserved for the system.
- **Fix:** run the existing GX ring consumer (`gx_thread` in `hw.c`) on core 2
  (`threadCreate(gx_thread, NULL, stack, prio, 2, false)`), so FIFO parsing,
  vertex decode and citro3d submission overlap with game logic. Conditions:
  - all citro3d calls must stay on that thread: present, EFB copies and the
    texture uploads that `gx_get_texture` triggers;
  - `gx_texture.c` must stay safe (it already defers frees with `retire()`);
  - draw-done/token interrupts already go through `hw.c` state.
- **Impact [estimate]:** in heavy scenes rendering is ~65 % of the frame
  **[measured]** and the game ~30 %. Running them in parallel bounds the frame
  by the larger of the two, up to ~1.5× once P1/P2 shrink rendering. It
  matters more after P3, when the game and the renderer are closer in cost.
- **Risk:** medium (races). The PC build already runs this exact split (GX
  thread + render thread) **[measured: stable at 60 FPS]**, so most
  synchronization is proven; citro3d on a non-main thread is the new part.

### P5. Time queries and per-draw profiling (**measured** on PC: 11 % of samples)

- **Where:**
  - `PROF_BEGIN`/`PROF_END` (`runtime.h`) around every primitive's transform
    and submission (`gx_vertex.c`) and every texture upload (`gfx_c3d.c`);
  - `check_interrupts` and `hw_update` (`hle_os.c`, `hw.c`) call
    `plat_time_us()` / `rt_time_us()` on every poll.
- **Why it costs on 3DS:**
  - `plat_time_us` = `svcGetSystemTick()` (an SVC: a kernel entry, several
    hundred cycles **[estimate]**, very expensive under Azahar);
  - followed by a 64-bit division (`__aeabi_uldivmod`, a software routine
    on ARM11);
  - at 12k draws × 2–4 timestamps, that is tens of thousands of SVCs per
    frame.
- **Fix:**
  - replace the per-draw timing with counters and a few timestamps per frame
    (`[prof]` only needs per-frame totals);
  - convert ticks to µs with a multiply-shift instead of a division;
  - make `PROF_*` a build option;
  - in `check_interrupts`, read the clock only when a deadline could have
    passed (cache the next deadline in ticks).
- **Impact [estimate]:** small on hardware once P1 cuts the draw count. On
  Azahar it is visible: SVCs are slow there and Azahar is where this game is
  tested.
- **Risk:** none for game logic.

### P6. Indirect calls by binary search (**measured**: 1.6 % on PC, 20,826 sites)

- **Where:** `lookup_function` / `ppc_call_indirect` (`runtime/src/cpu.c`):
  a binary search over 39,007 entries (≈16 dependent loads, scattered over
  ~300 KiB) on every virtual call or function pointer, and on every call to a
  target that is not a known function start.
- **Fix:** a direct-mapped cache in front of the search (e.g. 4096 entries
  indexed by `(addr >> 2) & 4095`, 32 KiB). Or emit a perfect-hash or
  sorted-by-hotness table from the recompiler.
- **Impact [estimate]:** a few % of game time. NSMBW calls virtual
  `execute`/`draw` on every actor every frame.
- **Risk:** none.

### P7. Paired-single loads/stores out of line (**measured**: 11,244 sites; hot in nw4r math)

- **Where:** `ppc_psq_l` / `ppc_psq_st` (`runtime/src/cpu.c`). Each call
  reads `c->gqr[n]`, decodes the type/scale, calls `ps_load_one` twice and
  writes `c->f`/`c->ps1`. `PSMTXConcat` (`f_801C0540`) alone does 12 of them.
- **Fix:** in `lift.py`, emit an inline fast path for the common case,
  float type with scale 0 (`if (c->gqr[n] == 0) { f = ldf32(ea); ps1 = ldf32(ea+4); } else ppc_psq_l(...)`).
  Better still, HLE the hottest SDK math routines (`PSMTXConcat`,
  `PSMTXMultVec`, `PSVECNormalize`, …) as native C, as `hle_*` overrides
  already do for OS functions. They are pure functions of memory.
- **Impact [estimate]:** significant for the scene graph (`CalcWorld`,
  `CalcView` call `PSMTXConcat` per node); a few % overall.
- **Risk:** low; GQR values are architectural state and easy to check.

### P8. Checked memory accessors in whole functions (**measured**: 44,365 sites)

- **Where:** `Lifter.acc()` in `recomp/lift.py`. When a function computes any
  hardware address (`hw_func`), every access in it becomes `chk_*`, a compare
  and branch per access, including stack accesses (`r1`) and small-data
  accesses (`r2`/`r13`).
- **Fix:** keep plain accessors for `r1`, `r2` and `r13` bases: they can never
  point into `0xCC000000`.
- **Impact [estimate]:** small (1–2 % of game time).
- **Risk:** none.

### P9. Single-precision math done in double

- **Where:** paired-single and `fadds`-type ops are emitted as `double` math
  followed by a `(float)` round (example in `f_801C0540`).
- **Why it might matter on ARM11:** VFP11 double multiply/add have lower
  throughput than single, and double divide/sqrt take about twice as long
  **[estimate from the ARM11 VFP11 timings; not measured here]**.
- **Fix (careful):** for `ps_add/sub/mul/div` and `fadds/fsubs/fmuls/fdivs`
  whose inputs are known single-rounded (results of other single ops or of
  `lfs`/`psq_l`), compute in `float`. For these operations, rounding the
  exact result to double and then to single gives the same value as rounding
  straight to single, so the result is identical. `ps_madd`/`fmadds` are NOT
  equivalent (fused vs. unfused) and must stay in double.
- **Impact:** unknown. Measure first: run a microbenchmark of the generated
  `PSMTXConcat` on hardware in both forms.
- **Risk:** medium (float semantics). Do it last.

### P10. Memory and textures (the "crunch the textures" idea)

- **Measured:** texture work is 0–1 % of CPU time and GPU wait is 0–6 %, so
  texture size is not a frame-rate bottleneck today.
- **Where it does matter:** linear memory (`GPU_TEX_BUDGET` 14 MiB in
  `gfx_c3d.c`) and VRAM. All textures are uploaded as `GPU_RGBA8`
  (4 bytes/texel). Converting at upload to `RGB565` (opaque), `RGBA5551`
  (1-bit alpha) or `RGBA4` would halve memory and texture bandwidth, and PICA
  supports all three.
- **Recommendation:** do it after P1–P4, when the GPU may become the
  limiter; then measure with `C3D_GetDrawingTime`. The real memory
  constraint is the Old 3DS (not a target, because guest RAM alone is
  88 MiB).

### P11. Guest idle spin and thread switches

- **Measured on PC:** `SelectThread` spins for 30 % of samples.
- **On 3DS:** idle is 5–20 %, which costs nothing while everything is on one
  core. With P4 it would steal time only from core 0, which then has nothing
  else to do, so it is not urgent.
- **Thread switches:** guest thread switches go through host semaphores
  (`hle_os.c`, a baton). Count them per frame before changing anything; each
  is an SVC pair on 3DS.

---

## 4. Crash diagnosis

**Evidence available [measured]:**
- your last Azahar session ran 31 minutes and ended normally;
- there is no `FATAL` line and no `[stack]` peak warning in `log.txt`;
- Azahar's own log shows no exception.

So the crashes cannot be attributed from the current logs. The candidates
below are ranked by how likely they are given the code; each comes with a way
to confirm it.

1. **Host stack overflow in guest threads.**
   - `HOST_STACK` is 512 KiB on 3DS (`hle_os.c`) and the main thread has
     1 MiB (`__stacksize__`). Recompiled C frames are larger than PPC frames,
     and the call depth equals the guest's (nw4r scene-graph recursion, plus
     interrupt handlers nested on top through `rt_poll`).
   - `threadCreate` stacks have **no guard page**, so an overflow silently
     corrupts the heap and crashes later somewhere unrelated.
   - *Confirm:* put a canary word at the bottom of each host stack and check
     it in `check_interrupts`; log the deepest `note_stack_depth` per thread
     at exit.
2. **Command buffer and linear/VRAM exhaustion from 12k draws per frame.**
   - `ensure_space` flushes when the buffer is ¾ full, but a single EFB copy
     or present sequence emitted right at the limit can still overflow;
     citro3d then asserts (`svcBreak`).
   - EFB-copy render targets are created per destination address/size and
     only freed through the LRU (`gtex_alloc`), so VRAM fragments over long
     sessions.
   - *Confirm:* log `vramSpaceFree()` / `linearSpaceFree()` with `[prof]`;
     P1 removes most of the pressure anyway.
3. **Alignment faults.**
   - ARMv6 handles unaligned `LDR`/`STR`/`LDRH`, but **not** `LDRD`/`STRD`,
     `LDM`/`STM` or VFP loads (alignment fault → data abort).
   - `ld64`/`st64` (`RD`/`WR` via `memcpy`) and `stf32`/`ldf32` on guest
     addresses that are not naturally aligned are the risk. GCC may combine
     adjacent loads into `LDRD`.
   - *Confirm:* disassemble the hot users (`arm-none-eabi-objdump -d
     nsmbw3ds.elf | grep -c ldrd`) and check data-abort addresses in crash
     dumps.
4. **Unimplemented or unknown targets** (`ppc_unimplemented`,
   `ppc_call_indirect` to an unknown address, `ppc_fell_off`). These are
   deterministic and already reported with `rt_fatal` and the guest `lr`, so
   any such crash would appear in `log.txt` as `FATAL`.
5. **Races between host threads on core 0.** The timer thread
   (`timer_thread`, every 1 ms) and the service threads preempt the guest
   thread. Shared state includes `g_rt_pending` and the DSP/AI state in
   `hw.c`. This becomes more relevant with P4.

**Systematic strategy (instead of guessing):**
1. **Crash capture on every thread.** Install an exception handler (libctru
   `threadOnException`, one per created thread) that writes
   `sdmc:/3ds/nsmbw/crash_<n>.txt` with:
   - the fault type, address and the ARM registers;
   - the host PC and LR (resolve offline with
     `arm-none-eabi-addr2line -e nsmbw3ds.elf`);
   - the guest `c->lr`, `c->r[1]`, and the last 64 guest function entries.
2. **A cheap always-on guest trace.** A ring of the last 64 function entries
   (one store per call) is affordable. The trace build's 1024-entry
   `RT_TRACE` is the same idea and already exists.
3. **On hardware**, Luma3DS writes ARM11 exception dumps to `/luma/dumps/arm11`
   on its own. Pair them with the `.elf` of the same build.
4. **Classify crashes** by host PC + guest function, count frequency, and fix
   the top signature first.
5. **Under Azahar**, enable the GDB stub for host backtraces on the
   reproducible ones.

---

## 5. New 3DS specifics: supported vs. theoretical

| Item | Status |
|---|---|
| 804 MHz + 2 MiB L2 | **Supported**, already requested (`CpuSpeed: 804MHz`, `EnableL2Cache: true` in the rsf) and `osSetSpeedupEnable(true)` in `main`. Azahar ignores it (`ConfigureNew3DSCPU` unimplemented in its log). |
| Core 2 for application threads | **Supported** in New 3DS mode. Basis of P4. |
| Core 1 for application work | **Supported, limited** (`APT_SetAppCpuTimeLimit`, max 80 %, shared with system services). Good for audio mixing (`ax_hle.c`). |
| NEON / float SIMD | **Not available.** ARM11 has VFPv2 only; ARMv6 SIMD is integer 8/16-bit and useless for the float paths. |
| Thumb to shrink code | **Not useful.** ARMv6K has only Thumb-1 (no Thumb-2): code would be slower. |
| Instruction cache | **Real concern, unmeasured.** 16 KiB L1 I-cache vs ~15 MiB of generated code; the L2 helps. Grouping hot functions (link order from a profile) is theoretical until measured. |
| PICA vertex shader for T&L | **Supported, done** (`vshader_tl.v.pica`); P2 extends it. |
| PICA fragment lighting | Exists, but it is per-pixel lighting with LUTs, not GX vertex lighting. Not a match; use the vertex shader (P2). |
| GPU timing (`C3D_GetDrawingTime`, `C3D_GetProcessingTime`) | **Supported**, cheap; use it in the profiling plan. |

## 6. Profiling and benchmarking plan

### 6.1 Always-on, near-zero cost

Per 120 frames, logged as now:
- frame-time histogram (bucket the present-to-present interval, one
  timestamp per frame);
- draws, vertices and fallback reasons (the `[tl]` line, already there);
- GPU drawing/processing time (`C3D_GetDrawingTime`);
- `linearSpaceFree`, `vramSpaceFree`, texture cache bytes, command-buffer
  flushes per frame (`ensure_space` mid-frame flushes);
- guest thread switches per frame;
- CPU split by subsystem from **one timestamp per subsystem per frame**,
  not per draw (P5).

### 6.2 Sampling profiler for guest functions

On a thread on core 1:
- wake every 1 ms and read the last entry of the guest function-entry ring
  (§4.2); count hits in a hash table;
- dump the top 40 to the log every N seconds with symbols
  (`g_ppc_symbols`).

The trace build already does this (`take_sample` in `hle_os.c`); the cost is
the per-call store only.

### 6.3 Deterministic A/B benchmark (needed for P3 and P1)

The PC runs are not deterministic: the virtual guest clock adapts to idle
time (`rt_time_adapt`), so two runs reach scenes at different frames
**[measured: present counts differ run to run]**. Add a mode where:
- guest time advances by a fixed amount per guest VI frame;
- scripted input (`NSMBW_INPUT`) drives the run;
- RAM is hashed every 60 VI frames.

Two builds that must behave identically (register caching on/off, batching
on/off) can then be compared by hash, and the first divergent frame
localises a bug.

### 6.4 Fixed benchmark scenes

On hardware and in Azahar:
1. the title demo;
2. 1-1 start;
3. the intro cutscene;
4. a busy level section.

Record the median and 99th-percentile frame time per scene for every stage
below.

## 7. Implementation roadmap

Each stage is independent, testable alone, and benchmarked against the
previous one with §6.4.

| Stage | Change | Files | Pass criterion |
|---|---|---|---|
| S0 | Instrumentation: per-frame timing instead of per-draw (P5), GPU time, memory counters, crash handler + trace ring (§4) | `runtime.h`, `gfx_c3d.c`, `gx_vertex.c`, `hle_os.c`, `platform_3ds.c` | Same FPS or better; a crash writes a usable report |
| S1 | Draw batching (P1) | `gx.c` (state generation), `gfx_c3d.c` | Draws/frame down ≥10×; frame dumps identical on PC with batching on/off |
| S2 | Per-vertex texture matrices + vertex lighting in the shader (P2) | `vshader_tl.v.pica`, `gfx_c3d.c` | `[tl]` CPU fallbacks ≈ 0; T&L share < 2 % |
| S3 | Indirect-call cache (P6), inline `psq_l`/`psq_st` fast path and SDK math HLE (P7), plain accessors for `r1`/`r2`/`r13` (P8) | `cpu.c`, `recomp/lift.py`, HLE table | Bit-identical RAM hashes (§6.3); game share down |
| S4 | GX + citro3d on core 2 (P4) | `hw.c`, `platform_3ds.c`, `gfx_c3d.c` | No new crashes over a 30-minute run; FPS up in heavy scenes |
| S5 | Register caching in the lifter (P3), behind a recompiler flag, enabled per function set | `recomp/lift.py` | Identical RAM hashes over the deterministic run; game share ↓ |
| S6 | Optional: single-precision math (P9), 16-bit texture formats (P10) | `lift.py`, `gfx_c3d.c` | Microbenchmark gain on hardware; no visual change |

Ordering rationale:
- S1 and S2 attack the 64–66 % of the frame that rendering takes in heavy
  scenes **[measured]**, with low risk.
- S3 is cheap and safe.
- S4 only pays off fully once the game and the renderer are of similar
  cost.
- S5 is the biggest remaining CPU win but needs the S0/§6.3 tooling to be done
  safely.

**What to expect, honestly [estimate]:**
- S1 + S2 should take heavy scenes from fully render-bound to game-bound
  (several× FPS in those scenes).
- After that, the frame rate is set by the recompiled game code, and only S5
  (with S4's parallelism) moves it substantially.
- A steady 60 FPS on a New 3DS is not something this plan can promise.
  30 FPS in most scenes is a realistic target to aim and measure for.

---

## 8. Round of 2026-12-17: the CPU transform path (`cpu_tl`)

Aimed at the mode where `sdmc:/3ds/nsmbw/cpu_tl` exists and every draw takes
the CPU transform, so the GPU transform of §5 does not apply. **None of this has
been run on a console or in Azahar yet** — it is verified by a cross-compile for
ARMv6k, a property test, and a microbenchmark under qemu, which models no cache
and no SVC cost. Treat the frame-rate consequence as unknown until `log.txt`
says otherwise.

### 8.1 What changed

| Change | Where | Verified by |
|---|---|---|
| The transform computes only the texgens and the colour channel a draw is sampled with (`gfx_cpu_need`), expanding the set for texgens that read another output | `gfx_c3d.c`, `gx_vertex.c` | `tools/test_transform.c` |
| An unlit channel's colour is taken at the call site instead of through two calls per vertex | `gx_vertex.c` | same test, against the original `light_channel` |
| A channel's colour and alpha are lit in one pass over its lights when both are configured alike | `gx_vertex.c` | same test, 35,190 combined-pass colours bit-identical |
| A CPU batch is no longer compared against the XF memory generation; the state signature is split into registers and post matrices | `gfx_c3d.c` | reasoning only — see 8.3 |
| Generation counters bump only when a register value actually changes | `gx.c` | reasoning only |
| The guest context is a `restrict` pointer, so guest stores no longer force `c->r[]` to be reloaded | `ppc_context.h`, `recomp/lift.py` | ARM codegen; `setjmp` frames excluded |
| `plat_time_us` converts ticks with a multiply instead of `__aeabi_uldivmod` | `platform_3ds.c` | ARM codegen |
| Per-primitive profiling samples 1 primitive in 64, not 1 in 8 | `runtime.h` | — |
| `[prof]`/`[tl]`/`[mem]` report every 10 s as well as every 120 frames, plus a `[frame]` histogram | `hle_os.c`, `gfx_c3d.c` | — |
| Vertex loader narrowed to what the CPU transform reads: the texture coordinate slots and the normal nothing samples are left unwritten, and only `texmtx[0..ngen)` is copied. Only in `cpu_tl`, where `gfx_draw_raw` never takes a draw, so the GPU path is untouched. | 166 -> 131 ns per vertex at `ngen=1` on ARMv6k (qemu), about 7% of an unlit vertex | `tools/test_transform.c`: 2.36 M raw fields poisoned outside the read set without changing a single transform output, plus three deliberate breakages of the read set, each caught |

### 8.2 Per-vertex cost after the change

ARMv6k under qemu, three texgens set up, one channel sampled **[measured, but
not on hardware]**:

| Configuration | ns/vertex | vs unlit |
|---|---|---|
| unlit, no dual texgen | 333 | 1.00x |
| unlit, dual texgen | 508 | 1.53x |
| lit (1 light), no dual texgen | 739 | 2.22x |
| lit (1 light), dual texgen | 921 | 2.77x |
| unlit, 2 channels declared, 1 sampled | 329 | 0.99x |
| unlit, 8 texgens set up, 3 sampled | 344 | 1.03x |
| `load_vertex` alone (direct float attributes) | 127 | 0.38x |

What this says:

- **Lighting dominates.** One light more than doubles a vertex. It was 851 ns
  before the combined pass, so that change is worth 13% on lit vertices and
  more with several lights.
- **The needed-output mask only pays where there is something to skip.** Eight
  texgens set up now cost 1.03x three, where before the mask the same draw cost
  about 2x **[measured]**. On draws that set up three or fewer it saves nothing.
  How many NSMBW actually sets up is **still unmeasured**, and it decides
  whether this change is worth anything in practice. The `[tl]` line now counts
  it: "CPU transform: N primitives per frame, X texgens set up and Y computed
  each". If X is at most 3, the mask's texgen half buys nothing on this game and
  step 3 below matters more than it looks.
- **`load_vertex` is 38% of an unlit vertex**, mostly clearing attribute slots
  nothing reads. Narrowing it to the slots some texgen references is the
  obvious next step and was deliberately not taken yet (8.4).

The vertex loader itself now costs 131 ns instead of 166 at `ngen=1`. It is
still about a third of an unlit vertex: what remains is the stream reads
themselves, which cannot be skipped, because the pointer has to advance past
every attribute the stream carries whether or not anything samples it.

### 8.3 What is not verified

The two changes that could show up as wrong textures or blending rather than a
crash are reachable at run time, so one build can bisect them. Each is an empty
file next to `log.txt`:

| File | Effect |
|---|---|
| `no_need_mask` | the transform computes all eight texgens and both channels again |
| `no_sig_split` | a CPU batch is compared against the full signature and the XF memory generation again |
| `no_narrow_load` | the vertex loader fills in every texture coordinate slot, the whole normal and all eight matrix indices again |

`-DRT_NO_RESTRICT` likewise reverts the lifter change, though that one would
show as a crash or wrong behaviour, not wrong pixels.

The batch signature split rests on an argument rather than a test: a CPU
transform batch bakes its matrices into the vertices already written, and
nothing in its GPU setup — TEV program, fragment ops, scissor, textures — is
derived from XF memory. If that is wrong somewhere, `no_sig_split` says so
immediately.

### 8.4 Reading the log

One run in `cpu_tl` mode writes everything the next round needs. The lines to
look at, in the order they decide things:

- `[frame] ... worst N us` — the frame time histogram. 15 fps means every frame
  under 67 ms, so the bucket counts above 67000 are the answer to the actual
  question, not the average.
- `[prof]` — where the time goes: submission, transform, and the recompiled
  game. If the game's own slot dominates, no amount of renderer work gets to
  15 fps and the next round belongs in the recompiler (P3, P8).
- `[tl] batch state per frame: A matched by generation, B by comparing N
  words, C real state changes` — whether the generation counters and the
  signature split did anything. B is the cost they exist to remove: if B is
  still large next to A, the game is writing GX state between primitives that
  the split does not cover, and widening it is the cheapest win left.
- `[tl] per frame: D GPU draws for P primitives` — the batching rate. D close
  to P means batching is failing and each draw carries its own setup.
- `[tl] CPU transform: ... X texgens set up and Y computed each` — if X is at
  most 3, the need mask's texgen half buys nothing on this game.
- `[tl] V vertices per frame` — with the per-vertex costs in §8.2 this says how
  much of the frame the transform can possibly account for.

### 8.5 Round of 2026-12-18: the generated code

With no way to run the game, this round worked against two new tools in
`tools/lifter/` (see its README): `codegen_cost.py`, which lifts representative
PowerPC kernels and counts the ARMv6k instructions GCC emits, and
`difftest.py`, which checks that two versions of the recompiler produce
programs that behave identically on random inputs.

| Change | Measured | Verified by |
|---|---|---|
| P3.2: the condition register held in a local where that pays, flushed where the context becomes observable | compare-heavy leaf 85 -> 63 instructions, 13 -> 5 stores; no kernel regresses | 400 random programs x 5 starting states; six deliberate breakages each caught |
| The guest page table biased by its page number, so a guest access needs no mask: `g_membias[a >> 16] + a` | all six kernels smaller, 545 -> 504 instructions (-7.5%) across them | 20 M addresses over every mapped region agree with the old formula (`tools/lifter/biascheck.c`); 200 random programs |
| A D-form access keeps its base register and displacement apart, so the page lookup comes from the base alone and accesses off one base share it | 504 -> 452 instructions; cumulatively 567 -> 452 (-20%) over the six kernels, with the compare kernel -38% and the matrix kernel -28% | 400 random programs x 5 starting states against a harness that models real regions; `biascheck.c` checks every displacement stays inside an allocation; two deliberate breakages caught |

Three items of the list above turned out to need nothing:

- **P8** (plain accessors for `r1`/`r2`/`r13` bases) is implemented already, in
  `Lifter.acc()`.
- **P7** (paired-single loads and stores out of line) is implemented already:
  `Lifter._psq` emits the inline float fast path and falls back to
  `ppc_psq_l`/`ppc_psq_st` only for the quantized types. What P7 still suggests
  beyond that -- HLE for `PSMTXConcat` and friends -- is untouched.
- **P3.1** (the GPRs held in locals) is **measured not to pay**, which is worth
  recording because it is the riskiest change the list proposes. Rewriting the
  boundary-free kernels so every GPR they touch is a local, loaded at entry and
  written back at each return, moves the six kernels from 452 instructions to
  450: nothing. The aliasing that P3.1 was for is already gone, because the
  context pointer is `restrict`-qualified (round of 2026-12-17), so GCC keeps
  the guest registers in host registers by itself and explicit locals add
  only the entry loads. P3.2, the condition register, was a separate matter
  and did pay, because those writes are four bytes the compiler must keep
  because something outside the function might read them.

`-O3` produces byte-identical code to `-O2` on these kernels and `-Os` trades
12 fewer instructions for 7 more stores, so the `-O2` in the Makefile stays.

Also measured and dropped: interleaving `f[]` and `ps1[]` into one array of
pairs, so a float op writes 16 contiguous bytes instead of two places 256 bytes
apart. GCC emits the same instructions either way, and the two arrays together
are 16 cache lines, so there was no locality argument left to test.

Two leads this round measured but did **not** act on, both recorded here with
their ceiling so the next round can judge them:

- **The paired-single mirror.** Every scalar float op and every `lfs` writes
  both `c->f[n].d` and `c->ps1[n]`, 16 bytes where 8 would do. Dropping the
  mirror entirely takes the matrix kernel from 159 to 149 instructions and from
  23 stores to 13, so it is worth about 40% of that kernel's store traffic. It
  was not done because whether the Gekko duplicates a single-precision result
  into `ps1` or leaves it undefined decides whether this is sound, and that
  could not be checked here. `lfs` does duplicate, so a sound version needs to
  know which FPRs any paired-single instruction in the program reads.
This leaves one behavioural difference, and it is worth stating plainly. A
D-form access now takes its page from the base register, so for a base within
32 KiB of a region edge -- or in unmapped space next to one -- the displacement
can land in a different place than before. Guest code with valid pointers never
does this. What makes it safe rather than merely unlikely is that every region
and the scratch page now carry `MEM_SLACK` (36 KiB) at each end, so such an
address is still inside its own allocation and cannot reach the host heap.
`biascheck.c` checks that for every page and the widest displacements. Writing
it is what caught the one real bug in this round: adding the displacement to
the guest address in 32 bits makes a base near zero with a negative
displacement wrap to the top of the guest space and escape every allocation --
a null pointer read at a negative offset, which C++ downcasts do produce. The
displacement is applied to the host address instead, sign-extended to pointer
width.

### 8.6 Next, in order

1. **Measure.** `[prof]`, `[frame]` and `[tl]` in `cpu_tl` mode over the four
   scenes of §6.4, with Azahar at 300% CPU and New 3DS mode on. Everything
   below is guesswork until then, including whether the renderer or the
   recompiled game is the limit.
2. **Confirm correctness** with the two switches above before building on any
   of it.
3. **Fuse `transform` and `to_rt`**, which currently write and re-read a
   144-byte `GXVertex` per vertex.
4. **Lighting** is the largest remaining per-vertex cost and has no cheap fix
   left on the CPU; on the GPU transform path P2 moves it to the vertex shader,
   which `cpu_tl` by definition cannot use.

---

## 9. The GPU transform path is already complete

Written 2026-12-18, after a request to "add a working GPU transform path".
There is one, it is the default, and it already takes **every** draw in the
heaviest scene measured. This section exists so that finding is not re-derived.

### 9.1 What is actually there

| Piece | Where |
|---|---|
| PICA200 vertex shader, per-vertex matrix indexing via `mova a0.x, inidx.x` | `runtime/src/vshader_tl.v.pica` |
| Draw entry, batching, uniform setup, fallback accounting | `gfx_draw_raw` in `runtime/src/gfx_c3d.c` |
| XF matrix memory mirrored into the `mtx[69]` uniform bank | `rows_of` / `rows_upload` |

`cpu_tl` is a **debug switch that turns this off**. Its absence is the normal
configuration, so an ordinary build is already transforming on the GPU. The
log line `gfx: vertex transform on the GPU` confirms it at runtime.

### 9.2 It handles every draw, measured

Commit `1257919` ("per-vertex texture matrices and lit draws on the GPU
transform") closed the only two fallbacks §2.1 recorded, by giving each vertex
the matrix row of its texture matrix and leaving lit draws on the GPU with only
`gx_light_color` on the CPU. Its measured result on the heaviest title-demo
scene in Azahar **[measured]**:

| | Before | After |
|---|---|---|
| CPU-transform primitives per frame | 4,646 | **0** |
| FPS | 1.0 | 1.1 |

The only fallbacks still reachable in `gfx_draw_raw` are colour and emboss
texgens (`s_tl_count[2]`) and a forced fallback (`cpu_tl`, a draw with no
indices, or more than 65,535 vertices). Neither fired in that scene.

### 9.3 Why finishing it is not the win

Taking 4,646 CPU-transformed primitives per frame to zero — the entire
remaining gap in the path — moved 1.0 FPS to 1.1. That is the measured yield of
perfecting the GPU transform, and it is ~10 %.

The same commit recorded where the time then goes **[measured]**: reading GX
vertices ~25 %, writing GPU vertices plus batching ~26 %, the game ~40 %.

So an upper bound, taking the rendering half to **zero cost** **[estimate]**:

> 1.1 FPS ÷ (1 − 0.51) ≈ **2.2 FPS**

Against a 15 FPS target that needs ~13.6×, and infinitely fast rendering buys
2×. **The target is not reachable through renderer work.** The ~40 % spent in
recompiled guest code, with the guest clock at 9 % of real time (§2.1), is the
wall. That is what makes recompiler-level codegen (§8) the only line of attack
with the headroom, and it is why `cpu_tl` — which *disables* the path this
section is about — is a diagnostic mode, not a shipping configuration.

### 9.4 If someone still wants the last fallback closed

Read what these actually compute in `gx_texgen` (`runtime/src/gx_vertex.c`)
before assuming either is hard — neither is the textbook version:

- **Emboss** (type 1) does no bump mapping here. It copies the output of an
  earlier texgen (`o = out->tex[s]`, only when `s < i`). The shader already
  computes those coordinates, so this is a register copy, not new geometry
  input — no binormal or tangent needed.
- **Colour** (types 2 and 3) reads vertex colour channel `type - 2`. Channel 0
  is `inclr`, already a shader input. Channel 1 would need a second colour
  attribute, since the GPU path passes only one.

**Colour texgen is now implemented** (2026-12-18). It needs no shader change
and no new attribute: `gfx_draw_raw` gives the unit `mode 3`, the CPU writes
the channel colour as that unit's texgen source, and the shader passes it
through the identity matrix it already reserves at rows 66-68 — so the position
transform stays on the GPU. `no_gpu_color_texgen` sends it back to the CPU
without a rebuild.

Correctness is held by `gx_chan_color` in `gx_vertex.c` being exactly the
channel colour `transform()` writes; `tools/test_transform.c` checks that on
every iteration (400,000 comparisons bit-identical, and two deliberate
breakages were caught). The glue in `gfx_draw_raw` is not covered by a test.

**Emboss is still a fallback.** It copies an earlier texgen's *output*, which
the shader computes per unit, so routing it means either mapping the source
texgen to a PICA unit or recomputing it on the CPU — more machinery than
colour, for a case measured at zero. Check the `texgen types that forced the
CPU transform` line from a real run before building it: code that never
executes cannot be optimized.

---

## 10. The `ps1` mirror is required, not overhead

Written 2026-12-18. §8 left one lead open with a measured ceiling: every
single-precision float op and every `lfs` writes its result to both `f[n]` and
`ps1[n]`, and dropping the second store took `k_mtx` from 159 to 149
instructions and its stores from 23 to 13. It was left alone because whether
the Gekko duplicates a scalar single-precision result into `ps1` decides
whether that is sound.

**It does. The mirror must stay.** Taking it out would be a correctness bug,
not an optimization, so this lead is closed.

Dolphin's interpreter is the practical ground truth here, and it splits the two
cases explicitly — `Fill` writes both halves, `SetPS0` writes only `ps0`
(`Source/Core/Core/PowerPC/Interpreter/Interpreter_FloatingPoint.cpp`):

| Writes both halves (`Fill`) | Writes `ps0` only (`SetPS0`) |
|---|---|
| `fadds` `fsubs` `fmuls` `fdivs` | `fadd` `fsub` `fmul` `fdiv` |
| `fmadds` `fmsubs` `fnmadds` `fnmsubs` | `fmadd` `fmsub` `fnmadd` `fnmsub` |
| `fres` `frsp` | `frsqrte` `fsel` `fmr` `fabs` `fneg` `fnabs` |

Every single-precision operation fills both; every double-precision one does
not. A web search is not a reliable source for this — the results conflict,
and one widely-read forum thread contradicts itself within the same post.

`recomp/lift.py` already matches that table: `op59` lifts with `single=True`
and writes both, `op63` arithmetic writes `ps0` alone, `frsp` writes both, and
`fsel` is explicitly forced to the double-precision form (`if xo == 23: single
= False`) even though it is reached through the same helper. That last one is
the easy mistake, and it is already right.

Interleaving `f[]` and `ps1[]` into one array of pairs, so the two stores could
become one `strd`, was tried in §8 and produced byte-identical code. There is
no cheap win here.

---

## 11. What is actually reachable

Written 2026-12-18, to answer "15 FPS consistently" with the numbers that
exist rather than with optimism. All arithmetic below is **[estimate]** built
on the **[measured]** split in §9.3.

### 11.1 The heaviest scene

Starting point: 1.1 FPS, with time split rendering ~51 % (reading GX vertices
~25 %, writing GPU vertices and batching ~26 %), recompiled guest code ~40 %,
everything else ~9 %.

> **Correction (same day).** The table below treats these costs as additive on
> one timeline. They are not: on the New 3DS `gx_feed` — and with it the whole
> vertex path and draw submission — runs on the **GX thread on core 2**
> (`hw.c`, `plat_gx_thread_start`), in parallel with the guest game on core 0.
> The percentages are each thread's busy time over wall time, so they may
> overlap rather than sum, and which core is the critical path is **not known
> without a fresh measurement**. Read the rows as a rough bound, not a
> subtraction. What does not depend on the model: 1.1 → 15 FPS is 13.6×, and
> no single lever below is near that.

| Scenario | Remaining time | FPS |
|---|---|---|
| Today | 100 % | 1.1 |
| Rendering free | 49 % | 2.2 |
| Rendering free **and** guest code 2× faster | 29 % | 3.8 |
| Rendering free **and** guest code 4× faster | 19 % | 5.8 |
| 15 FPS | 7.4 % | 15 |

15 FPS needs 13.6×. Deleting the renderer entirely buys 2×. The guest code
would then have to run roughly **13× faster than it does now** — and it is
already ahead-of-time compiled C through `-O2`, not interpreted. The §8 round
cut generated instruction count 17.6 %, which is a real gain and nowhere near
the order of magnitude required.

**15 FPS is not reachable in the heavy scenes.** That is a property of the
workload and the 804 MHz ARM11, not a missing optimization.

### 11.2 The light scenes

§2.1 measured 3–11 FPS at boot and on the title screen, where transform is
0–1 % and submission 5–7 % — there the game itself is most of the frame. From
11 FPS, 15 needs only 1.36×, which is within reach of guest-code work. From 3
FPS it is not.

So the honest form of the target is: **15 FPS is achievable in light scenes and
not in heavy ones**, and "consistently" is the part that cannot be delivered.

### 11.3 What is left that is worth doing

Ranked by evidence, not by appeal:

1. **Measure.** Every number above descends from one Azahar session on
   2026-10-30. Two rounds of work have landed since and nothing has been run.
   `tools/azahar_cpu_tl.sh` plus `tools/summarize_log.py` make this one
   command and a paste.
2. **Guest code**, via generated instruction count (`tools/lifter/`). It is
   ~40 % of the frame and the only term with real headroom.
3. **Vertex I/O**, the ~51 %: reading GX vertices and writing GPU vertices are
   now the whole of the rendering cost, the transform having been moved to the
   PICA200 (§9).

### 11.4 Closed, with evidence — do not re-try

| Idea | Why it is closed |
|---|---|
| Drop the `ps1` mirror | Correctness bug, not overhead (§10) |
| Keep GPRs in locals | Measured 452 → 450 instructions (§8) |
| Interleave `f[]` with `ps1[]` | Byte-identical codegen (§8) |
| `-O3`, `-Os` | Identical, and `-Os` trades 12 instructions for 7 stores (§8) |
| `-fno-trapping-math`, `-fno-math-errno`, `-fno-signed-zeros`, `-fipa-pta` | All byte-identical to `-O2` |
| `-funroll-loops` | Worse: 465 → 555 instructions |
| Perfect the GPU transform | Measured 4,646 → 0 fallbacks bought 1.0 → 1.1 FPS (§9) |

---

## 12. Resolution and the New 3DS

Two things people reasonably expect to be free wins. Both are already taken.

### 12.1 Rendering is already below native, and the GPU is idle anyway

The Wii EFB is 640×528. This renders it at `RT_SCALE 0.75` into a 512×512 VRAM
texture — **480×396** — and scales that to the 400×240 top screen
(`gfx_c3d.c`, `EFB_W`/`EFB_H`/`RT_SIZE`/`RT_SCALE`).

Lowering it further would not help. Resolution is a **fill-rate** cost, and
§2.1 measured **GPU wait at 0–1 %**: the GPU is already idle waiting for the
CPU. This is a CPU-bound workload, so fewer pixels buys nothing.

The same fact points the other way: **there is free image quality here.** The
GPU has headroom, so `RT_SCALE` could go up at little or no FPS cost — though
past 0.8 the target no longer fits in 512×512 and `RT_SIZE` would have to
become 1024, which costs 4 MB of the 6 MB VRAM.

The one resolution-dependent CPU cost worth measuring is **EFB copies**, which
scale with pixels and involve a GPU/CPU sync.

### 12.2 The New 3DS is already fully exploited

It is New-3DS-only by necessity — `SystemModeExt: 178MB` in the RSF, it does
not fit on an Old 3DS — and the build already takes everything that buys:

| Feature | Where |
|---|---|
| 804 MHz clock | `CpuSpeed: 804MHz` in the RSF **and** `osSetSpeedupEnable(true)`, first line of `main` |
| L2 cache | `EnableL2Cache: true` in the RSF, and the same call |
| Extended memory | `SystemMode: 64MB`, `SystemModeExt: 178MB` |
| Second core | GX thread pinned to core 2; `plat_cpu_count()` returns 2 |

So the 804 MHz is not being left on the table, and the work is already spread
over two cores.

**The one lever not used is core 1.** On the New 3DS an app may take up to
~80 % of the system core via `APT_SetAppCpuTimeLimit`, which is never called —
only `APT_CheckNew3DS` is. That is a potential third core. Whether it is worth
the complexity depends on which core is actually the critical path, which
§11's correction says is unknown until someone runs the thing.

---

## 13. The per-primitive cost says something is wrong

Written 2026-12-18, after a request for 20-23 FPS. That is **further** from
reach than 15, not closer: from 1.1 FPS it is ~20x. But working the measured
numbers per primitive turns up something that does not look like slow code.

§2.1 measured ~12,200 primitives per frame at 1.1 FPS. So **[estimate]**:

| | |
|---|---|
| Frame time | 909 ms |
| Per primitive | 74.5 us = **~59,900 cycles** at 804 MHz |
| Rendering half only (51 %) | **~30,500 cycles** per primitive |
| Budget for 20 FPS at the same primitive count | 4.1 us = **~3,300 cycles** |

A primitive is a handful of vertices. Tens to low hundreds of cycles each is
the right order; 30,500 is three orders out. Either primitives are far larger
than assumed, or there is a **fixed per-primitive cost that is pathological** —
state setup repeated per draw, a cache missing every time, a sync per
primitive. A 10x hiding in a pathology is far more plausible than a 10x from
grinding instruction counts, so this is the thing to chase.

It cannot be chased from here. It needs a profile.

### 13.1 Why the existing profile cannot answer it

The guest game runs on core 0 and `gx_feed` — the whole vertex path and draw
submission — on core 2. The `[prof]` percentages are each thread's busy time
over wall time, so they overlap rather than sum, and **"game+rest" is computed
as a residual**: total minus the measured buckets. Any time the guest thread
spends *waiting on the GX thread* therefore lands in "game+rest" and reads as
the game being expensive.

That is why §2.1's "game 27-30 %" cannot distinguish a slow game from a game
blocked on rendering, and why the §11 table is only a rough bound.

### 13.2 What was added so it can

Two counters for the only two places the guest thread blocks on the GX thread:

| Counter | Where | Meaning |
|---|---|---|
| `PROF_RINGFULL` | the ring-full spin in `gx_publish`'s writer (`hw.c`) | the GX thread cannot keep up |
| `PROF_GXSYNC` | `gx_sync` | the game waited for a drain (`GXDrawDone`) |

Both are now subtracted from the residual and reported on their own line:

```
[prof] guest thread blocked on the GX thread: 31% ring full, 4% GXDrawDone
```

`tools/summarize_log.py` turns that into a verdict, since it decides which half
of the work is worth optimizing at all:

- **>= 25 % blocked** — the GX thread is the critical path. Rendering work
  pays; guest-code work buys nothing.
- **<= 5 % blocked** — the guest thread is the critical path. Guest-code work
  pays; rendering work buys nothing.
- **in between** — both halves pay something.

The existing `[gx] ... ms per VI frame on the GX thread` line gives core 2's
absolute busy time alongside it.

**Until that line exists, half of any optimization effort is likely to be
spent on the core that is not the bottleneck.** That is the single highest
-value thing left, and it costs one run.

---

## 14. The function-entry trace costs 11 % of the generated code

Written 2026-12-18. `RT_TRACE(a)` writes the guest address into a ring buffer on
entry to **every** guest function, and there are 39,007 of them. It exists so a
crash report can list the last functions entered, which is worth real money on a
build this young — but it was not possible to turn off, and the default build
was paying for more of it than it got back.

### 14.1 What it cost

Measured with `tools/lifter/codegen_cost.py` on devkitARM 16.1.0, over the six
kernels, on the 3DS code path **[measured]**:

| | Instructions | Loads | Stores |
|---|---|---|---|
| With the trace (what the build got) | 523 | 128 | 96 |
| Without it (`-DRT_NO_TRACE`) | **465** | **104** | **84** |
| Change | **−11.1 %** | **−18.8 %** | **−12.5 %** |

For scale: the whole §8 round — CR fields in locals, the biased page table, the
D-form split — was 564 → 465, and it was measured *without* the trace. The two
compose; this is the larger single item.

The cost is per function *entry*, so it scales with call frequency rather than
code size. Call-heavy C++ game code pays most.

**That −11.1 % is an upper bound, and real code should see roughly half.** The
trace adds a flat ~10 ARM instructions per function entry, so the percentage
depends entirely on average function size — and the kernels are small. They
average 40 generated C lines per function; the real output averages
**89** (3.48 M lines over 39,007 functions), about 2.2× larger:

| Function averaging | Trace overhead |
|---|---|
| 77 instructions (the kernels) | 13 % |
| 150 instructions | 6.7 % |
| 300 instructions | 3.3 % |

So expect something nearer **5–7 %** across the real build, not 11 %. Still the
largest single item found, and still free, but it is not an order of magnitude
and it is not 11 %.

### 14.2 The part that was a bug

The header read:

```c
#if defined(RT_TRACE_ENABLED) || defined(__3DS__)
```

so `__3DS__` forced the ring on and `-DRT_TRACE_ENABLED` was redundant there.
The Makefile adds that flag only under `TRACE=1`, so a **default 3DS build wrote
the ring on every function entry while the richer dump sites — the ones guarded
by `RT_TRACE_ENABLED` rather than `RT_TRACE_RING` — were compiled out.** It paid
the full price for part of the benefit, and nothing could switch it off.

### 14.3 What changed

The condition is now:

```c
#if defined(RT_TRACE_ENABLED) || (defined(__3DS__) && !defined(RT_NO_TRACE))
```

and `make TRACE=0` defines `RT_NO_TRACE`. **The default is unchanged** — the
trace stays on, because a crash report without a guest backtrace is hard to act
on and nothing here has been run yet. `TRACE=0` is for measuring, and for once
the build is stable. `tools/azahar_cpu_tl.sh` passes `TRACE` through.

All three configurations (default, `TRACE=1`, `TRACE=0`) compile clean under
`-Wall -Wextra`; the dump sites compile out with the ring.

---

## 15. Two more closed ideas

- **Branch hint on `rt_poll`.** `if (g_rt_pending)` runs at every loop
  back-edge, so `__builtin_expect(g_rt_pending != 0, 0)` looked free. Measured:
  465/104/84 instructions/loads/stores, **byte-identical** to the baseline. GCC
  already lays it out that way.
- **`-Os` for I-cache pressure.** With 39,007 functions against a 16 KiB
  I-cache, smaller code might beat fewer instructions even at equal
  instruction count. Measured `.text` over the kernels: `-O2` 1,860 bytes,
  `-Os` 1,800, `-O1` 1,820 — **3.2 %**, against §8's finding that `-Os` adds 7
  stores. Not worth it on this evidence. A real test would need the whole
  3.48 M-line output, where the effect could differ; code *layout* (ordering
  hot functions together) is the lever that would actually matter there, and
  it needs profile data.

## 16. The audio/video ratio, and what measuring it closed off

### 16.1 A benchmark worth trusting

The old number was "frames reached in 200 s", and it could not settle a 9 %
difference. Two faults. `[stats] frame N` counted VI retraces, and the VI is
paced from the wall clock, so that line was the elapsed time under another
name. And comparing frames drawn in a fixed wall time compares the scene mix
as much as the speed, because a faster build is somewhere else in the game
when the clock runs out.

The line is now keyed on `g_progress`, which counts logical frames whether
drawn or skipped, and prints elapsed seconds beside it. The auto-advance
`intro_fixed` synthesises is a function of the poll count, so the game is in
the same place at the same logical frame whatever the speed: **"seconds to
frame N" is the same work in both builds.** Run-to-run spread on the early
markers is about 1 % (frame 300 at 16.6/16.7/16.7 s across three builds) and
widens to 10-13 % later, where SD loading dominates. Anything under ~10 % in
the late markers is not measurable here.

### 16.2 The win: audio was running nine times too often

With `savegpr` out of the trace ring (§16.3), the guest sampler's hot names
were suddenly all AX and nw4r::snd. The game's own sound library is
recompiled PowerPC woken by the AI completion interrupt, so it lands in
"game+rest" and *not* in the audio slice of the `[prof]` line -- which is why
muting the DSP chain earlier had looked like it dealt with audio.

The AI interrupt is paced from the guest clock, while the renderer manages a
few frames a second. On the console the interrupt lands every 3 ms against a
16.7 ms frame: five or six audio frames per video frame. Here the ratio had
run to about **fifty**, none of it audible with the output off.

Priced by stretching the period eightfold, then fixed properly by capping the
ratio -- derived from the period the game asked for, not a constant, and
lifted after a second with nothing drawn so loading screens still get sound
progress:

| build | logical frames in ~200 s |
| --- | --- |
| uncapped | about 600 |
| cap 12 | 1200 at 163 s |
| cap 6 (console ratio) | 1500 at 188 s |
| cap 2 | 1500 at 153 s |

Audio fell from 7-8 % of the frame to 1-2 %, and the adaptive guest clock in
`hle_os.c` climbed 80 -> 92 -> 100 % instead of sagging to 51-67 %, so the
game now runs at its proper speed as well as drawing more often. Same scene,
same assets (heap within 12 KiB, identical texture totals), no errors, and
the player-count transition that audio changes have broken before is intact.

**Roughly 2.4x.** Capping the ratio is better than stretching the period
because the ratio is what the game sequences on: a sound lasts the number of
video frames it was written to last, whatever the frame rate.

### 16.3 Where the time goes now

Measured with the existing probe flags, as seconds to logical frame 1200
against a 163.5 s baseline:

| removed | time | share |
| --- | --- | --- |
| matrix row scan (`gx_skip_rows`) | 156.5 s | 4 % |
| GPU vertex building (`gx_skip_write`) | 150.3 s | 8 % |
| all draw submission (`gx_no_submit`) | ~134 s | ~18 % |
| the entire renderer (`gx_skip_all`) | ~103 s | **~37 %** |

So **deleting the whole renderer buys only 1.6x; about 63 % is the recompiled
game logic itself.** Supporting figures: the GPU does 0.8 ms of drawing per
frame (~99.5 % idle), the GX thread is busy 11 ms per VI frame, and 530
display-list calls carrying 503 KiB of commands become 87 draws.

### 16.4 Three ideas closed by measurement

- **Flattening the register save/restore chains.** `_savegpr_N`/`_restgpr_N`
  fall through one into the next and have 5504 call sites between them; they
  are now HLE'd as plain loops, and direct calls go straight to the override
  rather than through the generated wrapper (which had *added* a call layer).
  Measured: frame 900 at 110.4 s against 111.3 s -- inside the spread. Kept,
  because it is strictly fewer calls and fewer page lookups, but Azahar
  cannot price what it targets: its dynarec makes a call far cheaper than an
  ARM11 does, and it does not model the 16 KiB I-cache at all. Needs a
  hardware A/B to settle. It did buy one thing outright: HLE'd functions no
  longer emit `RT_TRACE`, and `savegpr` had been over half the sampler's
  output.
- **Slowing the VI retrace.** Same shape of argument as the audio fix: nine or
  ten retraces land inside every frame the game manages, each an interrupt
  dispatch, a handler and a reschedule. **Wrong.** `vi_div` 2 gave 175.8 s and
  4 gave ~183 s against 163.5 s. The game is partly VI-gated after all, and
  the pacing it loses costs more than the interrupt overhead it saves.
  Reverted.
- **Caching converted display lists.** `gx_dl_hash` says **50 % of command
  bytes are byte-identical to the previous frame**, which sounds promising
  until it is put against §16.3: parse and vertex load together are 19 % of
  the frame, so a *perfect* cache caps at about 9.5 %, before its own hashing
  cost and before the state-dependence that stops many unchanged lists being
  reusable. Under the 10 % noise floor, for a large and risky change to the
  renderer. Not built.

The same arithmetic rules out the micro-optimisations below it: `OSSetCurrentContext`
is 6.3 % of samples and not HLE'd, and `tl_write_verts` has an 8 % ceiling --
halving either is unverifiable here. Further work on this build wants either
hardware measurement or better output from the recompiler, not more tuning.

## 17. The ceiling, measured

Asked for 25-30 fps. This section is why that is not reachable by tuning,
with the numbers rather than an opinion.

### 17.1 What is actually on screen

`[prof] N fps` counts *logical* frames, drawn or not, and the adaptive
policy draws about a third of them. The rate a player sees is the product:

| mode | logical fps | drawn | visible fps | input lag |
| --- | --- | --- | --- | --- |
| adaptive (default) | 5.3 | 34 % | **1.8** | 189 ms |
| `frameskip` 2 | 4.2 | 50 % | **2.1** | 238 ms |
| `frameskip` 1 (draw every frame) | 2.8 | 100 % | **2.8** | 357 ms |

Skipping is a real trade, not a free win: it buys logical rate, which is
responsiveness, and spends visible smoothness. Drawing every frame is 56 %
more visible frames and twice the input lag. Neither is playable, and which
looks better is a judgement, so the default is unchanged and `frameskip`
selects it.

Against a 25 fps target that is **9-14x**, after this session's 2.4x.

### 17.2 Why tuning cannot close it

From §16.3, deleting the entire renderer buys 1.6x, so roughly 63 % is the
recompiled game logic. Closing 10x would need the renderer gone *and* the
game logic about 5x faster. The supporting figures all agree:

- guest thread busy 47 % of real time, GX thread 66 %, so about 113 % of one
  core spread over two -- neither saturated
- per logical frame: 89 ms of guest work and 125 ms of GX work, which sum to
  the 190 ms frame. The two are **serialised**, and perfect overlap would
  give max(89, 125) rather than the sum: about 1.5x, not 10x
- the GPU does 0.8 ms per frame and is ~99.5 % idle, so nothing is waiting on
  the hardware

### 17.3 SelectThread, and the one hypothesis Azahar cannot test

With audio no longer masking it, the sampler put 45.8 % on
`OSGetCurrentContext` -- three instructions with a single static call site,
so that is the sampler's bias showing its caller's body. The caller is
`SelectThread` (801B4EA0), the guest scheduler.

That reframes the 53 % "idle": the guest OS has no runnable thread, but it
does not stop. It spins in `SelectThread` waiting for an interrupt, and the
spin is recompiled PowerPC walking the thread queues.

On the application core that spin costs nothing by itself, because the
renderer is on core 2 -- but **the two cores share L2 on a New 3DS**, so the
spin plausibly takes bandwidth the GX thread wants. `idle_sleep` yields
instead of spinning. Measured in Azahar it is *worse* (50 us gave 169.4 s
against 162.8 s, 300 us worse still), which is the expected result there:
Azahar models no L2, so the only effect it can show is the interrupt delay
the sleep adds. The flag is left in, defaulting to 0, as a hardware
experiment -- it is the one idea here whose mechanism this emulator cannot
reproduce either way.

### 17.4 What would actually move it

Not tuning. Either much better recompiler output -- the 63 % is 100 MB of
generated C with no profile-guided layout, and §15 already notes layout as
the lever that needs profile data -- or a reduction in what the game
simulates, which stops it being a faithful port. Both are projects, not
passes.

One unknown is worth settling before either: **every number in this report
is Azahar's.** Its dynarec is not a New 3DS, and for a CPU-bound workload it
may well be the faster of the two. The hardware rate is not known, and it is
cheap to find out.

## 18. Fixing the profiler, and the ceiling that fell out of it

Sections 16 and 17 were built on two broken instruments, and both answers in
section 17 were wrong because of it.

**The sampler counted the idle spin as work.** `take_sample` credited the
newest trace-ring entry whether or not a guest thread was runnable. Over half
the wall clock had none, so the histogram was mostly the scheduler, and every
real hotspot sat under it. Skipping samples taken with `OSCurrentThread == 0`,
and adding a second histogram over the newest twelve distinct entries, changed
the answer completely.

**The flag directory was never fully cleared.** `run_exp.sh` cleared a
hand-kept list that had not been updated, and `aud_per_frame` and `idle_sleep`
were found left over from an earlier session. Any run before this one may have
been contaminated; the "G_real, default flags" run of section 17 certainly
cannot be trusted. The runner now clears everything that is not game data.

With both fixed, the picture was not the one in section 17.

### GXDrawDone serialises the whole pipeline

The finish interrupt is raised by `hw_bp_event`, which the command processor
calls -- and the command processor runs on the GX thread. So the guest could
not be told the frame was done until the GX thread had drained all of it. The
guest slept meanwhile, and because a sleeping thread leaves no runnable thread,
that time was counted as idle rather than as a GX wait. `PROF_GXSYNC` read 0%
throughout and was technically right, which is what made it so misleading.

Raising the interrupt where the guest *emits* PE_DONE instead lets the two
overlap. Idle went from 59% to 9%.

This is a real correctness gamble, not a free win: the GX thread reads display
lists and indexed vertex arrays straight out of guest RAM, and GXDrawDone is
exactly the game's signal that it may reuse them. It is on by default because
the map, its HUD and the menus are identical to the serialised build, but that
is evidence rather than proof -- the harness cannot get past the world map, so
it has never been seen inside a level. `no_early_done` turns it off.

### Where the time actually went

Steady state on the world map, from the `[prof]` line (the `[stats]` line is a
cumulative average from boot and flatters the result by about 1.7x, because the
early menus are cheap -- a trap worth avoiding):

| build | logical fps | drawn | visible fps | idle |
|---|---|---|---|---|
| clean baseline | 6.2 | 34% | 2.1 | 59% |
| one audio frame per video frame | 6.7 | 34% | 2.3 | 66% |
| + overlap guest and renderer | 8.6 | 34% | 2.9 | 9% |
| + bulk write-gather pipe | 8.6 | 34% | 2.9 | 8% |
| drawing every frame | 3.5 | 100% | **3.5** | 5% |
| **renderer removed entirely** | **13.9** | -- | -- | 12% |

The last row is the number that matters. Even with a completely free renderer
the guest alone caps at 13.9 fps. 25-30 fps is not reachable by making the
renderer faster, because the renderer is not what is in the way.

### Two approaches closed by measurement

**The idle GPU cannot be used.** It draws for 0.7 ms a frame and is 99.5%
idle, and a PICA200 would transform these vertex counts without noticing. But
GX gives every attribute its own index and the PICA has one index per vertex,
so the arrays can only be handed over when position, normal and texcoord agree.
Measured in the heaviest scene: **7%**. The other 93% must be de-indexed on the
CPU, which is exactly what is already done.

**The per-vertex passes are not the cost.** With the renderer on the critical
path, removing `tl_write_verts` entirely buys 7.8% and removing `rows_of` buys
5.5%. Removing the whole renderer buys 26%. There is no single large item in
it; the cost is spread across parse, decode, write and submit.

### What is left, and how big it is

The guest profile, with idle excluded, is about half GX SDK command emission:
`GXLoadTexMtxImm` 10.7%, `GXLoadTexObjPreLoaded` 6.7%, `__GXSetMatrixIndex`
4.8%, `__GXCalculateVLim` 4.6%, `GXInvalidateTexAll` 4.3%, `GXLoadPosMtxImm`
3.9%, then a long tail of `GXSet*`. These are SDK functions whose whole job is
to push bytes into the write-gather pipe. Making that path bulk was worth 1.12x;
HLE'ing the functions themselves is worth perhaps another 1.2x and is the
largest single item left on the guest side.

The other imbalance is that the work is all on one core. In the heaviest scene
the GX thread is 98% busy while the guest is blocked 74% on a full ring: core 2
is pinned and core 0 is three-quarters idle. The per-vertex loops are pure and
fixed-stride, so they can be split across both; that is worth perhaps 1.4x in
GX-bound scenes. Neither of these, nor both together, closes a 7x gap.

### The honest bound

A drawn frame on the world map costs about 290 ms. 30 fps needs 33 ms. The
guest half of that does not go away: with the renderer deleted outright the
game still manages only 13.9 fps, and roughly half of what remains is nw4r
scene-graph and animation work that belongs to the game itself. The realistic
ceiling for this approach is in the low teens of logical frames per second, and
visible frames are fewer still.

One caveat on all of it: every number here is Azahar's, and every scene here is
the world map. `autoplay` presses buttons blind and never got past it, so
nothing in this section was measured inside a level.

## 19. Where core 2's 119 ms actually goes, and why 25-30 is not in Azahar

Section 18 fixed the profiler. This section is the first decomposition taken
with instruments that are all in the same clock, and it closes the question the
previous three attempts left open.

### The scene

World map, `intro_fixed`, steady state: 8.4 logical fps, 33% of frames drawn,
3,692 primitives and 25,788 vertices a frame, 530 display-list calls carrying
503 KiB of commands. Core 2 is busy 100% of wall clock at 119 ms per logical
frame; core 0 spends 51% in game code and is blocked 40% on a full ring. Core 2
is therefore the only core whose work sets the frame rate -- making the guest
faster while this holds changes nothing but the size of its wait.

### The decomposition

Six runs, 150 s each, one piece of the renderer removed in each:

| removed | logical fps | core 2 ms/frame | saved |
|---|---|---|---|
| nothing | 8.4 | 119.3 | -- |
| `rows_of` + conflict + upload | 9.7 | 104.1 | 15.2 |
| texgen source block | 9.8 | 100.4 | 18.9 |
| all of `tl_write_verts` | 10.2 | 93.1 | 26.2 |
| all of `gfx_draw_raw` | 12.0 | 84.6 | 34.7 |
| the whole renderer | 13.9 | 32.1 | 87.2 |

So core 2's 119 ms is about **52 ms loading vertices, 35 ms submitting, and
32 ms parsing commands**. Nothing in it exceeds 16%.

### Three independent proofs that the target is out of reach here

1. **Delete the renderer outright and the guest alone reaches 13.9 fps.** 25 fps
   needs twice as much again from code that is not the renderer.
2. **Total CPU work is about 190 ms a frame across the two cores** (119 on core
   2, ~70 of real work on core 0). 25 fps is a 40 ms budget. That is 4.7x, and a
   perfect two-core rebalance of the work that exists buys 1.25x.
3. **The cost is diffuse.** Two targeted per-vertex optimizations -- hoisting the
   constant matrix row bytes out of `tl_write_verts`, and gating the
   `g_last_index` diagnostic store that ran about 90,000 times a frame on the
   hottest line in the renderer -- are strictly less work per vertex and
   measured 8.4 -> 8.5 fps, 119.3 -> 121.7 ms. Nothing. Both were kept: they
   cost nothing either.

Two things that sound like levers and are not. **The GPU cannot take the
transform, because it already has it**: `[tl]` reports 3,692 of 3,692 primitives
on the GPU transform path, zero on the CPU path, and the PICA draws in 0.2-0.7
ms a frame while sitting 99.5% idle. And **HLE'ing the GX SDK does not help
yet**: it is 51% of the guest's running time (`GXLoadTexMtxImm` 18.1% by itself,
then `GXInvalidateTexAll` 7.5%, `__GXSetMatrixIndex` 6.4%,
`GXLoadTexObjPreLoaded` 4.5%, `GXLoadPosMtxImm` 3.6%, and a long `GXSet*`
tail), and `GXLoadTexMtxImm` in particular is an ideal HLE -- its payload is
big-endian in guest RAM and big-endian in the FIFO, so it is a 48-byte copy
instead of thirteen stores through the MMIO dispatch. But it emits the same
FIFO bytes, so core 2 parses the same stream, and core 2 is the wall. It raises
the ceiling of 13.9 fps; it does not raise 8.4.

### What is left, and the one thing not yet tried

Within this design the honest remaining headroom is a two-core split of the
vertex work (1.25x, from proof 2) and the GX SDK HLE (worth nothing until the
first lands). Neither, nor both, is 3x.

The one number that has never been checked is the one that matters most. Core
2 spends 119 ms a frame on 25,788 vertices and 503 KiB of command bytes: at 804
MHz that is roughly 3,700 cycles per vertex, for reading about fifteen
components, byte-swapping them, converting to float and storing 56 bytes.
Native ARM11 code should want a few hundred. **The whole 4.7x deficit is the
size of a plausible dynarec penalty**, and every figure in sections 16 to 19 is
Azahar's. This is the cheapest experiment available and it has not been run:
install `nsmbw3ds_full.cia` on the console and read `[prof]` off
`sdmc:/3ds/nsmbw/log.txt`.

Still true, and still the biggest gap in the evidence: every scene measured
here is the world map. `autoplay` was given 360 s in this session and never
left it -- the primitive count sat at 3,966 throughout -- so nothing in this
report has been measured inside a level, which is the scene the frame-rate
target is actually about.

## 20. Drawing the world map flat, and the price of every sixteenth

Section 19 priced the renderer by switching its stages off. This section
prices the *scene* instead, by drawing less of it, which is the only lever
that reaches the guest as well as core 2.

`exp_drop` in `gx_vertex.c` already thins only perspective draws -- the HUD,
the score and the world name are orthographic quads and dropping one in N of
those deletes whole letters ("World" came back as "W r d"). So pinning the
kept fraction to zero leaves exactly the two-dimensional part of the frame,
which is what "make the map 2D" asks for. Two knobs were added for this:
`gx_keep` (sixteenths, overriding the controller) and `map_2d` (the zero
case, which `rt_debug_num` cannot express because it folds 0 into the
default).

World map, `intro_fixed`, 150 s each, steady state:

| 3D geometry | primitives | vertices | core 2 ms | logical fps | frames drawn | visible fps | guest game code |
|---|---|---|---|---|---|---|---|
| 16/16 (all)   | 3,734 | 26,084 | 119 | 8.4  | 34%  | 2.9  | 51% |
| 12/16         | 2,749 | 19,328 |  98 | 10.1 | 34%  | 3.4  | 62% |
| 8/16          | 1,986 | 14,171 |  84 | 12.0 | 35%  | 4.2  | 73% |
| 4/16          | 1,690 | 12,180 |  84 | 12.0 | 59%  | 7.1  | 73% |
| 0/16 (map_2d) |   150 |    600 |  48 | 13.9 | 100% | 13.9 | 85% |

Four things the table settles.

**The guest is the wall, and it is at 14 fps.** Deleting every 3D primitive
in the scene -- 26,084 vertices down to 600, core 2 from 119 ms to 48 and
from 100% busy to 21% -- buys 8.4 to 13.9 logical fps and no more. This
reproduces section 19's `gx_skip_all` figure of 13.9 by a completely
different route, and the guest line says why: game code rises from 51% to
85% of core 0 while time blocked on the GX thread falls from 40% to 0.
Beyond 4/16 there is nothing left on core 2 to win.

**`[dl]` does not move.** 530 display list calls and 503 KiB of commands a
frame at 0/16, the same as at 16/16. The guest emits the whole scene
whichever way this knob is set; only the consumer stops working. Any scheme
that drops geometry in the renderer is bounded by that, and the bound is the
13.9 above.

**The visible rate is not the logical rate, and it moves further.** Under the
default pacing the map draws one frame in three, so 8.4 logical fps is 2.9
fps on the screen. Lighter frames are skipped less often as well as arriving
sooner, so the two effects compound: 4/16 is only 1.4x the logical rate but
2.4x the visible one, and 0/16 is 1.7x logical against 4.8x visible. This is
the column a player would notice, and it is the one the controller does not
optimise for.

**Flat is not a map.** 150 primitives and 600 vertices remain, and they are
the HUD, the score and the world name. The terrain, the paths, the castle,
the player and the enemies are all perspective geometry and all of it goes.
The switch is a measurement and a floor, not a presentable setting.

What the floor does buy is headroom for a *drawn* 2D map: at 0/16 core 2 is
79% idle and the GPU spends 0.4 ms a frame. A backdrop captured from one
full-detail frame and blitted on the flat ones would cost almost nothing of
that, and the camera on the map is static except when the player moves
between nodes. That path is untried.

## 21. Cutting the guest: 20,400 stores a frame, and two controllers at odds

Section 20 ended with the renderer at its floor and the guest holding the
map to 13.9 fps. This section is what came off the guest.

### The write-gather pipe

`[stats]` now counts the stores as well as the bytes: **43.9 million stores
in 2,100 frames, about 20,400 a frame** for 58 KiB. Every one of them was a
four-byte burst that descended four calls -- `mmio_st32`, `gx_fifo_write32`,
`fifo_put`, `stage_add` -- building a byte buffer on the way, then paid for a
bounds test, a `host_ptr` lookup and a four-byte copy into guest memory, a
per-byte draw-done scan, and a ring append with its own full test and wrap
mask.

Four changes, each measured on the flat map:

| | logical fps | guest game code |
|---|---|---|
| per store, as before (`gx_block:1`) | 12.0 | 86% |
| 256-byte blocks to the sniffer and ring | 14.9 | 79% |
| + the copy into guest memory batched too | 15.0 | 74% |
| + the fast path inlined into its callers | 15.0 | 68% |

The frame rate saturates because of the rung structure below, but game code
fell from 86% of core 0 to 68%, and at full detail from 51% to 38% -- about
15 ms a frame. 1024-byte blocks measured the same as 256.

The sniffer was rewritten as part of this. It shifted a 64-bit value and made
two masked compares for every byte the guest pushed -- 58 KiB a frame, and a
64-bit shift is several instructions on the 32-bit ARM11. A five-byte state
machine costs one compare against 0x61 for the common byte, and is stricter
in one way that matters: the old window anchored on any 0x61 four bytes back,
so the value bytes of one BP write could be read as the opcode of another.

Two things that did **not** work, recorded so they are not tried again.
Switching the path off to price it hung twice: dropping the bytes parked
every thread of the game in `SelectThread`, because the guest blocks in
`OSReceiveMessage` on GX draw-done and the sniffer is what raises it; keeping
the sniffer but cutting the feed to core 2 hung too, logging "0 frames in 2.0
s", because `gfx_present` is called from `gfx_efb_copy` inside the command
stream -- the ring is the frame clock. Timing it from the inside failed as
well: sampling one call in 256 and scaling reported the path as 93% of core 0
where game code was 87%, with one window at 481%, because `plat_time_us` is
an SVC and costs more than the few dozen instructions it brackets.

### The rung structure

The guest advances one logical frame per whole number of VI retraces, so the
rates available are 60/N: 30, 20, 15, 12, 10. The flat map sits between two
of them -- `[frame] over 60/30/20/15/10/5/2 fps: 0 0 0 67 53 0 0, worst 67
ms`, which is 67 frames of 120 at the 20 fps rung and 53 spilling to 4
retraces. The average of 15.0 is that straddle, not a limit, and the next
rung needs the guest frame under 50 ms against about 46 now.

### Two controllers solving the same problem

The map's frame target was 83,415 us -- 12 fps -- which was the rate it
already held, so the thinning controller was never late and never cut
anything. Raised to the 50 ms rung, with its floor lowered from 4/16 to 2/16,
it walks itself down: `[q] 10920 primitives at 101 ms, target 50 ms: keeping
2/16`.

That exposed the real waste. Skipping protects the simulation's pace by
dropping pictures; thinning protects it by drawing less of each one. Run
together, the controller cut the map to 2/16 and the skipper then showed one
frame in three of the result -- 15 logical frames a second delivered as 5.
Only one of them adapts now.

### Where the map stands

| | logical fps | frames drawn | visible fps | primitives drawn |
|---|---|---|---|---|
| before | 8.4 | 34% | 2.9 | 3,734 |
| defaults now | 11.5 | 100% | 11.5 | 1,491 |
| `map_2d` | 15.0 | 100% | 15.0 | 150 |

Four times the visible rate, and short of the 20-25 asked for. The guest is
the wall: 48% game code, 21% idle and 30% blocked on core 2 at the default
setting. The remaining lever large enough to matter is HLE for the GX SDK --
`GXLoadTexMtxImm` is 18.1% of guest running time by itself and the hot GX
calls together are about half -- which was worth nothing while core 2 was the
critical path and is worth everything now that it is not. It needs
`config/hle.txt`, hence regeneration of 100 MB of C, and FIFO encodings
derived from what the game emits rather than guessed, because a wrong one
hangs a console.

## 22. Textures hashed every frame, and a guest frame 0.15 ms too long

### 22.1 Timing the pieces of a draw

`plat_time_us()` is an SVC, too dear to bracket a pipe store (section 21) but
affordable around sections of hundreds of microseconds that run a couple of
hundred times a frame. `sub_prof` (off by default) times each piece of a GPU
batch on core 2. World map, defaults, per frame:

| piece | ms | calls |
|---|---|---|
| draw call (`batch_flush`) | 5.4 | 214 |
| **texture setup** | **11.7** | 214 |
| uniforms | 0.9 | 214 |
| vertex write, new batch | 2.6 | 214 |
| program, fragment ops, scissor | 3.0 | 214 |
| **append to an open batch** | **13.6** | 1,276 |

The instrument costs about 2 us a section, which is why core 2 read 80-85 ms
with it on against 76-77 off. Uniforms at 0.9 ms said caching them was
nearly worthless; texture setup at 54 us a batch said something was wrong.

### 22.2 Every texture drawn was hashed whole, every frame

Counting inside `gx_get_texture`: 77 full-content hashes over 1,002 KiB a
frame, and no mid-frame invalidations. The cache generation advances each
frame, so each texture drawn was re-hashed to notice the guest rewriting
texture memory in place. NSMBW does not do that to its models -- it animates
by switching textures -- and the case that does, video, changes every byte.

The per-frame check is now a sample: sixteen 64-byte slices spread across the
texture, plus its palette. The full hash still runs once in sixteen frames
for each texture, staggered by identity, so a small in-place edit is caught
within sixteen frames rather than one. Textures of 2 KiB or less are hashed
whole as before; `tex_full_verify` restores the old rule.

| | textures | KiB hashed | core 2 | map |
|---|---|---|---|---|
| before | 11.7 ms | 1,002 | 77.1 ms | 13.1 fps |
| sampled | 2.8 ms | 84 | 67.7 ms | 14.7 fps |

### 22.3 Two filters that each save a little

- **CP writes that change nothing.** The game rewrites CP registers for every
  shape, mostly with the values already there, and each write marked the
  vertex setup dirty, so the next primitive reran `setup_xf` and rebuilt a
  plan -- including the 14 in 16 that thinning then drops, which only need
  the vertex size. Unchanged writes now return early, and `gx_vertex_size`
  has its own cache keyed on VCD/VAT changes. Parse floor (`gx_skip_all`)
  21.9 -> 20.0 ms. `gx_cp_always_dirty` restores it.
- **Uniform sets that repeat.** citro3d marks a uniform dirty whatever the
  value, and the draw re-emits every dirty register. Comparing against
  citro3d's own copy first: draw call 5.5 -> 4.9 ms, uniform setting 0.9 ->
  1.2 ms for the compares. `gx_unif_always` restores it.

- **Vertex writing decided per primitive.** `tl_write_verts` re-tested the
  colour mode and matrix mode and switched on each unit's texgen source row
  for every vertex. In the common case -- one matrix for the primitive, no
  CPU lighting, units constant or regular texgens -- those are fixed, so the
  row becomes an offset and a count up front and the loop only copies.
  `tl_verify` runs both writers and compares bytes: 0 of 6,051,004 vertices
  differed. Appends 13.6 -> 11.8 ms, core 2 67.2 -> 65.4 ms, map 14.8 ->
  15.4 fps. `tl_general` turns it off.

- **Fragment ops and scissor remembered.** Re-applied for every batch, and
  every citro3d setter marks state for the draw to re-emit, though the GX
  registers behind them rarely change between batches. The last registers
  applied are kept; the EFB copies, the present and every change of render
  target forget them. Draw call 5.1 -> 4.4 ms, core 2 63.5 -> 62.7 ms; the
  map screenshot at 230 s matches the previous build's apart from animation
  phase. `gx_frag_always` re-applies every time.

### 22.4 The parser fast path, and a race it surfaced once

`parse_whole` (commit 8fa9019) handles a whole GX command where it lies --
primitives drawn in place, XF loads written in place, everything else copied
once and executed -- instead of feeding the byte loop one byte at a time.
Core 2 93.2 -> 76-77 ms, map 11.5 -> 13.1 fps. `gx_parse_slow` restores the
byte loop.

One of four runs threw 253 "display list ... ignored" lines in a single
burst as the game left the map for a level; every one of about 200 other
logs has exactly the 3 ES-ioctl lines. The level then rendered cleanly. This
is the existing teardown race, not the fast path's: the early draw-done
sniffer lets the guest free display lists that core 2 is still reading in
place. Disabling early draw-done closes it and costs 13.1 -> 10.5 fps, so it
stays open and noted.

### 22.5 What the guest does with a 67 ms frame

With core 2 cheaper the guest is back near the wall, and every guest-limited
configuration -- renderer skipped outright (`gx_skip_all`), map drawn flat --
lands on exactly 15.0 fps with 31% of the guest idle. A saturated machine
does not produce an exact rung with a third of its time spare, so a frame
timeline (`vi_trace`, since removed) recorded retraces, guest idle and wake,
draw-done tokens and every interrupt dispatch:

    R50.0 V50.0 x50.1 D51.0 F51.1 x51.1 ... I100.3 D100.3 R100.3

- the retrace (R) and its interrupt (V) wake the main thread (x);
- 1 ms of copy-out, then a draw-done token (D), whose finish interrupt (F)
  comes back at once through the early sniffer and readies the thread again;
- 49.1 ms of game work, ending 0.15 ms **after** the third retrace at
  50.05 ms -- so the frame waits for the fourth, at 66.7.

The guest frame is 50.2 ms against a 50.05 ms rung. The 31% idle is the
16.5 ms from just missing one retrace to the next.

Getting there meant closing several plausible wrong answers, each measured:

- **VIWaitForRetrace's thread queue is never waited on.** EGG waits on its
  own message queue fed from a retrace callback.
- **The audio cap.** It schedules a capped block a period ahead before
  checking the cap, so a capped block was dropped rather than held. Checking
  first changed nothing measurable.
- **The remote-speaker alarm.** The guest appeared to wake exactly on ticks
  of the alarm at 80270C20 (an nw4r::snd routine over four 0xA8-byte records,
  about 6.7 ms). It was an artifact. Polls exist only in spin loops (797
  sites) and in interrupt enable/restore, so a stretch of pure computation
  has no polls at all; the decrementer that fell due during it is dispatched
  at the first poll afterwards, and "idle" and "awake" are only observable at
  polls. A gap logger found 5.8 ms and 8.5-9.4 ms poll-free stretches every
  frame, which is ordinary game code, not blocking.
- **Holding the retrace until the guest is idle** (released at most one
  period late) made it worse, 74-77 ms frames: the guest goes idle in
  `GXDrawDone` before it starts waiting for the retrace, so a released
  retrace is consumed by nobody and the frame waits for the next.
- **Flushing the write-gather stage on the draw-done word** (45000002)
  changed nothing: the token was not waiting in the stage, it is written 1 ms
  after the retrace because that is how long the copy-out takes.

### 22.6 Moving the rung instead of the frame

If the guest frame is 50.2 ms and the rung 50.05, a slightly longer retrace
should let the frame fit three of them. `vi_period_us` sets the emulated VI
period (default 16,683). On the flat map, where the guest is the limit:

| VI period | three retraces | map, flat | frames on the 3-retrace rung |
|---|---|---|---|
| 16,683 us | 50.05 ms | 15.0 fps | 67-68 of 120 |
| 16,900 us | 50.7 ms | 15.6 fps | 25 of 120 |
| 17,500 us | 52.5 ms | **17.0 fps** | **108-117 of 120** |

So in this view the guest frame is 51-52 ms, a little longer than the single
timeline suggested. NSMBW steps its logic once per frame, so the 17.5 ms
period's 13% more logical frames are 13% more game speed as well as
smoothness. It is not the default: it slows every 60 and 30 fps scene by 5%,
at defaults the map is limited by core 2 (67 ms) so it does nothing there,
and no level could be reached for measurement (autoplay did not enter one in
300 s). It is the lever to try first on a level that sits just under a rung.

### 22.7 Where it stands

| | core 2 | map, defaults | map, flat |
|---|---|---|---|
| start of session | 76-77 ms | 13.1 fps | 15.0 fps |
| textures sampled | 67.7 ms | 14.7 fps | 15.0 fps |
| CP and uniform filters | 67.2 ms | 14.8 fps | 15.0 fps |
| vertex writer, decisions per primitive | 65.4 ms | 15.4 fps | 15.0 fps |
| fragment ops and scissor remembered | 62.7 ms | 15.5-16.0 fps | 15.0 fps |
| + `vi_period_us:17500` (opt-in) | 67.1 ms | 14.8 fps | 17.0 fps |

The map at defaults is now held by **both** sides at once: core 2 at 63 ms
and the guest at 51-52 ms, against the 50 ms the 20 fps rung needs. Core 2's
frame is about 20 ms of parsing (`gx_skip_all`), 17 ms of vertex loading
(`gx_no_submit` minus that) and 30 ms of submission, of which converting
vertices for the GPU is about 16 ms. A fused loader that writes the GPU's
vertex format directly, skipping the intermediate `GXRawVertex`, is the
largest remaining piece on that side. On the guest side, 1-2 ms is all the
20 fps rung needs, so the GX SDK HLE of section 21 is worth doing next.

Thinning harder does not get there either. `thin_floor:1` brings core 2 to
50.6 ms, and the map stays at 15.0 fps (16.7 with `vi_period_us:17500`)
because the guest is then the wall -- and at 1/16 the map is scattered
fragments under the HUD. Closed.

## 23. Full speed: steps apart from pictures, and work nobody looks at

The aim changed in this session from "more fps" to "no slow motion, and then
as many pictures as fit". All figures are from Azahar with New 3DS clocks,
default settings, no thinning, scripted input (`pad_script`): the world 1 map
and the first run of level 1-1. Nothing here has been timed on a console.

### 23.1 Several steps for one picture

The game does one logic step and one picture per frame and is written for 60 a
second: at 15 fps it ran at 25% speed. `runtime/src/hle_main.c` replaces the
main loop. It keeps a bank of real time, runs a step for every 16.7 ms in it,
and paints only after the last one (at most 4 steps a picture, 8 while the
renderer is still busy). The `[step]` log line gives the split:

    [step] game at 100% speed: 60.0 steps/s, 20.3 pictures/s; step 6.0 ms, picture 30.6 ms + ...

`one_step` restores the original loop. Everything below is judged by that
line: what a step costs decides whether the game slows down, what a picture
costs decides how many there are.

### 23.2 What changed, and what each part gave

| change | effect |
|---|---|
| display lists kept as GPU meshes (`gx.c`, `gfx_c3d.c`) | the map's triangles all drawn, thinning no longer needed |
| scratch registers in C locals (`recomp/lanes.py`), native maths | map step 11.3 -> 7.3 ms |
| at most one picture of renderer lag, sync on large heap frees | fixed corrupted levels once the guest outran the renderer |
| lists lit by the ambient color alone are retained too | renderer 62 -> 43 ms a picture (map) |
| model matrices only for drawn steps, light maps every third picture | map step 7.3 -> 6.0 ms, renderer 43 -> 33 ms |
| display wait without the 1 ms tick | 3.5 -> 1 ms a picture |
| small leaves inlined, native sin/cos, sqrt, box overlap, tile quads | 1-1 step about 8.0 -> 7.5 ms, picture 23.3 -> 22.3 ms |
| native `GXBegin`, `GXLoadTexObjPreLoaded` (`runtime/src/hle_gx.c`) | picture about 0.7 ms less |

Points worth knowing before touching any of it:

- **Lighting with no lights.** Much of a scene sets the lighting bit with an
  empty light mask. That is material times ambient, a constant, but the lit
  path worked it out per vertex on the CPU and kept the list from being
  retained.
- **Lazy matrices** (`runtime/src/hle_lazy.c`). `m3d::mdl_c::calcWorld` was a
  quarter of the time on the map and ran in every step. In a step no picture
  follows, it is left until something asks for a bone through
  `getMatrixForNode`, the only function that reads them directly, or until the next
  drawn step. A model is only skipped if it was also worked out the step
  before. Pose blending therefore advances on drawn steps only.
  `calc_always` and `light_always` restore the originals.
- **Conditional hooks.** `config/hle.txt` accepts `+hook_x` (runs first, then
  the original) and `+skip_x` (returns to the caller if the C function returns
  1).
- **The flush primitive.** The SDK's `GXBegin` sends a primitive of zeros after
  every texture load, for the console's pipeline. The native one does not.
- `802E8620`, near the symbol `fmod`, is the C library's `sqrt`.

### 23.3 Two rendering bugs

**Black skies.** The sky of the map and of the levels is one TEV stage blending
two constant colors. A PICA stage has one constant, so the second went in the
combiner buffer -- but the register that sets the buffer's color is only
visible from the *second* stage on; the first reads black. A stage that does
nothing is now put in front when the first one needs the buffer.

**Light maps** needed a grid for their indirect quads and the wrap mode of the
normal map; see the commit.

**The map's menu sometimes stood on black.** The game copies the screen once when
the menu opens and shows that still behind it. When textures went over their
budget the least recently used entry was dropped, and a copy that had not been
shown for three pictures could be it. A texture can be decoded again, a copy
cannot. Copies now count as used for 600 frames longer, and the oldest one goes
only when VRAM has no room for a new one.

**Fog is not implemented.** The map sets linear fog (color DCFFFF) that by the
registers starts at 16,700 units of a 20,000 unit view, so it can only touch the
most distant hills. Level 1-1 sets none.

### 23.4 Where it stands

| scene | before the split loop | now |
|---|---|---|
| world 1 map | ~25% speed, 15 pictures/s | **100% speed, 21 pictures/s** |
| level 1-1, most of it | not measured before; 52% and 10 early in this session | **100% speed, 24-25 pictures/s** |
| level 1-1, worst stretch (many enemies) | | **85% speed, 12.8 pictures/s** |
| item screen, menus on the map | | 92-103% speed, 14-15 pictures/s |
| loading a scene | | 45-85% over the 5 s window it falls in |

Two scripted runs, 330 s (level, death, map, level again, item screen) and 260 s
(pause, map menu, star coin list), had no crash and no stream errors. Finishing a level, other worlds and multiplayer were not
exercised, nor was a real console.

Core 0 is the limit everywhere now; the renderer is busy two thirds of the
time. In the worst stretch a step takes 14 ms, most of it enemies testing the
ground and walls around them, spread thin: no single function has more than
3.3%. The picture's 30 ms on the map is nw4r walking its models and layouts;
layouts are the largest single part and are drawn from scratch every time.

Tools added: `gx_profile` with a `TRACE=1 GXPROF=1` build profiles the renderer
by C function (`[gxf]` lines).
