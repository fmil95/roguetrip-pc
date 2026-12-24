/*
 * PC replacement for the PsyQ <libgpu.h>.
 *
 * The primitive structures keep their PS1 layout and sizes, because the
 * game embeds them in its own structures and buffers. Only the meaning of
 * the 24-bit link in P_TAG changes: on the PS1 it is the low 24 bits of a
 * RAM address; here it is an offset in words (4 bytes) from psx_prim_base,
 * the start of the running overlay's image, where every ordering table and
 * primitive lives, up to 64 MB of it. The length byte is kept as the game sets it.
 */
#ifndef PSX_LIBGPU_H
#define PSX_LIBGPU_H

#include <sys/types.h>
#include "psxapi.h"

PSX_DECLS_BEGIN

/* ---- basic types ---------------------------------------------------- */

typedef struct
{
    short x, y;
    short w, h;
} RECT;

typedef struct
{
    int x, y;
    int w, h;
} RECT32;

typedef struct
{
    u_long tag;
    u_long code[15];
} DR_ENV;

typedef struct
{
    RECT clip;
    short ofs[2];
    RECT tw;
    u_short tpage;
    u_char dtd;
    u_char dfe;
    u_char isbg;
    u_char r0, g0, b0;
    DR_ENV dr_env;
} DRAWENV;

typedef struct
{
    RECT disp;
    RECT screen;
    u_char isinter;
    u_char isrgb24;
    u_char pad0, pad1;
} DISPENV;

/* ---- primitive header ----------------------------------------------- */

typedef struct
{
    unsigned addr : 24;
    unsigned len : 8;
    u_char r0, g0, b0, code;
} P_TAG;

typedef struct
{
    u_char r0, g0, b0, code;
} P_CODE;

/* ---- polygons ------------------------------------------------------- */

typedef struct
{
    u_long tag;
    u_char r0, g0, b0, code;
    short x0, y0;
    short x1, y1;
    short x2, y2;
} POLY_F3;

typedef struct
{
    u_long tag;
    u_char r0, g0, b0, code;
    short x0, y0;
    short x1, y1;
    short x2, y2;
    short x3, y3;
} POLY_F4;

typedef struct
{
    u_long tag;
    u_char r0, g0, b0, code;
    short x0, y0;
    u_char u0, v0;
    u_short clut;
    short x1, y1;
    u_char u1, v1;
    u_short tpage;
    short x2, y2;
    u_char u2, v2;
    u_short pad1;
} POLY_FT3;

typedef struct
{
    u_long tag;
    u_char r0, g0, b0, code;
    short x0, y0;
    u_char u0, v0;
    u_short clut;
    short x1, y1;
    u_char u1, v1;
    u_short tpage;
    short x2, y2;
    u_char u2, v2;
    u_short pad1;
    short x3, y3;
    u_char u3, v3;
    u_short pad2;
} POLY_FT4;

typedef struct
{
    u_long tag;
    u_char r0, g0, b0, code;
    short x0, y0;
    u_char r1, g1, b1, pad1;
    short x1, y1;
    u_char r2, g2, b2, pad2;
    short x2, y2;
} POLY_G3;

typedef struct
{
    u_long tag;
    u_char r0, g0, b0, code;
    short x0, y0;
    u_char r1, g1, b1, pad1;
    short x1, y1;
    u_char r2, g2, b2, pad2;
    short x2, y2;
    u_char r3, g3, b3, pad3;
    short x3, y3;
} POLY_G4;

typedef struct
{
    u_long tag;
    u_char r0, g0, b0, code;
    short x0, y0;
    u_char u0, v0;
    u_short clut;
    u_char r1, g1, b1, p1;
    short x1, y1;
    u_char u1, v1;
    u_short tpage;
    u_char r2, g2, b2, p2;
    short x2, y2;
    u_char u2, v2;
    u_short pad2;
} POLY_GT3;

