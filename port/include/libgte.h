/*
 * PC replacement for the PsyQ <libgte.h>: geometry types and the libgte
 * functions, implemented natively in fixed point (port/src/psx/gte.c)
 * with the same results as the PS1's geometry coprocessor.
 */
#ifndef PSX_LIBGTE_H
#define PSX_LIBGTE_H

#include <sys/types.h>
#include "psxapi.h"

PSX_DECLS_BEGIN

#define ONE 4096

typedef struct
{
    short m[3][3];
    long t[3];
} MATRIX;

typedef struct
{
    long vx, vy;
    long vz, pad;
} VECTOR;

typedef struct
{
    short vx, vy;
    short vz, pad;
} SVECTOR;

typedef struct
{
    u_char r, g, b, cd;
} CVECTOR;

typedef struct
{
    short vx, vy;
} DVECTOR;

PSXAPI void InitGeom(void);
PSXAPI void PushMatrix(void);
PSXAPI void PopMatrix(void);

PSXAPI void SetRotMatrix(MATRIX *m);
PSXAPI void SetLightMatrix(MATRIX *m);
PSXAPI void SetColorMatrix(MATRIX *m);
PSXAPI void SetTransMatrix(MATRIX *m);
PSXAPI void SetBackColor(long rbk, long gbk, long bbk);
PSXAPI void SetFarColor(long rfc, long gfc, long bfc);
PSXAPI void SetGeomOffset(long ofx, long ofy);
PSXAPI void SetGeomScreen(long h);
PSXAPI void ReadRotMatrix(MATRIX *m);

PSXAPI MATRIX *RotMatrix(SVECTOR *r, MATRIX *m);
PSXAPI MATRIX *RotMatrixX(long r, MATRIX *m);
PSXAPI MATRIX *RotMatrixY(long r, MATRIX *m);
PSXAPI MATRIX *RotMatrixZ(long r, MATRIX *m);
PSXAPI MATRIX *RotMatrixYXZ(SVECTOR *r, MATRIX *m);
PSXAPI MATRIX *RotMatrixZYX(SVECTOR *r, MATRIX *m);
PSXAPI void SetDQA(long a);
PSXAPI void SetDQB(long b);
PSXAPI void SetFogNear(long a, long h);
PSXAPI MATRIX *ScaleMatrix(MATRIX *m, VECTOR *v);
PSXAPI MATRIX *ScaleMatrixL(MATRIX *m, VECTOR *v);
PSXAPI MATRIX *TransMatrix(MATRIX *m, VECTOR *v);
PSXAPI MATRIX *MulMatrix(MATRIX *m0, MATRIX *m1);
PSXAPI MATRIX *MulMatrix0(MATRIX *m0, MATRIX *m1, MATRIX *m2);
PSXAPI MATRIX *MulMatrix2(MATRIX *m0, MATRIX *m1);
PSXAPI MATRIX *CompMatrix(MATRIX *m0, MATRIX *m1, MATRIX *m2);
PSXAPI MATRIX *TransposeMatrix(MATRIX *m0, MATRIX *m1);
PSXAPI VECTOR *ApplyMatrix(MATRIX *m, SVECTOR *v0, VECTOR *v1);
PSXAPI VECTOR *ApplyMatrixLV(MATRIX *m, VECTOR *v0, VECTOR *v1);
PSXAPI SVECTOR *ApplyMatrixSV(MATRIX *m, SVECTOR *v0, SVECTOR *v1);

PSXAPI void RotTrans(SVECTOR *v0, VECTOR *v1, long *flag);
PSXAPI long RotTransPers(SVECTOR *v0, long *sxy, long *p, long *flag);
PSXAPI long RotTransPers4(SVECTOR *v0, SVECTOR *v1, SVECTOR *v2, SVECTOR *v3, long *sxy0, long *sxy1, long *sxy2,
                          long *sxy3, long *p, long *flag);
PSXAPI MATRIX *MulRotMatrix0(MATRIX *m0, MATRIX *m1);
PSXAPI VECTOR *ApplyRotMatrix(SVECTOR *v0, VECTOR *v1);
PSXAPI void NormalColorCol(SVECTOR *v0, CVECTOR *v1, CVECTOR *v2);
PSXAPI void ReadSZfifo3(long *sz0, long *sz1, long *sz2);
PSXAPI void ReadSZfifo4(long *szx, long *sz0, long *sz1, long *sz2);
PSXAPI void LoadAverageCol(u_char *v0, u_char *v1, long p0, long p1, u_char *v2);
PSXAPI long RotTransPers3(SVECTOR *v0, SVECTOR *v1, SVECTOR *v2, long *sxy0, long *sxy1, long *sxy2, long *p,
                          long *flag);
PSXAPI long RotAverage3(SVECTOR *v0, SVECTOR *v1, SVECTOR *v2, long *sxy0, long *sxy1, long *sxy2, long *p,
                        long *flag);
PSXAPI long RotAverage4(SVECTOR *v0, SVECTOR *v1, SVECTOR *v2, SVECTOR *v3, long *sxy0, long *sxy1, long *sxy2,
                        long *sxy3, long *p, long *flag);
PSXAPI long NormalClip(long sxy0, long sxy1, long sxy2);
PSXAPI void LightColor(SVECTOR *v0, VECTOR *v1);
PSXAPI void DpqColor(CVECTOR *v0, long p, CVECTOR *v1);
PSXAPI void DpqColorLight(VECTOR *v0, CVECTOR *v1, long p, CVECTOR *v2);
PSXAPI void Intpl(VECTOR *v0, long p, CVECTOR *v1);
PSXAPI void Square0(VECTOR *v0, VECTOR *v1);
PSXAPI void Square12(VECTOR *v0, VECTOR *v1);
PSXAPI long AverageZ3(long sz0, long sz1, long sz2);
PSXAPI long AverageZ4(long sz0, long sz1, long sz2, long sz3);
PSXAPI void OuterProduct0(VECTOR *v0, VECTOR *v1, VECTOR *v2);
PSXAPI void OuterProduct12(VECTOR *v0, VECTOR *v1, VECTOR *v2);
PSXAPI long Lzc(long data);

PSXAPI long SquareRoot0(long a);
PSXAPI long SquareRoot12(long a);
PSXAPI int rsin(int a);
PSXAPI int rcos(int a);
PSXAPI long ratan2(long y, long x);
/* PsyQ's catan, renamed so that it cannot bind to the C library's complex
 * catan when a file calls it undeclared. */
PSXAPI long psx_catan(long a);
#define catan psx_catan
PSXAPI int csqrt(int a);
PSXAPI void VectorNormal(VECTOR *v0, VECTOR *v1);
PSXAPI void VectorNormalS(VECTOR *v0, SVECTOR *v1);
PSXAPI void VectorNormalSS(SVECTOR *v0, SVECTOR *v1);

PSX_DECLS_END

#endif /* PSX_LIBGTE_H */
