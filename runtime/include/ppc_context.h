/* Guest CPU state and memory accessors shared by recompiled code and runtime. */
#pragma once
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <setjmp.h>

#ifdef __3DS__
#define RT_CTX_REG 1
#ifdef RT_GUEST_CODE
register struct PPCContext *c __asm__("r9");   /* before any function: see RT_CTX */
#endif
#endif

#ifdef _MSC_VER
#include <stdlib.h>
#include <intrin.h>
#define bswap16(x) _byteswap_ushort(x)
#define bswap32(x) _byteswap_ulong(x)
#define bswap64(x) _byteswap_uint64(x)
#define __builtin_popcount(x) ((int)__popcnt(x))
static __forceinline uint32_t ppc_clz(uint32_t v) { unsigned long i; return _BitScanReverse(&i, v) ? 31 - i : 32; }
#define RT_INLINE static __forceinline
#else
#define bswap16(x) __builtin_bswap16(x)
#define bswap32(x) __builtin_bswap32(x)
#define bswap64(x) __builtin_bswap64(x)
static inline uint32_t ppc_clz(uint32_t v) { return v ? __builtin_clz(v) : 32; }
#define RT_INLINE static inline __attribute__((always_inline))
#endif

/* Recompiled functions take the guest context as a restrict pointer. Guest
 * memory is a separate allocation reached through g_membias, never the host
 * context struct, so no guest store can touch *c -- but a store through a
 * uint8_t * may alias anything as far as the compiler knows, which forced it
 * to write back and reload c->r[] around every one of the ~468,000 guest
 * loads and stores. With the promise stated it keeps guest registers in host
 * registers instead. Functions that call a returns_twice helper
 * (OSSaveContext) are emitted without it. -DRT_NO_RESTRICT turns it off. */
#if defined(RT_NO_RESTRICT)
#define RT_RESTRICT
#elif defined(_MSC_VER)
#define RT_RESTRICT __restrict
#else
#define RT_RESTRICT __restrict__
#endif

typedef union { double d; uint64_t u; } fpr_t;
typedef struct { uint8_t lt, gt, eq, so; } crf_t;

/* the bits of a floating point register kept in a C variable */
RT_INLINE uint64_t d2u(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }
RT_INLINE double u2d(uint64_t u) { double d; memcpy(&d, &u, 8); return d; }

/* On a 3DS the context pointer has a register of the ARM to itself, r9, in all
 * recompiled code: 110,000 calls need not pass it on, and the functions need not
 * keep it. The runtime's C code knows nothing of it and may use r9 as it likes,
 * as long as it gives it back, which the calling convention asks of it anyway. So
 *   - recompiled code calls C functions the usual way, c being their argument;
 *   - C code enters recompiled code through RT_ENTER(context, function), or
 *     ppc_call_indirect(), or an f_XXXXXXXX (config/hle.txt knows which).
 * Functions of the table (ppc_func_t) are of the first kind. Elsewhere c is an
 * ordinary parameter. (Idea: SonWauWau's port to the New 3DS.) */
#ifdef RT_CTX_REG
#define RT_CTX void
#define RT_CTX_AGAIN void
#define RT_CTX_
#define RT_C
#define RT_C_
#else
#define RT_CTX PPCContext *RT_RESTRICT c
#define RT_CTX_AGAIN PPCContext *c      /* the function has a setjmp: c is read again after it */
#define RT_CTX_ PPCContext *RT_RESTRICT c,
#define RT_C c
#define RT_C_ c,
#endif

typedef struct PPCContext {
    uint32_t r[32];
    fpr_t f[32];        /* ps0 / plain FPR */
    double ps1[32];     /* paired-single slot 1 */
    crf_t cr[8];
    uint32_t lr, ctr;
    uint32_t ca, so, ov; /* XER bits */
    uint32_t fpscr;
    uint32_t gqr[8];
    uint32_t msr;
} PPCContext;

/* Guest address -> host pointer.
 *
 * On a 3DS all guest memory is one piece at a fixed place, MEM2 right behind MEM1
 * (config/patches.txt), and an addition of one instruction gets there. The table
 * below took three and a memory access more, for 468,000 places in the code: a
 * quarter of it. Nothing catches an address outside: the PC build finds those
 * (-DRT_CHECK_MAP).
 *
 * RT_GUEST_CODE is defined by recompiled code, which uses the cached view of
 * memory: addresses from 0x80000000. Constants may be in another view, and so may
 * what the runtime gets. */