typedef struct
{
    u_long tag;
    u_char r0, g0, b0, code;
    short x0, y0;
    u_char u0, v0;
    u_short clut;
    u_char r1, g1, b1, p1;
    short x1, y1;
    u_char u1, v1;
    u_short tpage;
    u_char r2, g2, b2, p2;
    short x2, y2;
    u_char u2, v2;
    u_short pad2;
    u_char r3, g3, b3, p3;
    short x3, y3;
    u_char u3, v3;
    u_short pad3;
} POLY_GT4;

/* ---- lines ---------------------------------------------------------- */

typedef struct
{
    u_long tag;
    u_char r0, g0, b0, code;
    short x0, y0;
    short x1, y1;
} LINE_F2;

typedef struct
{
    u_long tag;
    u_char r0, g0, b0, code;
    short x0, y0;
    u_char r1, g1, b1, p1;
    short x1, y1;
} LINE_G2;

typedef struct
{
    u_long tag;
    u_char r0, g0, b0, code;
    short x0, y0;
    short x1, y1;
    short x2, y2;
    u_long pad;
} LINE_F3;

typedef struct
{
    u_long tag;
    u_char r0, g0, b0, code;
    short x0, y0;
    u_char r1, g1, b1, p1;
    short x1, y1;
    u_char r2, g2, b2, p2;
    short x2, y2;
    u_long pad;
} LINE_G3;

typedef struct
{
    u_long tag;
    u_char r0, g0, b0, code;
    short x0, y0;
    short x1, y1;
    short x2, y2;
    short x3, y3;
    u_long pad;
} LINE_F4;

typedef struct
{
    u_long tag;
    u_char r0, g0, b0, code;
    short x0, y0;
    u_char r1, g1, b1, p1;
    short x1, y1;
    u_char r2, g2, b2, p2;
    short x2, y2;
    u_char r3, g3, b3, p3;
    short x3, y3;
    u_long pad;
} LINE_G4;

/* ---- sprites and tiles ---------------------------------------------- */

typedef struct
{
    u_long tag;
    u_char r0, g0, b0, code;
    short x0, y0;
    u_char u0, v0;
    u_short clut;
    short w, h;
} SPRT;

typedef struct
{
    u_long tag;
    u_char r0, g0, b0, code;
    short x0, y0;
    u_char u0, v0;
    u_short clut;
} SPRT_16;

typedef SPRT_16 SPRT_8;

typedef struct
{
    u_long tag;
    u_char r0, g0, b0, code;
    short x0, y0;
    short w, h;
} TILE;

typedef struct
{
    u_long tag;
    u_char r0, g0, b0, code;
    short x0, y0;
} TILE_16;

typedef TILE_16 TILE_8;
typedef TILE_16 TILE_1;

/* ---- drawing-environment packets ------------------------------------ */

typedef struct
{
    u_long tag;
    u_long code[2];
} DR_MODE;

typedef struct
{
    u_long tag;
    u_long code[1];
} DR_TPAGE;

typedef struct
{
    u_long tag;
    u_long code[2];
} DR_TWIN;

typedef struct
{
    u_long tag;
    u_long code[2];
} DR_AREA;

typedef struct
{
    u_long tag;
    u_long code[2];
} DR_OFFSET;

typedef struct
{
    u_long tag;
    u_long code[5];
} DR_MOVE;

typedef struct
{
    u_long tag;
    u_long code[3];
    u_long p[13];
} DR_LOAD;

typedef struct
{
    u_long tag;
    u_long code[2];
} DR_PRIO;

/* ---- TIM images ----------------------------------------------------- */

typedef struct
{
    u_long mode;
    RECT *crect;
    u_long *caddr;
    RECT *prect;
    u_long *paddr;
} TIM_IMAGE;

/* ---- primitive helpers ---------------------------------------------- */

/* Start of the running overlay's image; links are offsets from it. */
#ifdef PSX_BUILDING_DLL
extern __declspec(dllexport) u_char *psx_prim_base;
#else
extern __declspec(dllimport) u_char *psx_prim_base;
#endif

#define PSX_PRIM_END 0xffffff
#define psx_link(p) ((u_long)((u_char *)(p) - psx_prim_base) >> 2 & 0xffffff)

