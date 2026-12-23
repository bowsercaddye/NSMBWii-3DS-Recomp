/* Native versions of the two SDK calls every material and every immediate
 * primitive goes through. */
#include "runtime.h"
#include "ppc_funcs.h"

void gx_fifo_write_block(const uint8_t *b, uint32_t n);

#define GXDATA(c)  ld32((c)->r[2] - 20216u)      /* __GXData */
#define GX_FLUSHED 2                             /* u16: 0 once a texture was loaded */
#define GX_DIRTY   1532

RT_INLINE void put_bp(uint8_t *p, uint32_t v)
{
    p[0] = 0x61;
    p[1] = (uint8_t)(v >> 24);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 8);
    p[4] = (uint8_t)v;
}

/* GXLoadTexObjPreLoaded(obj, region, map) */
void hle_GXLoadTexObjPreLoaded(PPCContext *c)
{
    static const uint8_t from[6] = {0, 4, 8, 0, 4, 12};     /* 3 and 4 from the region */
    uint32_t obj = c->r[3], region = c->r[4], map = c->r[5], ids = c->r[13] - 0x60C0u + map;
    uint8_t b[30];
    for (uint32_t i = 0; i < 6; i++) {
        uint32_t at = (i == 3 || i == 4 ? region : obj) + from[i];
        uint32_t v = (uint32_t)ld8(ids + i * 8) << 24 | (ld32(at) & 0x00FFFFFFu);   /* register number */
        st32(at, v);
        put_bp(b + i * 5, v);
    }
    gx_fifo_write_block(b, 30);
    uint32_t gx = GXDATA(c);
    if (!(ld8(obj + 31) & 2)) {                             /* palette texture */
        uint32_t lr = c->lr;
        c->r[3] = ld32(obj + 24);
        c->lr = 0x801C7444u;
        ppc_call_indirect(c, ld32(gx + 1308));              /* the TLUT region callback */
        c->lr = lr;
        uint32_t tlut = c->r[3];
        uint32_t v = (uint32_t)ld8(ids + 6 * 8) << 24 | (ld32(tlut + 4) & 0x00FFFFFFu);
        st32(tlut + 4, v);
        put_bp(b, v);
        gx_fifo_write_block(b, 5);
    }
    st32(gx + map * 4 + 1380, ld32(obj + 8));
    st32(gx + map * 4 + 1412, ld32(obj));
    st32(gx + GX_DIRTY, ld32(gx + GX_DIRTY) | 1);
    st16(gx + GX_FLUSHED, 0);
}

/* GXBegin(type, format, count). The original also sends a primitive of zeros
 * whenever a texture was loaded since the last one, to flush the console's
 * pipeline. It has no pixels and there is no such pipeline here: only its
 * bookkeeping is kept. */
void hle_GXBegin(PPCContext *c)
{
    uint32_t type = c->r[3], fmt = c->r[4], count = c->r[5], gx = GXDATA(c);
    if (ld32(gx + GX_DIRTY)) {
        uint32_t lr = c->lr;
        c->lr = 0x801C55ACu;
        f_801C52F0(c);                                      /* __GXSetDirtyState */
        c->lr = lr;
    }
    if (!ld32(gx))
        st16(gx + GX_FLUSHED, 1);
    uint8_t b[3] = {(uint8_t)(type | fmt), (uint8_t)(count >> 8), (uint8_t)count};
    gx_fifo_write_block(b, 3);
}