#if defined(__3DS__) && defined(RT_LAZY_RAM)
#define RT_MEM1_HOST 0x09000000u       /* the difference has to be an ARM immediate */
RT_INLINE uint8_t *host_ptr(uint32_t a)
{
#ifdef RT_GUEST_CODE
    if (!__builtin_constant_p(a))
        return (uint8_t *)(a + (RT_MEM1_HOST - 0x80000000u));
#endif
    return (uint8_t *)((a & 0x3FFFFFFFu) + RT_MEM1_HOST);
}
#else
/* Elsewhere, 64 KiB pages. Unmapped pages (including the
 * hardware register ranges, for accesses the lifter couldn't see statically)
 * point at a small shared scratch page. */
/* Guest page -> host, biased so the page offset need not be masked out of the
 * guest address: for a page mapped at `host`, g_membias[page] is
 * (uintptr_t)host - (page << 16), so g_membias[a >> 16] + a is the host
 * address.  Unsigned, so the wrap is defined.  The bias saves one ARM
 * instruction on each of the 468,000 guest accesses in the generated code. */
extern uintptr_t g_membias[65536];

#if defined(RT_CHECK_MAP) && defined(RT_GUEST_CODE)
void rt_check_map(uint32_t a);         /* memory.c */
#define CHECK_MAP(a) rt_check_map(a)
#else
#define CHECK_MAP(a) ((void)0)
#endif

RT_INLINE uint8_t *host_ptr(uint32_t a)
{
    CHECK_MAP(a);
    return (uint8_t *)(g_membias[a >> 16] + a);
}
#endif

RT_INLINE uint32_t ROTL32(uint32_t x, uint32_t n) { n &= 31; return n ? (x << n) | (x >> (32 - n)) : x; }

#ifdef _MSC_VER
/* x64 handles unaligned accesses; MSVC at /O1 would emit real memcpy calls */
#define RD(T, p) (*(const T __unaligned *)(p))
#define WR(T, p, v) (*(T __unaligned *)(p) = (v))
#else
#define RD(T, p) ({ T _v; memcpy(&_v, (p), sizeof(T)); _v; })
#define WR(T, p, v) do { T _v = (v); memcpy((p), &_v, sizeof(T)); } while (0)
#endif

RT_INLINE uint32_t ld8(uint32_t a)  { return *host_ptr(a); }
RT_INLINE uint32_t ld16(uint32_t a) { return bswap16(RD(uint16_t, host_ptr(a))); }
RT_INLINE uint32_t ld32(uint32_t a) { return bswap32(RD(uint32_t, host_ptr(a))); }
RT_INLINE uint64_t ld64(uint32_t a) { return bswap64(RD(uint64_t, host_ptr(a))); }
RT_INLINE uint32_t ld16_le(uint32_t a) { return RD(uint16_t, host_ptr(a)); }
RT_INLINE uint32_t ld32_le(uint32_t a) { return RD(uint32_t, host_ptr(a)); }
RT_INLINE void st8(uint32_t a, uint8_t v)   { *host_ptr(a) = v; }
RT_INLINE void st16(uint32_t a, uint16_t v) { WR(uint16_t, host_ptr(a), bswap16(v)); }
RT_INLINE void st32(uint32_t a, uint32_t v) { WR(uint32_t, host_ptr(a), bswap32(v)); }
RT_INLINE void st64(uint32_t a, uint64_t v) { WR(uint64_t, host_ptr(a), bswap64(v)); }
RT_INLINE void st16_le(uint32_t a, uint16_t v) { WR(uint16_t, host_ptr(a), v); }
RT_INLINE void st32_le(uint32_t a, uint32_t v) { WR(uint32_t, host_ptr(a), v); }

/* D-form accessors: the base register and the displacement stay apart, so the
 * page lookup is derived from the base alone.  Several accesses off one base --
 * a stack frame, a struct -- then share a single lookup, because the compiler
 * can see the base is unchanged between them, which it can because the context
 * pointer is restrict-qualified.  The displacement may therefore reach outside
 * the page, and for a base near a region edge outside the region; MEM_SLACK in
 * memory.c keeps that inside the allocation. */