#define setVector(v, _x, _y, _z) (v)->vx = _x, (v)->vy = _y, (v)->vz = _z
#define setRECT(r, _x, _y, _w, _h) (r)->x = (_x), (r)->y = (_y), (r)->w = (_w), (r)->h = (_h)

#define setTPage(p, tp, abr, x, y) ((p)->tpage = getTPage(tp, abr, x, y))
#define setClut(p, x, y) ((p)->clut = getClut(x, y))

#define setRGB0(p, _r0, _g0, _b0) (p)->r0 = _r0, (p)->g0 = _g0, (p)->b0 = _b0
#define setRGB1(p, _r1, _g1, _b1) (p)->r1 = _r1, (p)->g1 = _g1, (p)->b1 = _b1
#define setRGB2(p, _r2, _g2, _b2) (p)->r2 = _r2, (p)->g2 = _g2, (p)->b2 = _b2
#define setRGB3(p, _r3, _g3, _b3) (p)->r3 = _r3, (p)->g3 = _g3, (p)->b3 = _b3

#define setXY0(p, _x0, _y0) (p)->x0 = (_x0), (p)->y0 = (_y0)
#define setXY2(p, _x0, _y0, _x1, _y1) (p)->x0 = (_x0), (p)->y0 = (_y0), (p)->x1 = (_x1), (p)->y1 = (_y1)
#define setXY3(p, _x0, _y0, _x1, _y1, _x2, _y2) \
    (p)->x0 = (_x0), (p)->y0 = (_y0), (p)->x1 = (_x1), (p)->y1 = (_y1), (p)->x2 = (_x2), (p)->y2 = (_y2)
#define setXY4(p, _x0, _y0, _x1, _y1, _x2, _y2, _x3, _y3)                                                   \
    (p)->x0 = (_x0), (p)->y0 = (_y0), (p)->x1 = (_x1), (p)->y1 = (_y1), (p)->x2 = (_x2), (p)->y2 = (_y2), \
    (p)->x3 = (_x3), (p)->y3 = (_y3)
#define setXYWH(p, _x0, _y0, _w, _h)                                                                  \
    (p)->x0 = (_x0), (p)->y0 = (_y0), (p)->x1 = (_x0) + (_w), (p)->y1 = (_y0), (p)->x2 = (_x0),      \
    (p)->y2 = (_y0) + (_h), (p)->x3 = (_x0) + (_w), (p)->y3 = (_y0) + (_h)
#define setWH(p, _w, _h) (p)->w = _w, (p)->h = _h

#define setUV0(p, _u0, _v0) (p)->u0 = (_u0), (p)->v0 = (_v0)
#define setUV3(p, _u0, _v0, _u1, _v1, _u2, _v2) \
    (p)->u0 = (_u0), (p)->v0 = (_v0), (p)->u1 = (_u1), (p)->v1 = (_v1), (p)->u2 = (_u2), (p)->v2 = (_v2)
#define setUV4(p, _u0, _v0, _u1, _v1, _u2, _v2, _u3, _v3)                                                   \
    (p)->u0 = (_u0), (p)->v0 = (_v0), (p)->u1 = (_u1), (p)->v1 = (_v1), (p)->u2 = (_u2), (p)->v2 = (_v2), \
    (p)->u3 = (_u3), (p)->v3 = (_v3)
#define setUVWH(p, _u0, _v0, _w, _h)                                                                  \
    (p)->u0 = (_u0), (p)->v0 = (_v0), (p)->u1 = (_u0) + (_w), (p)->v1 = (_v0), (p)->u2 = (_u0),      \
    (p)->v2 = (_v0) + (_h), (p)->u3 = (_u0) + (_w), (p)->v3 = (_v0) + (_h)

#define setlen(p, _len) (((P_TAG *)(p))->len = (u_char)(_len))
#define setaddr(p, _addr) (((P_TAG *)(p))->addr = psx_link(_addr))
#define setcode(p, _code) (((P_TAG *)(p))->code = (u_char)(_code))
#define getlen(p) (u_char)(((P_TAG *)(p))->len)
#define getcode(p) (u_char)(((P_TAG *)(p))->code)
#define getaddr(p) (u_long)(((P_TAG *)(p))->addr)

