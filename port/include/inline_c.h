/*
 * PC replacement for the PsyQ <inline_c.h>: the gte_* register-level
 * macros. On the PS1 each one is a few coprocessor instructions; here each
 * calls the native geometry engine in psx.dll (port/src/psx/gte.c), which
 * keeps the same register state and fixed-point results.
 */
#ifndef PSX_INLINE_C_H
#define PSX_INLINE_C_H

#include "libgte.h"

PSX_DECLS_BEGIN

/* ---- register loads ------------------------------------------------- */
/* Registers by number, for code that moves them directly (mfc2, mtc2,
 * cfc2, ctc2 in hand-written MIPS). */
PSXAPI unsigned long psx_gte_mfc2(int r);
PSXAPI void psx_gte_mtc2(int r, unsigned long v);
PSXAPI unsigned long psx_gte_cfc2(int r);
PSXAPI void psx_gte_ctc2(int r, unsigned long v);
PSXAPI void psx_gte_ldv0(const void *v);
PSXAPI void psx_gte_ldv1(const void *v);
PSXAPI void psx_gte_ldv2(const void *v);
PSXAPI void psx_gte_ldv3(const void *v0, const void *v1, const void *v2);
PSXAPI void psx_gte_ldv3c(const void *v);
PSXAPI void psx_gte_ldv01(const void *v0, const void *v1);
PSXAPI void psx_gte_ldv01c(const void *v);
PSXAPI void psx_gte_llv0(const void *v);
PSXAPI void psx_gte_ldclmv(const void *m);
PSXAPI void psx_gte_ldsv(const void *v);
PSXAPI void psx_gte_ldlvl(const void *v);
PSXAPI void psx_gte_ldrgb(const void *c);
PSXAPI void psx_gte_ldrgb3(const void *c0, const void *c1, const void *c2);
PSXAPI void psx_gte_lddp(long p);
PSXAPI void psx_gte_ldsxy3(long sxy0, long sxy1, long sxy2);
PSXAPI void psx_gte_ldsz3(long z0, long z1, long z2);
PSXAPI void psx_gte_ldsz4(long z0, long z1, long z2, long z3);
PSXAPI void psx_gte_ldopv1(const void *v);
PSXAPI void psx_gte_ldopv2(const void *v);
PSXAPI void psx_gte_ldtr(long x, long y, long z);
PSXAPI void psx_gte_SetRotMatrix(const void *m);
PSXAPI void psx_gte_SetLightMatrix(const void *m);
PSXAPI void psx_gte_SetColorMatrix(const void *m);
PSXAPI void psx_gte_SetTransMatrix(const void *m);
PSXAPI void psx_gte_SetTransVector(const void *v);
PSXAPI void psx_gte_SetBackColor(long r, long g, long b);
PSXAPI void psx_gte_SetFarColor(long r, long g, long b);
PSXAPI void psx_gte_SetGeomOffset(long x, long y);
PSXAPI void psx_gte_SetGeomScreen(long h);
PSXAPI void psx_gte_SetDQA(long a);
PSXAPI void psx_gte_SetDQB(long b);

/* ---- register stores ------------------------------------------------ */
PSXAPI void psx_gte_stsxy(void *p);
PSXAPI void psx_gte_stsxy0(void *p);
PSXAPI void psx_gte_stsxy1(void *p);
PSXAPI void psx_gte_stsxy2(void *p);
PSXAPI void psx_gte_stsxy3(void *p0, void *p1, void *p2);
PSXAPI void psx_gte_stsxy3c(void *p);
PSXAPI void psx_gte_stsxy3_stride(void *prim, int first, int stride);
PSXAPI void psx_gte_stsxy01(void *a, void *b);
PSXAPI unsigned long psx_gte_cfc2(int r);
PSXAPI void psx_gte_stsz(void *p);
PSXAPI void psx_gte_stsz3(void *p0, void *p1, void *p2);
PSXAPI void psx_gte_stsz4(void *p0, void *p1, void *p2, void *p3);
PSXAPI void psx_gte_stsz3c(void *p);
PSXAPI void psx_gte_stsz4c(void *p);
PSXAPI void psx_gte_stotz(void *p);
PSXAPI void psx_gte_stopz(void *p);
PSXAPI void psx_gte_stdp(void *p);
PSXAPI void psx_gte_stflg(void *p);
PSXAPI void psx_gte_stsv(void *v);
PSXAPI void psx_gte_stlvnl(void *v);
PSXAPI void psx_gte_stlvl(void *v);
PSXAPI void psx_gte_stclmv(void *m);
PSXAPI void psx_gte_strgb(void *c);
PSXAPI void psx_gte_strgb3(void *c0, void *c1, void *c2);
PSXAPI void psx_gte_stir(void *p0, void *p1, void *p2);

/* ---- operations ----------------------------------------------------- */
PSXAPI void psx_gte_op(unsigned long cmd);