RT_INLINE uint8_t *host_ptr_o(uint32_t b, int32_t o) {
    /* The displacement is applied to the host address, sign-extended to pointer
     * width -- not added to the guest address in 32 bits. Added in 32 bits, a
     * base near zero with a negative displacement (a null pointer read at a
     * negative offset, which C++ downcasts do produce) wraps to the top of the
     * guest space and lands outside every allocation; applied here it reaches
     * into the leading slack, where a wild access can do no harm. */
    return host_ptr(b) + (intptr_t)o;
}
RT_INLINE uint32_t ld8_o(uint32_t b, int32_t o)  { return *host_ptr_o(b, o); }
RT_INLINE uint32_t ld16_o(uint32_t b, int32_t o) { return bswap16(RD(uint16_t, host_ptr_o(b, o))); }
RT_INLINE uint32_t ld32_o(uint32_t b, int32_t o) { return bswap32(RD(uint32_t, host_ptr_o(b, o))); }
RT_INLINE uint64_t ld64_o(uint32_t b, int32_t o) { return bswap64(RD(uint64_t, host_ptr_o(b, o))); }
RT_INLINE void st8_o(uint32_t b, int32_t o, uint8_t v)   { *host_ptr_o(b, o) = v; }
RT_INLINE void st16_o(uint32_t b, int32_t o, uint16_t v) { WR(uint16_t, host_ptr_o(b, o), bswap16(v)); }
RT_INLINE void st32_o(uint32_t b, int32_t o, uint32_t v) { WR(uint32_t, host_ptr_o(b, o), bswap32(v)); }
RT_INLINE void st64_o(uint32_t b, int32_t o, uint64_t v) { WR(uint64_t, host_ptr_o(b, o), bswap64(v)); }

RT_INLINE double ldf32(uint32_t a) { uint32_t v = ld32(a); float f; memcpy(&f, &v, 4); return f; }
RT_INLINE void stf32(uint32_t a, double d) { float f = (float)d; uint32_t v; memcpy(&v, &f, 4); st32(a, v); }
RT_INLINE double ldf32_o(uint32_t b, int32_t o) { uint32_t v = ld32_o(b, o); float f; memcpy(&f, &v, 4); return f; }
RT_INLINE void stf32_o(uint32_t b, int32_t o, double d) { float f = (float)d; uint32_t v; memcpy(&v, &f, 4); st32_o(b, o, v); }

/* Hardware register access (GX FIFO, VI, PI, ...) — implemented by the runtime. */
uint32_t mmio_ld8(uint32_t a);
uint32_t mmio_ld16(uint32_t a);
uint32_t mmio_ld32(uint32_t a);
uint64_t mmio_ld64(uint32_t a);
void mmio_st8(uint32_t a, uint8_t v);
void mmio_st16(uint32_t a, uint16_t v);
void mmio_st32(uint32_t a, uint32_t v);
void mmio_st64(uint32_t a, uint64_t v);
void mmio_stf32(uint32_t a, double v);
double mmio_ldf32(uint32_t a);
/* the GX write-gather pipe, 0xCC008000 */
void wg_st8(uint8_t v);
void wg_st16(uint16_t v);
void wg_st32(uint32_t v);
void wg_stf32(float v);

/* Checked accessors, used in functions that compute hardware addresses at
 * runtime (0xCC000000-0xCDFFFFFF go to the register emulation). */