#define nextPrim(p) (void *)(psx_prim_base + ((P_TAG *)(p))->addr * 4)
#define isendprim(p) ((((P_TAG *)(p))->addr) == PSX_PRIM_END)

/* The link of `ot` is already an offset, so it is copied as it is. */
#define addPrim(ot, p) (((P_TAG *)(p))->addr = getaddr(ot)), setaddr(ot, p)
#define addPrims(ot, p0, p1) (((P_TAG *)(p1))->addr = getaddr(ot)), setaddr(ot, p0)
#define catPrim(p0, p1) setaddr(p0, p1)
#define termPrim(p) (((P_TAG *)(p))->addr = PSX_PRIM_END)

#define setSemiTrans(p, abe) ((abe) ? setcode(p, getcode(p) | 0x02) : setcode(p, getcode(p) & ~0x02))
#define setShadeTex(p, tge) ((tge) ? setcode(p, getcode(p) | 0x01) : setcode(p, getcode(p) & ~0x01))

#define getTPage(tp, abr, x, y) \
    ((((tp) & 0x3) << 7) | (((abr) & 0x3) << 5) | (((y) & 0x100) >> 4) | (((x) & 0x3ff) >> 6) | (((y) & 0x200) << 2))
#define getClut(x, y) (((y) << 6) | (((x) >> 4) & 0x3f))

#define dumpTPage(tpage)
#define dumpClut(clut)

#define _get_mode(dfe, dtd, tpage) \
    ((0xe1000000) | ((dtd) ? 0x0200 : 0) | ((dfe) ? 0x0400 : 0) | ((tpage) & 0x9ff))
#define setDrawTPage(p, dfe, dtd, tpage) setlen(p, 1), ((u_long *)(p))[1] = _get_mode(dfe, dtd, tpage)

#define setPolyF3(p) setlen(p, 4), setcode(p, 0x20)
#define setPolyFT3(p) setlen(p, 7), setcode(p, 0x24)
#define setPolyG3(p) setlen(p, 6), setcode(p, 0x30)
#define setPolyGT3(p) setlen(p, 9), setcode(p, 0x34)
#define setPolyF4(p) setlen(p, 5), setcode(p, 0x28)
#define setPolyFT4(p) setlen(p, 9), setcode(p, 0x2c)
#define setPolyG4(p) setlen(p, 8), setcode(p, 0x38)
#define setPolyGT4(p) setlen(p, 12), setcode(p, 0x3c)

#define setSprt8(p) setlen(p, 3), setcode(p, 0x74)
#define setSprt16(p) setlen(p, 3), setcode(p, 0x7c)
#define setSprt(p) setlen(p, 4), setcode(p, 0x64)

#define setTile1(p) setlen(p, 2), setcode(p, 0x68)
#define setTile8(p) setlen(p, 2), setcode(p, 0x70)
#define setTile16(p) setlen(p, 2), setcode(p, 0x78)
#define setTile(p) setlen(p, 3), setcode(p, 0x60)
#define setLineF2(p) setlen(p, 3), setcode(p, 0x40)
#define setLineG2(p) setlen(p, 4), setcode(p, 0x50)
#define setLineF3(p) setlen(p, 5), setcode(p, 0x48), (p)->pad = 0x55555555
#define setLineG3(p) setlen(p, 7), setcode(p, 0x58), (p)->pad = 0x55555555
#define setLineF4(p) setlen(p, 6), setcode(p, 0x4c), (p)->pad = 0x55555555
#define setLineG4(p) setlen(p, 9), setcode(p, 0x5c), (p)->pad = 0x55555555

/* ---- functions ------------------------------------------------------ */

PSXAPI int ResetGraph(int mode);
PSXAPI int SetGraphDebug(int level);
PSXAPI int SetGraphQueue(int mode);
PSXAPI int GetGraphDebug(void);
PSXAPI u_long *FntFlush(int id);
PSXAPI u_long DrawSyncCallback(void (*func)(PSX_ANYARGS));
PSXAPI void SetDispMask(int mask);
PSXAPI int DrawSync(int mode);

