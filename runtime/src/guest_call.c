/* Calls through a pointer, and the way from C into recompiled code. */
#define RT_GUEST_CODE                      /* rt_call() is part of it: see RT_CTX in ppc_context.h */
#include "ppc_context.h"

extern const ppc_func_entry_t g_ppc_funcs[];
extern const uint32_t g_ppc_func_count;
void rt_no_function(PPCContext *k, uint32_t target);   /* cpu.c */

/* indirect calls (virtual functions, function pointers) hit a small cache, two
 * entries to a set, before the binary search over ~39,000 functions. Functions
 * start at multiples of 16: indexed by addr >> 2, as it was, three quarters of
 * the entries stayed empty and half of a frame's functions threw each other
 * out, each time for 16 steps through memory no cache holds. */
#define CALL_CACHE 4096
static struct { uint32_t addr; ppc_func_t fn; } s_call_cache[CALL_CACHE];

static ppc_func_t search_function(uint32_t addr);

RT_INLINE ppc_func_t find(uint32_t addr)
{
    uint32_t h = (addr >> 4 ^ addr >> 15) & (CALL_CACHE - 1);
    if (s_call_cache[h].addr == addr && s_call_cache[h].fn)
        return s_call_cache[h].fn;
    ppc_func_t fn = s_call_cache[h ^ 1].addr == addr ? s_call_cache[h ^ 1].fn : NULL;
    if (fn)
        return fn;
    fn = search_function(addr);
    if (fn) {
        if (s_call_cache[h].fn)            /* the newest in front */
            s_call_cache[h ^ 1] = s_call_cache[h];
        s_call_cache[h].addr = addr;
        s_call_cache[h].fn = fn;
    }
    return fn;
}

static ppc_func_t search_function(uint32_t addr)
{
    uint32_t lo = 0, hi = g_ppc_func_count;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        uint32_t a = g_ppc_funcs[mid].addr;
        if (a == addr)
            return g_ppc_funcs[mid].fn;
        if (a < addr)
            lo = mid + 1;
        else
            hi = mid;
    }
    return NULL;
}

ppc_func_t lookup_function(uint32_t addr)
{
    return find(addr);
}

#ifdef RT_CTX_REG
#undef ppc_call_indirect

/* C keeps its own r9 */
__attribute__((naked)) void rt_enter(PPCContext *k, ppc_func_t fn)
{
    __asm__("push {r9, lr}\n\tmov r9, r0\n\tblx r1\n\tpop {r9, pc}");
}

void rt_call(uint32_t target)
{
    ppc_func_t fn = find(target);
    if (!fn)
        rt_no_function(c, target);
    fn();
}
#endif

void ppc_call_indirect(PPCContext *k, uint32_t target)
{
    ppc_func_t fn = find(target);
    if (!fn)
        rt_no_function(k, target);
    RT_ENTER(k, fn);
}