#define IS_HW(a) (((a) >> 25) == (0xCC000000u >> 25))
#ifdef RT_SMALL_CODE               /* 3DS: out of line, 4 % less code */
#define CHK_FN static __attribute__((noinline, unused))
#else
#define CHK_FN RT_INLINE
#endif
CHK_FN uint32_t chk_ld8(uint32_t a)  { return IS_HW(a) ? mmio_ld8(a) : ld8(a); }
CHK_FN uint32_t chk_ld16(uint32_t a) { return IS_HW(a) ? mmio_ld16(a) : ld16(a); }
CHK_FN uint32_t chk_ld32(uint32_t a) { return IS_HW(a) ? mmio_ld32(a) : ld32(a); }
CHK_FN uint64_t chk_ld64(uint32_t a) { return IS_HW(a) ? mmio_ld64(a) : ld64(a); }
CHK_FN void chk_st8(uint32_t a, uint8_t v)   { if (IS_HW(a)) mmio_st8(a, v); else st8(a, v); }
CHK_FN void chk_st16(uint32_t a, uint16_t v) { if (IS_HW(a)) mmio_st16(a, v); else st16(a, v); }
CHK_FN void chk_st32(uint32_t a, uint32_t v) { if (IS_HW(a)) mmio_st32(a, v); else st32(a, v); }
CHK_FN void chk_st64(uint32_t a, uint64_t v) { if (IS_HW(a)) mmio_st64(a, v); else st64(a, v); }
CHK_FN void chk_stf32(uint32_t a, double v)  { if (IS_HW(a)) mmio_stf32(a, v); else stf32(a, v); }
/* psq_st of an unquantized pair: one check for both halves */
CHK_FN void chk_stf32x2(uint32_t a, double v, double w) {
    if (IS_HW(a)) { mmio_stf32(a, v); mmio_stf32(a + 4, w); } else { stf32(a, v); stf32(a + 4, w); }
}
/* the same, with the displacement kept apart; see host_ptr_o */
CHK_FN uint32_t chk_ld8_o(uint32_t b, int32_t o)  { uint32_t a = b + (uint32_t)o; return IS_HW(a) ? mmio_ld8(a)  : ld8_o(b, o); }
CHK_FN uint32_t chk_ld16_o(uint32_t b, int32_t o) { uint32_t a = b + (uint32_t)o; return IS_HW(a) ? mmio_ld16(a) : ld16_o(b, o); }
CHK_FN uint32_t chk_ld32_o(uint32_t b, int32_t o) { uint32_t a = b + (uint32_t)o; return IS_HW(a) ? mmio_ld32(a) : ld32_o(b, o); }
CHK_FN uint64_t chk_ld64_o(uint32_t b, int32_t o) { uint32_t a = b + (uint32_t)o; return IS_HW(a) ? mmio_ld64(a) : ld64_o(b, o); }
CHK_FN void chk_st8_o(uint32_t b, int32_t o, uint8_t v)   { uint32_t a = b + (uint32_t)o; if (IS_HW(a)) mmio_st8(a, v);  else st8_o(b, o, v); }
CHK_FN void chk_st16_o(uint32_t b, int32_t o, uint16_t v) { uint32_t a = b + (uint32_t)o; if (IS_HW(a)) mmio_st16(a, v); else st16_o(b, o, v); }
CHK_FN void chk_st32_o(uint32_t b, int32_t o, uint32_t v) { uint32_t a = b + (uint32_t)o; if (IS_HW(a)) mmio_st32(a, v); else st32_o(b, o, v); }
CHK_FN void chk_st64_o(uint32_t b, int32_t o, uint64_t v) { uint32_t a = b + (uint32_t)o; if (IS_HW(a)) mmio_st64(a, v); else st64_o(b, o, v); }
CHK_FN void chk_stf32_o(uint32_t b, int32_t o, double d) { uint32_t a = b + (uint32_t)o; if (IS_HW(a)) chk_stf32(a, d); else stf32_o(b, o, d); }
#define chk_ld16_le ld16_le
#define chk_ld32_le ld32_le
#define chk_st16_le st16_le
#define chk_st32_le st32_le

/* Value-returning forms of the condition register writers.  The lifter uses
 * these when it holds a CR field in a local, which lets the compiler keep the
 * field in a register and drop the flag computations nothing reads -- see P3
 * in docs/3DS_PERFORMANCE_REPORT.md.  The context-writing forms below are
 * defined in terms of these, so there is one definition of each rule. */
static inline crf_t ppc_cr_v(int lt, int gt, int eq, uint32_t so) {
    crf_t r;
    r.lt = (uint8_t)!!lt; r.gt = (uint8_t)!!gt; r.eq = (uint8_t)!!eq; r.so = (uint8_t)!!so;
    return r;
}
static inline crf_t ppc_set_cr0_v(uint32_t v, uint32_t so) {
    int32_t s = (int32_t)v;
    return ppc_cr_v(s < 0, s > 0, s == 0, so);
}
static inline crf_t ppc_cmp_v(int32_t a, int32_t b, uint32_t so) {
    return ppc_cr_v(a < b, a > b, a == b, so);
}
static inline crf_t ppc_cmpl_v(uint32_t a, uint32_t b, uint32_t so) {
    return ppc_cr_v(a < b, a > b, a == b, so);
}
static inline crf_t ppc_fcmp_v(double a, double b) {
    int un = isnan(a) || isnan(b);
    return ppc_cr_v(!un && a < b, !un && a > b, !un && a == b, (uint32_t)un);
}
static inline crf_t ppc_cr_bits_v(uint32_t n) {
    return ppc_cr_v(n >> 3 & 1, n >> 2 & 1, n >> 1 & 1, n & 1);
}