PSXAPI int ClearImage(RECT *rect, u_char r, u_char g, u_char b);
PSXAPI int ClearImage2(RECT *rect, u_char r, u_char g, u_char b);
PSXAPI int LoadImage(RECT *rect, u_long *p);
PSXAPI int StoreImage(RECT *rect, u_long *p);
PSXAPI int MoveImage(RECT *rect, int x, int y);

PSXAPI u_long *ClearOTag(u_long *ot, int n);
PSXAPI u_long *ClearOTagR(u_long *ot, int n);
PSXAPI void DrawPrim(void *p);
PSXAPI void DrawOTag(u_long *p);
PSXAPI void DrawOTagEnv(u_long *p, DRAWENV *env);

PSXAPI DRAWENV *PutDrawEnv(DRAWENV *env);
PSXAPI DRAWENV *GetDrawEnv(DRAWENV *env);
PSXAPI DISPENV *PutDispEnv(DISPENV *env);
PSXAPI DISPENV *GetDispEnv(DISPENV *env);
PSXAPI DRAWENV *SetDefDrawEnv(DRAWENV *env, int x, int y, int w, int h);
PSXAPI DISPENV *SetDefDispEnv(DISPENV *env, int x, int y, int w, int h);

PSXAPI u_short GetTPage(int tp, int abr, int x, int y);
PSXAPI u_short GetClut(int x, int y);
PSXAPI u_short LoadTPage(u_long *pix, int tp, int abr, int x, int y, int w, int h);
PSXAPI u_short LoadClut(u_long *clut, int x, int y);
PSXAPI u_short LoadClut2(u_long *clut, int x, int y);

PSXAPI void SetDrawMode(DR_MODE *p, int dfe, int dtd, int tpage, RECT *tw);
PSXAPI void SetDrawTPage(DR_TPAGE *p, int dfe, int dtd, int tpage);
PSXAPI void SetDrawArea(DR_AREA *p, RECT *r);
PSXAPI void SetPriority(DR_PRIO *p, int pbc, int pbw);
PSXAPI void SetDrawOffset(DR_OFFSET *p, u_short *ofs);
PSXAPI void SetTexWindow(DR_TWIN *p, RECT *tw);
PSXAPI void SetDrawMove(DR_MOVE *p, RECT *rect, int x, int y);

PSXAPI void SetPolyF3(POLY_F3 *p);
PSXAPI void SetPolyFT3(POLY_FT3 *p);
PSXAPI void SetPolyG3(POLY_G3 *p);
PSXAPI void SetPolyGT3(POLY_GT3 *p);
PSXAPI void SetPolyF4(POLY_F4 *p);
PSXAPI void SetPolyFT4(POLY_FT4 *p);
PSXAPI void SetPolyG4(POLY_G4 *p);
PSXAPI void SetPolyGT4(POLY_GT4 *p);
PSXAPI void SetSprt(SPRT *p);
PSXAPI void SetSprt8(SPRT_8 *p);
PSXAPI void SetSprt16(SPRT_16 *p);
PSXAPI void SetTile(TILE *p);
PSXAPI void SetTile1(TILE_1 *p);
PSXAPI void SetTile8(TILE_8 *p);
PSXAPI void SetTile16(TILE_16 *p);
PSXAPI void SetLineF2(LINE_F2 *p);
PSXAPI void SetLineG2(LINE_G2 *p);
PSXAPI void SetSemiTrans(void *p, int abe);
PSXAPI void SetShadeTex(void *p, int tge);
PSXAPI void AddPrim(void *ot, void *p);
PSXAPI void TermPrim(void *p);
PSXAPI void *NextPrim(void *p);
PSXAPI int IsEndPrim(void *p);

PSXAPI int OpenTIM(u_long *addr);
PSXAPI TIM_IMAGE *ReadTIM(TIM_IMAGE *timimg);

PSX_DECLS_END

#endif /* PSX_LIBGPU_H */
