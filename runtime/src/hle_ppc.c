/* The compiler's register save and restore helpers, flattened.
 *
 * _savegpr_N stores r[N]..r31 below r11 and _restgpr_N loads them back; the
 * float pair does the same for f[N]..f31. Between them they are the most
 * called code in the game: 5504 call sites in the generated source, and the
 * entry profile puts _savegpr_27 ahead of every other guest function by a
 * wide margin.
 *
 * In the game they are one fall-through chain -- _savegpr_14 stores r14 and
 * falls into _savegpr_15, and so on -- and every step of that chain is a
 * separate entry point, so the recompiler has to emit each as its own C
 * function that tail-calls the next. Entering _savegpr_14 therefore costs
 * fourteen C calls. It also costs fourteen g_membias lookups: host_ptr_o is
 * written so that several accesses off one base share a single page lookup,
 * but the compiler can only do that within a function, and here each link of
 * the chain is a function of its own.
 *
 * Flat, that is one call and one lookup for the whole run. The semantics are
 * exactly the chain's, so this is the same work with the scaffolding removed.
 *
 * r11 is the frame pointer the caller set up and none of these touch it, so
 * there is no state to write back beyond the registers and memory below.
 */
#include "runtime.h"

/* rN sits at r11 - (32 - N) * 4, so the run starts at the lowest-numbered
 * register and climbs to r31 at -4. The fprs are the same with a stride of
 * eight: fN at r11 - (32 - N) * 8. */
#define GPR_OFF(n) (-4 * (int32_t)(32 - (n)))
#define FPR_OFF(n) (-8 * (int32_t)(32 - (n)))

#define SAVEGPR(n)                                                      \
    void hle_savegpr_##n(PPCContext *c)                                 \
    {                                                                   \
        uint8_t *p = host_ptr_o(c->r[11], GPR_OFF(n));                  \
        for (int i = (n); i < 32; i++, p += 4)                          \
            WR(uint32_t, p, bswap32(c->r[i]));                          \
    }

#define RESTGPR(n)                                                      \
    void hle_restgpr_##n(PPCContext *c)                                 \
    {                                                                   \
        const uint8_t *p = host_ptr_o(c->r[11], GPR_OFF(n));            \
        for (int i = (n); i < 32; i++, p += 4)                          \
            c->r[i] = bswap32(RD(uint32_t, p));                         \
    }

#define SAVEFPR(n)                                                      \
    void hle_savefpr_##n(PPCContext *c)                                 \
    {                                                                   \
        uint8_t *p = host_ptr_o(c->r[11], FPR_OFF(n));                  \
        for (int i = (n); i < 32; i++, p += 8)                          \
            WR(uint64_t, p, bswap64(c->f[i].u));                        \
    }

#define RESTFPR(n)                                                      \
    void hle_restfpr_##n(PPCContext *c)                                 \
    {                                                                   \
        const uint8_t *p = host_ptr_o(c->r[11], FPR_OFF(n));            \
        for (int i = (n); i < 32; i++, p += 8)                          \
            c->f[i].u = bswap64(RD(uint64_t, p));                       \
    }

#define BOTH_GPR(n) SAVEGPR(n) RESTGPR(n)

BOTH_GPR(14) BOTH_GPR(15) BOTH_GPR(16) BOTH_GPR(17) BOTH_GPR(18)
BOTH_GPR(19) BOTH_GPR(20) BOTH_GPR(21) BOTH_GPR(22) BOTH_GPR(23)
BOTH_GPR(24) BOTH_GPR(25) BOTH_GPR(26) BOTH_GPR(27)

/* Only 23 and 28 are reached as entry points; the rest of the float chain is
 * interior code that nothing calls directly. */
SAVEFPR(23) RESTFPR(23)
SAVEFPR(28) RESTFPR(28)
