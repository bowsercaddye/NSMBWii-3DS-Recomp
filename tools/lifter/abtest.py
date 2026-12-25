"""Run every function of the game in two versions of the generated code.

    python tools/lifter/abtest.py <old_gen> <new_gen> <work_dir> <chunk> [runs]

Both versions of ppc_recomp_<chunk>.c are built into one program (MSVC). Each
function runs on the same random registers and memory in both; calls that
leave the chunk go to a stand-in that spoils the volatile registers. What has
to agree: memory outside the stack, the calls made and the registers their
callees read, r3, r4 and f1 on return, and r1, r2, r13-r31, f14-f31. The new
version leaves ppc_reads.txt in its folder: the registers each function reads,
and ppc_results.txt: the ones it may be asked for when it returns.
"""
import glob
import json
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from build_pc import msvc_env

HARNESS = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "ab_context.h"
typedef void (*fn_t)(PPCContext *);
typedef struct { uint32_t addr; fn_t o, n; uint32_t r, f; } pair_t;
extern const pair_t pairs[]; extern const int npairs;
typedef struct { uint32_t addr, r, f, gr, gf; } reads_t;
extern const reads_t reads[]; extern const int nreads;
uintptr_t g_membias[65536];
volatile uint32_t g_rt_pending;
#define SL 0x9000
uint8_t ab_shadow[0x10000]; int ab_stray;
static uint8_t heap_a[0x10000 + 2 * SL], stack_a[0x10000 + 2 * SL], tmpl[sizeof heap_a];
int ab_steps; jmp_buf ab_out; static int ncall, quiet;
#define LOG 4096
typedef struct { uint32_t t, r[8]; double f[8]; } call_t;
static call_t logs[2][LOG]; static int side;
static uint32_t rs; static uint32_t rnd(void) { rs = rs * 1103515245u + 12345u; return (rs >> 8) ^ (rs << 20); }
static const reads_t *find(uint32_t a) { int l = 0, h = nreads; while (l < h) { int m = (l + h) / 2; if (reads[m].addr == a) return &reads[m]; if (reads[m].addr < a) l = m + 1; else h = m; } return 0; }
static uint32_t value(void) { uint32_t k = rnd(); switch (k & 7) { case 0: return 0; case 1: return k >> 24; case 2: return 0xFFFFFFFFu; case 3: { float f = (float)((int)(k >> 8) - 8000000) / 65536.0f; uint32_t u; memcpy(&u, &f, 4); return u; } default: return 0x80000000u | (k & 0x3FFFFFC); } }
void ab_ext(PPCContext *c, uint32_t t)
{
    if (ncall >= 300) longjmp(ab_out, 2);
    call_t *l = &logs[side][ncall]; memset(l, 0, sizeof *l); l->t = t;
    const reads_t *q = find(t);
    for (int i = 0; i < 8; i++) { if (q && q->r >> (i + 3) & 1) l->r[i] = c->r[i + 3]; if (q && q->f >> (i + 1) & 1) l->f[i] = c->f[i + 1].d; }
    ncall++;
    uint32_t keep = rs; rs = t * 2654435761u + ncall * 7919u;
    c->r[0] = value(); for (int i = 3; i <= 12; i++) { uint32_t v = value(); if (!q || i > 4 || q->gr >> i & 1) c->r[i] = v; }
    for (int i = 0; i <= 13; i++) { double v = (double)(float)((int)(rnd() >> 12) - 500000) / 64.0; if (!q || i != 1 || q->gf >> i & 1) c->f[i].d = c->ps1[i] = v; }
    c->ctr = value(); ppc_set_cr(c, (ppc_get_cr(c) & 0x00FFF000u) | (rnd() & 0xFF000FFFu), 0xFF); c->ca = rnd() & 1;
    rs = keep;
}
void ppc_call_indirect(PPCContext *c, uint32_t t) { ab_ext(c, t); }
void ab_sf(PPCContext *c, int n) { for (; n < 32; n++) st64_o(c->r[11], (n - 32) * 8, c->f[n].u); }
void ab_rf(PPCContext *c, int n) { for (; n < 32; n++) c->f[n].u = ld64_o(c->r[11], (n - 32) * 8); }
void ab_sg(PPCContext *c, int n) { for (; n < 32; n++) st32_o(c->r[11], (n - 32) * 4, c->r[n]); }
void ab_rg(PPCContext *c, int n) { for (; n < 32; n++) c->r[n] = ld32_o(c->r[11], (n - 32) * 4); }
static uint32_t hw(uint32_t a) { return a * 2654435761u; }
uint32_t mmio_ld8(uint32_t a) { return hw(a) & 255; } uint32_t mmio_ld16(uint32_t a) { return hw(a) & 65535; }
uint32_t mmio_ld32(uint32_t a) { return hw(a); } uint64_t mmio_ld64(uint32_t a) { return hw(a); }
void mmio_stf32(uint32_t a, float v) {} void mmio_st8(uint32_t a, uint8_t v) {} void mmio_st16(uint32_t a, uint16_t v) {} void mmio_st32(uint32_t a, uint32_t v) {} void mmio_st64(uint32_t a, uint64_t v) {}
void rt_poll_slow(PPCContext *c) {} jmp_buf *rt_save_context(PPCContext *c) { static jmp_buf j; return &j; }
static void stop(void) { longjmp(ab_out, 3); }
void ppc_unimplemented(PPCContext *c, uint32_t a, uint32_t w) { stop(); } void ppc_fell_off(PPCContext *c, uint32_t a) { stop(); }
void ppc_trap(PPCContext *c, uint32_t a) { stop(); } void ppc_syscall(PPCContext *c, uint32_t a) {} void ppc_rfi(PPCContext *c) { stop(); }
void ppc_mtmsr(PPCContext *c, uint32_t v) { c->msr = v; } uint32_t ppc_mfspr(PPCContext *c, int s) { return hw(s); }
void ppc_mtspr(PPCContext *c, int s, uint32_t v) {} uint32_t ppc_mftb(PPCContext *c, int t) { return 77; }
void ppc_lswi(PPCContext *c, uint32_t e, int r, int n) { stop(); } void ppc_stswi(PPCContext *c, uint32_t e, int r, int n) { stop(); }
void ppc_psq_l(PPCContext *c, uint32_t e, int w, int g, int f) { c->f[f].d = (int16_t)ld16(e); c->ps1[f] = w ? 1.0 : (int16_t)ld16(e + 2); }
void ppc_psq_st(PPCContext *c, uint32_t e, int w, int g, int f) { stf32(e, c->f[f].d); if (!w) stf32(e + 4, c->ps1[f]); }
void rt_fatal(const char *f, ...) { stop(); } void rt_log(const char *f, ...) {}
void wg_st8(uint8_t v) {} void wg_st16(uint16_t v) {} void wg_st32(uint32_t v) {} void wg_stf32(float v) {}
static int samef(double a, double b) { return !memcmp(&a, &b, 8) || (a != a && b != b) || a == b; }
static int samew(uint32_t a, uint32_t b) { float x, y; if (a == b || (a >> 16 == 0x8170 && b >> 16 == 0x8170)) return 1; memcpy(&x, &a, 4); memcpy(&y, &b, 4); return x != x && y != y; }
static uint8_t heap_o[sizeof heap_a]; static PPCContext start, co, cn;
/* a not-a-number written across this word: its sign and quiet bits may differ */
static int nans(size_t i)
{
    for (size_t k = i < 3 ? 0 : i - 3; k < i + 4 && k + 4 <= sizeof heap_a; k++) {
        uint32_t x, y; memcpy(&x, heap_o + k, 4); memcpy(&y, heap_a + k, 4); x = bswap32(x); y = bswap32(y);
        if (x != y && (x & 0x7F800000u) == 0x7F800000u && (y & 0x7F800000u) == 0x7F800000u) return 1;
    }
    return 0;
}
static int go(fn_t f, PPCContext *c, int s)
{
    memcpy(heap_a, tmpl, sizeof heap_a); memset(stack_a, 0, sizeof stack_a); *c = start; side = s; ncall = 0; ab_steps = 200000; memset(ab_shadow, 0, sizeof ab_shadow); ab_stray = 0;
    int r = setjmp(ab_out); if (r) return r;
#ifdef _MSC_VER
    __try { f(c); } __except (1) { return 9; }
#else
    f(c);
#endif
    return 0;
}
int main(int argc, char **argv)
{
    int runs = atoi(argv[1]), bad = 0, done = 0, cut = 0, strays = 0, strayed = 0; static char first[200];
    for (uint32_t i = 0; i < 65536; i++) g_membias[i] = (uintptr_t)(heap_a + SL) - ((uintptr_t)i << 16);
    g_membias[0x8170] = (uintptr_t)(stack_a + SL) - ((uintptr_t)0x8170u << 16);
    for (int k = 0; k < npairs; k++) for (int q = 0; q < runs; q++) {
        if (!q) strayed = 0;
        rs = pairs[k].addr * 31u + q * 7777u;
        for (size_t i = 0; i < sizeof tmpl; i += 4) { uint32_t v = value(); v = (v & 0xFF) << 24 | (v & 0xFF00) << 8 | (v >> 8 & 0xFF00) | v >> 24; memcpy(tmpl + i, &v, 4); }
        memset(&start, 0, sizeof start);
        for (int i = 0; i < 32; i++) { start.r[i] = value(); start.f[i].d = start.ps1[i] = (double)(float)((int)(rnd() >> 12) - 500000) / 1024.0; }
        start.r[1] = 0x81708000u; start.r[2] = 0x80433080u; start.r[13] = 0x8042F680u; start.lr = 0x80123454u;
        ppc_set_cr(&start, rnd(), 0xFF);
        int a = go(pairs[k].o, &co, 0), na = ncall; memcpy(heap_o, heap_a, sizeof heap_a);
        int b = go(pairs[k].n, &cn, 1), nb = ncall; const char *why = 0; static char w[200];
        if (a || b) { cut++; if (a != b && a != 1 && b != 1) { sprintf(w, "stopped %d / %d", a, b); why = w; } if (a != 2 || b != 2) { if (!why) continue; } }
        else done++;
        if (!why && na != nb) { sprintf(w, "calls %d / %d", na, nb); why = w; }
        for (int i = 0; i < na && !why; i++) {
            call_t *x = &logs[0][i], *y = &logs[1][i];
            if (x->t != y->t) { sprintf(w, "call %d: %08X / %08X", i, x->t, y->t); why = w; }
            for (int j = 0; j < 8 && !why; j++) { if (!samew(x->r[j], y->r[j])) { sprintf(w, "call %d to %08X: r%d %08X / %08X", i, x->t, j + 3, x->r[j], y->r[j]); why = w; }
                else if (!samef(x->f[j], y->f[j])) { sprintf(w, "call %d to %08X: f%d %g / %g", i, x->t, j + 1, x->f[j], y->f[j]); why = w; } }
        }
        for (size_t i = 0; i < sizeof heap_a && !why && !a; i += 4) { uint32_t x, y; memcpy(&x, heap_o + i, 4); memcpy(&y, heap_a + i, 4); if (x != y && !samew(bswap32(x), bswap32(y)) && !nans(i)) { sprintf(w, "memory %05X: %08X / %08X", (unsigned)i - SL, bswap32(x), bswap32(y)); why = w; } }
        for (int i = 0; i < 32 && !why && !a; i++) if (i != 0 && (i < 5 || i > 12) && (i < 3 || i > 12 || pairs[k].r >> i & 1) && !samew(co.r[i], cn.r[i]) && !(i > 13 && cn.r[i] == start.r[i])) { sprintf(w, "r%d %08X / %08X", i, co.r[i], cn.r[i]); why = w; }
        for (int i = 1; i < 32 && !why && !a; i++) if (((i < 2 && pairs[k].f >> i & 1) || i > 13) && !samef(co.f[i].d, cn.f[i].d) && !(i > 13 && samef(cn.f[i].d, start.f[i].d))) { sprintf(w, "f%d %g / %g", i, co.f[i].d, cn.f[i].d); why = w; }
        if (why && ab_stray) { strays++; if (!strayed++) snprintf(first, sizeof first, "%s", why); why = 0; }
        if (!why && q == runs - 1 && strayed >= runs) { why = first; printf("all runs read stack not written: "); }
        if (why) { bad++; printf("%08X run %d: %s\n", pairs[k].addr, q, why); break; }
    }
    printf("%d functions, %d runs to the end, %d cut short, %d runs set aside, %d functions differ\n", npairs, done, cut, strays, bad);
    return bad != 0;
}
'''


# _savefpr_N, _restfpr_N, _savegpr_N, _restgpr_N: the new version has none
HELPERS = ((0x802DCCA8, "ab_sf"), (0x802DCCF4, "ab_rf"), (0x802DCD40, "ab_sg"), (0x802DCD8C, "ab_rg"))


def helper(m):
    a = int(m[1], 16)
    for base, name in HELPERS:
        if base <= a < base + 72 and a % 4 == 0:
            return f"{name}(c, {14 + (a - base) // 4})"
    return m[0]


def write(path, text):
    """Leave an unchanged file, and what was compiled from it, alone."""
    if not os.path.exists(path) or open(path, encoding="utf-8").read() != text:
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)
        for o in ("o.obj", "n.obj") if path.endswith(".h") else (os.path.basename(path)[0] + ".obj",):
            o = os.path.join(os.path.dirname(path), o)
            if os.path.exists(o):
                os.remove(o)


def mentions(d):
    """{function: (r bits, f bits)} its text or that of what it calls names."""
    cache = os.path.join(d, "ab_mentions.json")
    if os.path.exists(cache):
        return json.load(open(cache))
    own, calls = {}, {}
    for p in glob.glob(os.path.join(d, "ppc_recomp_*.c")):
        for m in re.finditer(r"^void f_([0-9A-F]{8})\(PPCContext.*?^}", open(p, encoding="utf-8").read(), re.M | re.S):
            b, r, f = m[0], 0, 0
            for x in re.findall(r"c->r\[(\d+)\]", b): r |= 1 << int(x)
            for x in re.findall(r"c->f\[(\d+)\]", b): f |= 1 << int(x)
            if re.search(r"indirect|hle_|g_[0-9A-F]{8}|RT_CALL|ppc_\w+\(c, .*\d", b): r = f = 0xFFFFFFFF
            own[m[1]] = [r, f]; calls[m[1]] = set(re.findall(r"\bf_([0-9A-F]{8})\(c\)", b))
    more = True
    while more:
        more = False
        for a, cs in calls.items():
            for c in cs:
                x = own.get(c, [0xFFFFFFFF] * 2)
                n = [own[a][0] | x[0], own[a][1] | x[1]]
                if n != own[a]: own[a] = n; more = True
    t = cache + str(os.getpid()); json.dump(own, open(t, "w")); os.replace(t, cache)
    return own


def by_hand(t, d):
    """The version with q_XXXXXXXX, in the terms of the one without: calls that
    leave the chunk put the parameters where the stand-in looks for them."""
    t = re.sub(r"^void f_\w+\(PPCContext \*k\).*\n", "", t, flags=re.M)      # the doors for C
    t = re.sub(r"^\s*\w+\(c, (o_\w+)\);", r"\t\1(c);", t, flags=re.M)       # hooks
    own = set(re.findall(r"^\w+ q_([0-9A-F]{8})\(", t, re.M))
    protos, outside = [], []
    for m in re.finditer(r"^(\w+) q_([0-9A-F]{8})\((.*)\);", open(os.path.join(d, "ppc_funcs.h"), encoding="utf-8").read(), re.M):
        if f"q_{m[2]}(" not in t:
            continue
        if m[2] in own:
            protos.append(f"static {m[1]} q_{m[2]}({m[3]});")
            continue
        s = "".join({"r": "c->r[%s] = r%s; ", "f": "c->f[%s].d = f%s; ", "p": "c->ps1[%s] = p%s; "}[x] % (n, n)
                    for x, n in re.findall(r"\b([rfp])(\d+)\b", m[3]))
        back = {"void": "", "uint32_t": "return c->r[3]; ", "double": "return c->f[1].d; ",
                "uint64_t": "return (uint64_t)c->r[4] << 32 | c->r[3]; ",
                "rt_pair": "{ rt_pair q = {c->f[1].d, c->ps1[1]}; return q; } "}[m[1]]
        outside.append(f"static {m[1]} q_{m[2]}({m[3]}) {{ {s}ab_ext(c, 0x{m[2]}u); {back}}}")
    t = re.sub(r"^(\w+ q_[0-9A-F]{8}\()", r"static \1", t, flags=re.M)
    t = re.sub(r"\bx_([0-9A-F]{8})\(RT_CTX(_AGAIN)?\)", r"f_\1(PPCContext *c)", t)
    t = re.sub(r"\bx_([0-9A-F]{8})\(RT_C\)", r"f_\1(c)", t)
    t = re.sub(r"\bx_([0-9A-F]{8})\b", r"f_\1", t)
    return "typedef struct { double a, b; } rt_pair;\n" + "\n".join(protos + outside) + "\n" + t


def main():
    old, new, work, chunk = sys.argv[1:5]
    runs = sys.argv[5] if len(sys.argv) > 5 else "6"
    work = os.path.join(work, "ab" + chunk)
    os.makedirs(work, exist_ok=True)
    texts, have = [], []
    for d in (old, new):
        t = open(os.path.join(d, f"ppc_recomp_{chunk}.c"), encoding="utf-8").read()
        if "RT_CTX" in t:
            t = by_hand(t, d)
        texts.append(t)
        have.append(set(re.findall(r"^void f_([0-9A-F]{8})\(", t, re.M)))
    names = sorted(have[0] & have[1])
    native = set(re.findall(r"^void (?!f_|x_)(\w+)\(PPCContext \*c\);",
                            open(os.path.join(new, "ppc_funcs.h"), encoding="utf-8").read(), re.M))
    for tag, t, h in zip("on", texts, have):
        t = re.sub(r"^\t/\*.*\n", "", t, flags=re.M)
        t = re.sub(r"^\s*\w+\(c, \(void \(\*\)\(PPCContext \*\)\)(g_\w+)\);", r"\t\1(c);", t, flags=re.M)
        t = re.sub(r"\bf_([0-9A-F]{8})\(c\)", helper, t)
        t = re.sub(r"\bhle_([sr])\w+gpr_(\d+)\(c\)", r"ab_\1g(c, \2)", t)
        t = re.sub(r"\bgoto (L_\w+);", r"{ AB_STEP goto \1; }", t)
        t = re.sub(r"\b(\w+)\(c\)", lambda m: "ab_ext(c, 1)" if m[1] in native else m[0], t)
        t = re.sub(r"\bf_([0-9A-F]{8})\(c\)", lambda m: f"{tag}_{m[1]}(c)" if m[1] in h else f"ab_ext(c, 0x{m[1]}u)", t)
        t = re.sub(r"\bf_([0-9A-F]{8})\(PPC", rf"{tag}_\1(PPC", t)
        protos = "".join(f"void {tag}_{n}(PPCContext *c);\n" for n in sorted(h))
        write(os.path.join(work, tag + ".c"), ('#include "ab_context.h"\nvoid ab_ext(PPCContext *c, uint32_t t);\n'
              'void ab_sf(PPCContext *c, int n); void ab_rf(PPCContext *c, int n); void ab_sg(PPCContext *c, int n); void ab_rg(PPCContext *c, int n);\n' + protos +
                    t.replace('#include "ppc_funcs.h"', "")))
    hdr = open("runtime/include/ppc_context.h", encoding="utf-8").read()
    # every loop loads, stores or polls sooner or later: count those
    hdr = hdr.replace("typedef struct PPCContext {", """extern int ab_steps; extern jmp_buf ab_out; extern uint8_t ab_shadow[]; extern int ab_stray;
#define AB_STEP if (--ab_steps < 0) longjmp(ab_out, 1);
#define AB_LD(a, n) { uint32_t a_ = (a); if (a_ >> 16 == 0x8170u) for (int i_ = 0; i_ < (n); i_++) if (!ab_shadow[(a_ + i_) & 0xFFFF]) ab_stray = 1; }
#define AB_ST(a, n) { uint32_t a_ = (a); if (a_ >> 16 == 0x8170u) for (int i_ = 0; i_ < (n); i_++) ab_shadow[(a_ + i_) & 0xFFFF] = 1; }
typedef struct PPCContext {""", 1)
    hdr = hdr.replace("RT_INLINE uint8_t *host_ptr(uint32_t a)\n{", "RT_INLINE uint8_t *host_ptr(uint32_t a) { AB_STEP")
    hdr = hdr.replace("RT_INLINE uint8_t *host_ptr_o(uint32_t b, int32_t o) {",
                      "RT_INLINE uint8_t *host_ptr_o(uint32_t b, int32_t o) { AB_STEP")
    n = [0]
    def mark(m):
        n[0] += 1
        o = "b + (uint32_t)o" if m[4] else "a"
        return f"{m[0]} AB_{m[2].upper()}({o}, {int(m[3]) // 8})"
    hdr = re.sub(r"(RT_INLINE \w+ (ld|st)(8|16|32|64)(_o)?\([^)]*\)\s*\{)", mark, hdr)
    assert n[0] == 16, n
    write(os.path.join(work, "ab_context.h"), hdr)
    reads = [l.split() for l in open(os.path.join(new, "ppc_reads.txt"))]
    said = mentions(old)
    asked, gives = {}, {}
    for l in map(str.split, open(os.path.join(new, "ppc_results.txt"))):
        asked[l[0]] = f"0x{l[1]}u, 0x{l[2]}u"
        gives[l[0]] = f"0x{l[3]}u, 0x{l[4]}u"
    reads = [(a, f"{int(r, 16) & said.get(a, (~0, ~0))[0]:X}", f"{int(fl, 16) & said.get(a, (~0, ~0))[1]:X}") for a, r, fl in reads]
    with open(os.path.join(work, "h.c"), "w", encoding="utf-8") as f:
        f.write(HARNESS + "".join(f"void o_{n}(PPCContext *c); void n_{n}(PPCContext *c);\n" for n in names) +
                "const pair_t pairs[] = {" + ",\n".join(f"{{0x{n}u, o_{n}, n_{n}, {asked.get(n, '~0u, ~0u')}}}" for n in names) +
                f"}}; const int npairs = {len(names)};\nconst reads_t reads[] = {{" +
                ",".join(f"{{0x{a}u,0x{r}u,0x{fl}u, {gives[a]}}}" for a, r, fl in reads) + f"}}; const int nreads = {len(reads)};\n")
    env = msvc_env()
    cl = ["cl", "/nologo", "/O1", "/Oi", "/w", "/bigobj", "/std:c11", "/D_CRT_SECURE_NO_WARNINGS", "/MP3",
          "/DRT_NO_TRACE", "/I.", "/I" + os.path.abspath("runtime/include"),
          *(t + (".obj" if os.path.exists(os.path.join(work, t + ".obj")) else ".c") for t in "on"), "h.c", "/Fe:ab.exe", "/link", "/STACK:67108864"]
    r = subprocess.run(cl, cwd=work, env=env, capture_output=True, text=True, shell=True)
    if r.returncode:
        sys.exit((r.stdout + r.stderr)[:3000])
    try:
        r = subprocess.run([os.path.join(work, "ab.exe"), runs], capture_output=True, text=True, timeout=100)
        print(f"chunk {chunk}\n" + r.stdout[-6000:], r.returncode)
    except subprocess.TimeoutExpired as e:
        print("timed out\n" + str(e.stdout)[-3000:])


if __name__ == "__main__":
    main()