#define GTE_SF   (1 << 19)
#define GTE_LM   (1 << 10)
#define GTE_MX(n) ((n) << 17)
#define GTE_V(n)  ((n) << 15)
#define GTE_CV(n) ((n) << 13)

#define gte_ldv0(v)            psx_gte_ldv0(v)
#define gte_ldv1(v)            psx_gte_ldv1(v)
#define gte_ldv2(v)            psx_gte_ldv2(v)
#define gte_ldv3(v0, v1, v2)   psx_gte_ldv3(v0, v1, v2)
#define gte_ldv3c(v)           psx_gte_ldv3c(v)
#define gte_ldv01(v0, v1)      psx_gte_ldv01(v0, v1)
#define gte_ldv01c(v)          psx_gte_ldv01c(v)

#define gte_ldclmv(m)          psx_gte_ldclmv(m)
#define gte_ldsv(v)            psx_gte_ldsv(v)
#define gte_ldlvl(v)           psx_gte_ldlvl(v)
#define gte_ldrgb(c)           psx_gte_ldrgb(c)
#define gte_ldrgb3(a, b, c)    psx_gte_ldrgb3(a, b, c)
#define gte_lddp(p)            psx_gte_lddp((long)(p))
#define gte_ldsxy3(a, b, c)    psx_gte_ldsxy3((long)(a), (long)(b), (long)(c))
#define gte_ldsz3(a, b, c)     psx_gte_ldsz3((long)(a), (long)(b), (long)(c))
#define gte_ldsz4(a, b, c, d)  psx_gte_ldsz4((long)(a), (long)(b), (long)(c), (long)(d))
#define gte_ldopv1(v)          psx_gte_ldopv1(v)
#define gte_ldopv2(v)          psx_gte_ldopv2(v)
#define gte_ldtr(x, y, z)      psx_gte_ldtr((long)(x), (long)(y), (long)(z))
#define gte_SetRotMatrix(m)    psx_gte_SetRotMatrix(m)
#define gte_SetLightMatrix(m)  psx_gte_SetLightMatrix(m)
#define gte_SetColorMatrix(m)  psx_gte_SetColorMatrix(m)
#define gte_SetTransMatrix(m)  psx_gte_SetTransMatrix(m)
#define gte_SetTransVector(v)  psx_gte_SetTransVector(v)
#define gte_SetBackColor(r, g, b) psx_gte_SetBackColor(r, g, b)
#define gte_SetFarColor(r, g, b)  psx_gte_SetFarColor(r, g, b)
#define gte_SetGeomOffset(x, y)   psx_gte_SetGeomOffset(x, y)
#define gte_SetGeomScreen(h)      psx_gte_SetGeomScreen(h)

#define gte_stsxy(p)           psx_gte_stsxy(p)
#define gte_stsxy0(p)          psx_gte_stsxy0(p)
#define gte_stsxy1(p)          psx_gte_stsxy1(p)
#define gte_stsxy2(p)          psx_gte_stsxy2(p)
#define gte_stsxy3(a, b, c)    psx_gte_stsxy3(a, b, c)
#define gte_stsxy3c(p)         psx_gte_stsxy3c(p)
#define gte_stsxy3_f3(p)       psx_gte_stsxy3_stride(p, 8, 4)
#define gte_stsxy3_g3(p)       psx_gte_stsxy3_stride(p, 8, 8)
#define gte_stsxy3_ft3(p)      psx_gte_stsxy3_stride(p, 8, 8)
#define gte_stsxy3_gt3(p)      psx_gte_stsxy3_stride(p, 8, 12)
#define gte_stsxy3_f4(p)       psx_gte_stsxy3_stride(p, 8, 4)
#define gte_stsxy3_g4(p)       psx_gte_stsxy3_stride(p, 8, 8)
#define gte_stsxy3_ft4(p)      psx_gte_stsxy3_stride(p, 8, 8)
#define gte_stsxy3_gt4(p)      psx_gte_stsxy3_stride(p, 8, 12)
#define gte_stsxy01(a, b)      psx_gte_stsxy01(a, b)
#define gte_ReadGeomScreen(p)  (*(long *)(p) = (long)psx_gte_cfc2(26))
#define gte_ReadGeomOffset(x, y) \
    (*(long *)(x) = (long)psx_gte_cfc2(24) >> 16, *(long *)(y) = (long)psx_gte_cfc2(25) >> 16)