static inline void ppc_set_cr0(PPCContext *c, uint32_t v) {
    c->cr[0] = ppc_set_cr0_v(v, c->so);
}
static inline void ppc_cmp(PPCContext *c, int f, int32_t a, int32_t b) {
    c->cr[f] = ppc_cmp_v(a, b, c->so);
}
static inline void ppc_cmpl(PPCContext *c, int f, uint32_t a, uint32_t b) {
    c->cr[f] = ppc_cmpl_v(a, b, c->so);
}
static inline void ppc_fcmp(PPCContext *c, int f, double a, double b) {
    c->cr[f] = ppc_fcmp_v(a, b);
}
static inline void ppc_set_cr1(PPCContext *c) {
    c->cr[1] = ppc_cr_bits_v(c->fpscr >> 28);
}
static inline uint32_t ppc_get_cr(PPCContext *c) {
    uint32_t v = 0;
    for (int i = 0; i < 8; i++)
        v = v << 4 | c->cr[i].lt << 3 | c->cr[i].gt << 2 | c->cr[i].eq << 1 | c->cr[i].so;
    return v;
}
static inline void ppc_set_cr(PPCContext *c, uint32_t v, uint32_t fxm) {
    for (int i = 0; i < 8; i++) {
        if (!(fxm & (0x80 >> i))) continue;
        uint32_t n = v >> (28 - 4 * i);
        c->cr[i].lt = n >> 3 & 1; c->cr[i].gt = n >> 2 & 1; c->cr[i].eq = n >> 1 & 1; c->cr[i].so = n & 1;
    }
}
static inline uint32_t ppc_get_xer(PPCContext *c) { return c->so << 31 | c->ov << 30 | c->ca << 29; }
static inline void ppc_set_xer(PPCContext *c, uint32_t v) { c->so = v >> 31 & 1; c->ov = v >> 30 & 1; c->ca = v >> 29 & 1; }

/* shift right algebraic, and the carry it leaves: ones shifted out of a
 * negative number */
RT_INLINE uint32_t ppc_sraw(uint32_t s, uint32_t n) {
    return (uint32_t)((int32_t)s >> (n & 0x20 ? 31 : n & 31));
}
RT_INLINE uint32_t ppc_sraw_ca(uint32_t s, uint32_t n) {
    return (int32_t)s < 0 && (n & 0x20 || (s & ((1u << (n & 31)) - 1)));
}
static inline uint32_t ppc_divw(uint32_t a, uint32_t b) {
    if (b == 0 || (a == 0x80000000u && b == 0xFFFFFFFFu)) return ((int32_t)a < 0 && b == 0) ? 0xFFFFFFFFu : 0;
    return (uint32_t)((int32_t)a / (int32_t)b);
}
static inline uint64_t ppc_fctiw(PPCContext *c, double d, int toward_zero) {
    int32_t r;
    if (isnan(d)) r = (int32_t)0x80000000;
    else if (d >= 2147483647.0) r = 0x7FFFFFFF;
    else if (d <= -2147483648.0) r = (int32_t)0x80000000;
    else r = toward_zero || (c->fpscr & 3) == 1 ? (int32_t)d : (int32_t)nearbyint(d);
    return 0xFFF8000000000000ull | (uint32_t)r;
}
static inline double ppc_frsqrte(double d) { return 1.0 / sqrt(d); }
static inline void ppc_mtfsf(PPCContext *c, uint32_t fm, uint32_t v) {
    uint32_t m = 0;
    for (int i = 0; i < 8; i++) if (fm & (1 << i)) m |= 0xFu << (4 * i);
    c->fpscr = (c->fpscr & ~m) | (v & m);
}
static inline void ppc_mcrfs(PPCContext *c, int d, int s) {
    uint32_t n = c->fpscr >> (28 - 4 * s);
    c->cr[d].lt = n >> 3 & 1; c->cr[d].gt = n >> 2 & 1; c->cr[d].eq = n >> 1 & 1; c->cr[d].so = n & 1;
}
static inline void ppc_dcbz(uint32_t a) { memset(host_ptr(a & ~31u), 0, 32); }