#define gte_stsz(p)            psx_gte_stsz(p)
#define gte_stsz3(a, b, c)     psx_gte_stsz3(a, b, c)
#define gte_stsz4(a, b, c, d)  psx_gte_stsz4(a, b, c, d)
#define gte_stsz3c(p)          psx_gte_stsz3c(p)
#define gte_stsz4c(p)          psx_gte_stsz4c(p)
#define gte_stotz(p)           psx_gte_stotz(p)
#define gte_stopz(p)           psx_gte_stopz(p)
#define gte_stdp(p)            psx_gte_stdp(p)
#define gte_stflg(p)           psx_gte_stflg(p)
#define gte_stsv(v)            psx_gte_stsv(v)
#define gte_stlvnl(v)          psx_gte_stlvnl(v)
#define gte_stlvl(v)           psx_gte_stlvl(v)
#define gte_stclmv(m)          psx_gte_stclmv(m)
#define gte_strgb(c)           psx_gte_strgb(c)
#define gte_strgb3(a, b, c)    psx_gte_strgb3(a, b, c)
#define gte_stir(a, b, c)      psx_gte_stir(a, b, c)

/* Commands: the opcode word of each GTE instruction. */
#define gte_rtps()    psx_gte_op(0x0180001)
#define gte_rtpt()    psx_gte_op(0x0280030)
#define gte_nclip()   psx_gte_op(0x1400006)
#define gte_op0()     psx_gte_op(0x170000C)
#define gte_op12()    psx_gte_op(0x178000C)
#define gte_dpcs()    psx_gte_op(0x0780010)
#define gte_dpct()    psx_gte_op(0x0F8002A)
#define gte_intpl()   psx_gte_op(0x0980011)
#define gte_sqr0()    psx_gte_op(0x0A00428)
#define gte_sqr12()   psx_gte_op(0x0A80428)
#define gte_ncs()     psx_gte_op(0x0C8041E)
#define gte_nct()     psx_gte_op(0x0D80420)
#define gte_nccs()    psx_gte_op(0x108041B)
#define gte_ncct()    psx_gte_op(0x118043F)
#define gte_ncds()    psx_gte_op(0x0E80413)
#define gte_ncdt()    psx_gte_op(0x0F80416)
#define gte_cc()      psx_gte_op(0x138041C)
#define gte_cdp()     psx_gte_op(0x1280414)
#define gte_dcpl()    psx_gte_op(0x0680029)
#define gte_avsz3()   psx_gte_op(0x158002D)
#define gte_avsz4()   psx_gte_op(0x168002E)
#define gte_gpf0()    psx_gte_op(0x190003D)
#define gte_gpf12()   psx_gte_op(0x198003D)
#define gte_gpl0()    psx_gte_op(0x1A0003E)
#define gte_gpl12()   psx_gte_op(0x1A8003E)
#define gte_rtv0()    psx_gte_op(0x0486012)
#define gte_rtv1()    psx_gte_op(0x048E012)
#define gte_rtv2()    psx_gte_op(0x0496012)
#define gte_rtir()    psx_gte_op(0x049E012)
#define gte_rtir_sf0() psx_gte_op(0x041E012)
#define gte_rtv0tr()  psx_gte_op(0x0480012)
#define gte_rtv1tr()  psx_gte_op(0x0488012)
#define gte_rtv2tr()  psx_gte_op(0x0490012)
#define gte_rtirtr()  psx_gte_op(0x0498012)
#define gte_rtv0bk()  psx_gte_op(0x0482012)
#define gte_ll()      psx_gte_op(0x04A6412)
#define gte_llv0()    psx_gte_op(0x04A6012)
#define gte_llv0bk()  psx_gte_op(0x04A2012)
#define gte_llir()    psx_gte_op(0x04BE012)
#define gte_lc()      psx_gte_op(0x04DA412)
#define gte_lcir()    psx_gte_op(0x04DE012)
#define gte_lcv0()    psx_gte_op(0x04C6012)
#define gte_lcv0bk()  psx_gte_op(0x04C2012)
#define gte_mvmva(sf, mx, v, cv, lm) \
    psx_gte_op(0x0400012 | ((sf) << 19) | ((mx) << 17) | ((v) << 15) | ((cv) << 13) | ((lm) << 10))

/* gtemac.h-style compound macros. */
#define gte_RotTransPers(r1, r2, r3, r4, r5) \
    (gte_ldv0(r1), gte_rtps(), gte_stsxy(r2), gte_stdp(r3), gte_stflg(r4), gte_stsz(r5))
#define gte_DpqColor(r1, r2, r3) (gte_ldrgb(r1), gte_lddp(r2), gte_dpcs(), gte_strgb(r3))
#define gte_NormalClip(r1, r2, r3, r4) (gte_ldsxy3(r1, r2, r3), gte_nclip(), gte_stopz(r4))
#define gte_AverageZ3(r1, r2, r3, r4) (gte_ldsz3(r1, r2, r3), gte_avsz3(), gte_stotz(r4))
#define gte_AverageZ4(r1, r2, r3, r4, r5) (gte_ldsz4(r1, r2, r3, r4), gte_avsz4(), gte_stotz(r5))

PSX_DECLS_END

#endif /* PSX_INLINE_C_H */