/* Function-entry trace (build with -DRT_TRACE_ENABLED): ring buffer of the last
 * guest functions entered, dumped on fatal errors.
 *
 * The write is three memory accesses on entry to every guest function, and
 * there are 39,007 of them. Measured with tools/lifter/codegen_cost.py it costs
 * +12.5 % instructions, +23 % loads and +14 % stores across the generated code
 * (465 -> 523 instructions over the kernels), so it is worth being able to turn
 * off: the 3DS build defines RT_NO_TRACE unless made with TRACE=1. The dump
 * sites then compile out with it and a crash report has no guest backtrace. */
#if defined(RT_TRACE_ENABLED) || (defined(__3DS__) && !defined(RT_NO_TRACE))
/* on 3DS unless RT_NO_TRACE: crash reports list the last guest functions entered */
#define RT_TRACE_RING 1
#ifdef RT_TRACE_ENABLED
#define RT_TRACE_MASK 0x3FFFFu
#else
#define RT_TRACE_MASK 1023u
#endif
extern uint32_t g_trace_ring[RT_TRACE_MASK + 1];
extern uint32_t g_trace_pos;
#define RT_TRACE(a) (g_trace_ring[g_trace_pos++ & RT_TRACE_MASK] = (a))
#else
#define RT_TRACE(a) ((void)0)
#endif

/* The return address of a call from one recompiled function to another. The C
 * return does the returning; what is left of it is a guest stack that names
 * the callers in a crash report, for a dozen bytes of code at each of 100,000
 * calls. So it goes with the trace. Calls into the runtime (config/hle.txt)
 * and indirect ones always set it. */
#ifdef RT_NO_TRACE
#define RT_LR(c, a) ((void)0)
#else
#define RT_LR(c, a) ((c)->lr = (a))
#endif

/* Implemented by the runtime. */
extern volatile uint32_t g_rt_pending;     /* nonzero: an interrupt may be deliverable */
void rt_poll_slow(PPCContext *c);
jmp_buf *rt_save_context(PPCContext *c);  /* OSSaveContext call sites */
RT_INLINE void rt_poll(PPCContext *c) { if (g_rt_pending) rt_poll_slow(c); }
void ppc_call_indirect(PPCContext *c, uint32_t target);
void ppc_unimplemented(PPCContext *c, uint32_t addr, uint32_t word);
void ppc_fell_off(PPCContext *c, uint32_t addr);
void ppc_trap(PPCContext *c, uint32_t addr);
void ppc_syscall(PPCContext *c, uint32_t addr);
void ppc_rfi(PPCContext *c);
void ppc_mtmsr(PPCContext *c, uint32_t v);
uint32_t ppc_mfspr(PPCContext *c, int spr);
void ppc_mtspr(PPCContext *c, int spr, uint32_t v);
uint32_t ppc_mftb(PPCContext *c, int spr);
void ppc_psq_l(PPCContext *c, uint32_t ea, int w, int gqr, int frd);
void ppc_psq_st(PPCContext *c, uint32_t ea, int w, int gqr, int frs);
void ppc_lswi(PPCContext *c, uint32_t ea, int rd, int n);
void ppc_stswi(PPCContext *c, uint32_t ea, int rs, int n);

#ifdef RT_CTX_REG
typedef void (*ppc_func_t)(void);
void rt_enter(PPCContext *k, ppc_func_t fn);
#define RT_ENTER(k, fn) rt_enter(k, fn)
#ifdef RT_GUEST_CODE
void rt_call(uint32_t target);
#define ppc_call_indirect(c, t) rt_call(t)
#endif
#else
typedef void (*ppc_func_t)(PPCContext *c);
#define RT_ENTER(k, fn) fn(k)
#endif
typedef struct { uint32_t addr; ppc_func_t fn; } ppc_func_entry_t;
extern const ppc_func_entry_t g_ppc_funcs[];
extern const uint32_t g_ppc_func_count;
