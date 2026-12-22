/*
 * libgte.c: the libgte functions, on top of the native GTE (gte.c).
 */
#include <math.h>
#include <string.h>

#include "inline_c.h"
#include "psx_internal.h"

void psx_gte_init(void);
void psx_gte_get_rot(MATRIX *m);
void psx_gte_set_rot_trans(const MATRIX *m);

/* ---- trigonometry: 4096 units per turn, results in 1.19.12 ------------- */

static short sin_table[4096];
static int tables_ready;

static void init_tables(void)
{
    int i;

    for (i = 0; i < 4096; i++)
    {
        sin_table[i] = (short)floor(sin(i * 3.14159265358979323846 / 2048.0) * 4096.0 + 0.5);
    }
    tables_ready = 1;
}

int rsin(int a)
{
    if (!tables_ready)
    {
        init_tables();
    }
    return sin_table[a & 4095];
}

int rcos(int a)
{
    return rsin(a + 1024);
}

long ratan2(long y, long x)
{
    double a;

    if (x == 0 && y == 0)
    {
        return 0;
    }
    a = atan2((double)y, (double)x) * 2048.0 / 3.14159265358979323846;
    return (long)floor(a + 0.5);
}

/* Arctangent of a (4.12 fixed point), 4096 to the circle: as PsyQ does it,
 * 12 CORDIC steps rotating (4096, a) onto the x axis. */
long psx_catan(long a)
{
    static const long step[12] = {511, 302, 159, 81, 41, 20, 10, 5, 3, 1, 0, 0};
    long x = 4096, y = a, z = 0;
    int i;

    for (i = 0; i < 12; i++)
    {
        long dx = y >> i, dy = x >> i;

        if (y < 0)
        {
            x -= dx;
            y += dy;
            z -= step[i];
        }
        else
        {
            x += dx;
            y -= dy;
            z += step[i];
        }
    }
    return z;
}

long SquareRoot0(long a)
{
    unsigned long r;

    if (a <= 0)
    {
        return 0;
    }
    r = (unsigned long)sqrt((double)a);
    while (r * r > (unsigned long)a)
    {
        r--;
    }
    while ((r + 1) * (r + 1) <= (unsigned long)a)
    {
        r++;
    }
    return (long)r;
}

long SquareRoot12(long a)
{
    if (a <= 0)
    {
        return 0;
    }
    return (long)sqrt((double)a * 4096.0);
}

int csqrt(int a)
{
    return (int)SquareRoot12(a);
}

long Lzc(long data)
{
    unsigned long v = (unsigned long)data;
    long n = 0;

    if (data < 0)
    {
        v = ~v;
    }
    while (n < 32 && !(v & 0x80000000UL))
    {
        v <<= 1;
        n++;
    }
    return n;
}

/* ---- setup ---------------------------------------------------------------- */

static MATRIX matrix_stack[20];
static int matrix_sp;

void InitGeom(void)
{
    psx_gte_init();
    if (!tables_ready)
    {
        init_tables();
    }
    matrix_sp = 0;
}

void PushMatrix(void)
{
    if (matrix_sp < 20)
    {
        psx_gte_get_rot(&matrix_stack[matrix_sp++]);
    }
}

void PopMatrix(void)
{
    if (matrix_sp > 0)
    {
        psx_gte_set_rot_trans(&matrix_stack[--matrix_sp]);
    }
}

void SetRotMatrix(MATRIX *m) { psx_gte_SetRotMatrix(m); }
void SetLightMatrix(MATRIX *m) { psx_gte_SetLightMatrix(m); }
void SetColorMatrix(MATRIX *m) { psx_gte_SetColorMatrix(m); }
void SetTransMatrix(MATRIX *m) { psx_gte_SetTransMatrix(m); }
void SetBackColor(long r, long g, long b) { psx_gte_SetBackColor(r, g, b); }
void SetFarColor(long r, long g, long b) { psx_gte_SetFarColor(r, g, b); }
void SetGeomOffset(long x, long y) { psx_gte_SetGeomOffset(x, y); }
void SetGeomScreen(long h) { psx_gte_SetGeomScreen(h); }
void SetDQA(long a) { psx_gte_SetDQA(a); }
void SetDQB(long b) { psx_gte_SetDQB(b); }

/* Depth cueing from `a` (where fog starts) and the projection distance:
 * the same arithmetic as libgte. */
void SetFogNear(long a, long h)
{
    SetDQA(-(a * 320) / h);
    SetDQB(0x1400000);
}

void ReadRotMatrix(MATRIX *m)
{
    psx_gte_get_rot(m);
}

/* ---- matrices -------------------------------------------------------------- */

/* Rx * Ry * Rz, with the 12-bit fixed point products of libgte. */
MATRIX *RotMatrix(SVECTOR *r, MATRIX *m)
{
    long sx = rsin(r->vx), cx = rcos(r->vx);
    long sy = rsin(r->vy), cy = rcos(r->vy);
    long sz = rsin(r->vz), cz = rcos(r->vz);

    m->m[0][0] = (short)((cy * cz) >> 12);
    m->m[0][1] = (short)((-cy * sz) >> 12);
    m->m[0][2] = (short)sy;
    m->m[1][0] = (short)((cx * sz + ((sx * sy) >> 12) * cz) >> 12);
    m->m[1][1] = (short)((cx * cz - ((sx * sy) >> 12) * sz) >> 12);
    m->m[1][2] = (short)((-sx * cy) >> 12);
    m->m[2][0] = (short)((sx * sz - ((cx * sy) >> 12) * cz) >> 12);
    m->m[2][1] = (short)((sx * cz + ((cx * sy) >> 12) * sz) >> 12);
    m->m[2][2] = (short)((cx * cy) >> 12);
    return m;
}

MATRIX *MulMatrix0(MATRIX *m0, MATRIX *m1, MATRIX *m2)
{
    MATRIX r;
    int i, j;

    for (i = 0; i < 3; i++)
    {
        for (j = 0; j < 3; j++)
        {
            r.m[i][j] = (short)(((long)m0->m[i][0] * m1->m[0][j] + (long)m0->m[i][1] * m1->m[1][j] +
                                 (long)m0->m[i][2] * m1->m[2][j]) >> 12);
        }
    }
    memcpy(m2->m, r.m, sizeof(r.m));
    return m2;
}

MATRIX *MulMatrix(MATRIX *m0, MATRIX *m1)
{
    return MulMatrix0(m0, m1, m0);
}

MATRIX *MulMatrix2(MATRIX *m0, MATRIX *m1)
{
    return MulMatrix0(m0, m1, m1);
}

static MATRIX *rot_axis(long r, MATRIX *m, int axis)
{
    MATRIX t;
    long s = rsin(r), c = rcos(r);

    memset(&t, 0, sizeof(t));
    t.m[0][0] = t.m[1][1] = t.m[2][2] = 4096;
    switch (axis)
    {
        case 0:
            t.m[1][1] = (short)c; t.m[1][2] = (short)-s;
            t.m[2][1] = (short)s; t.m[2][2] = (short)c;
            break;
        case 1:
            t.m[0][0] = (short)c; t.m[0][2] = (short)s;
            t.m[2][0] = (short)-s; t.m[2][2] = (short)c;
            break;
        default:
            t.m[0][0] = (short)c; t.m[0][1] = (short)-s;
            t.m[1][0] = (short)s; t.m[1][1] = (short)c;
            break;
    }
    return MulMatrix0(&t, m, m);
}

MATRIX *RotMatrixX(long r, MATRIX *m) { return rot_axis(r, m, 0); }
MATRIX *RotMatrixY(long r, MATRIX *m) { return rot_axis(r, m, 1); }
MATRIX *RotMatrixZ(long r, MATRIX *m) { return rot_axis(r, m, 2); }

/* Ry * Rx * Rz, in libgte's closed form (each product shifted on its own). */
MATRIX *RotMatrixYXZ(SVECTOR *r, MATRIX *m)
{
    long sx = rsin(r->vx), cx = rcos(r->vx);
    long sy = rsin(r->vy), cy = rcos(r->vy);
    long sz = rsin(r->vz), cz = rcos(r->vz);
    long sysx = (sy * sx) >> 12;
    long cysx = (cy * sx) >> 12;

    m->m[0][0] = (short)(((cy * cz) >> 12) + ((sysx * sz) >> 12));
    m->m[0][1] = (short)(((sysx * cz) >> 12) - ((cy * sz) >> 12));
    m->m[0][2] = (short)((sy * cx) >> 12);
    m->m[1][0] = (short)((sz * cx) >> 12);
    m->m[1][1] = (short)((cz * cx) >> 12);
    m->m[1][2] = (short)-sx;
    m->m[2][0] = (short)(((cysx * sz) >> 12) - ((sy * cz) >> 12));
    m->m[2][1] = (short)(((sy * sz) >> 12) + ((cysx * cz) >> 12));
    m->m[2][2] = (short)((cy * cx) >> 12);
    return m;
}

/* libgte's closed form: each product is shifted down on its own. */
MATRIX *RotMatrixZYX(SVECTOR *r, MATRIX *m)
{
    long sx = rsin(r->vx), cx = rcos(r->vx);
    long sy = rsin(r->vy), cy = rcos(r->vy);
    long sz = rsin(r->vz), cz = rcos(r->vz);
    long sxsy = (sx * sy) >> 12;
    long cxsy = (cx * sy) >> 12;

    m->m[0][0] = (short)((cy * cz) >> 12);
    m->m[0][1] = (short)(((sxsy * cz) >> 12) - ((sz * cx) >> 12));
    m->m[0][2] = (short)(((cxsy * cz) >> 12) + ((sx * sz) >> 12));
    m->m[1][0] = (short)((sz * cy) >> 12);
    m->m[1][1] = (short)(((sxsy * sz) >> 12) + ((cx * cz) >> 12));
    m->m[1][2] = (short)(((cxsy * sz) >> 12) - ((sx * cz) >> 12));
    m->m[2][0] = (short)-sy;
    m->m[2][1] = (short)((sx * cy) >> 12);
    m->m[2][2] = (short)((cx * cy) >> 12);
    return m;
}

MATRIX *ScaleMatrix(MATRIX *m, VECTOR *v)
{
    int i;

    for (i = 0; i < 3; i++)
    {
        m->m[i][0] = (short)((m->m[i][0] * v->vx) >> 12);
        m->m[i][1] = (short)((m->m[i][1] * v->vy) >> 12);
        m->m[i][2] = (short)((m->m[i][2] * v->vz) >> 12);
    }
    return m;
}

MATRIX *ScaleMatrixL(MATRIX *m, VECTOR *v)
{
    int i;

    for (i = 0; i < 3; i++)
    {
        m->m[0][i] = (short)((m->m[0][i] * v->vx) >> 12);
        m->m[1][i] = (short)((m->m[1][i] * v->vy) >> 12);
        m->m[2][i] = (short)((m->m[2][i] * v->vz) >> 12);
    }
    return m;
}

MATRIX *TransMatrix(MATRIX *m, VECTOR *v)
{
    m->t[0] = v->vx;
    m->t[1] = v->vy;
    m->t[2] = v->vz;
    return m;
}

MATRIX *TransposeMatrix(MATRIX *m0, MATRIX *m1)
{
    MATRIX t = *m0;
    int i, j;

    for (i = 0; i < 3; i++)
    {
        for (j = 0; j < 3; j++)
        {
            m1->m[i][j] = t.m[j][i];
        }
    }
    return m1;
}

/* m2 = m0 * m1 (rotation), translation m0 * m1.t + m0.t */
MATRIX *CompMatrix(MATRIX *m0, MATRIX *m1, MATRIX *m2)
{
    long t[3];
    int i;

    for (i = 0; i < 3; i++)
    {
        t[i] = ((m0->m[i][0] * m1->t[0] + m0->m[i][1] * m1->t[1] + m0->m[i][2] * m1->t[2]) >> 12) + m0->t[i];
    }
    MulMatrix0(m0, m1, m2);
    m2->t[0] = t[0];
    m2->t[1] = t[1];
    m2->t[2] = t[2];
    return m2;
}

VECTOR *ApplyMatrix(MATRIX *m, SVECTOR *v0, VECTOR *v1)
{
    long x = v0->vx, y = v0->vy, z = v0->vz;

    v1->vx = (m->m[0][0] * x + m->m[0][1] * y + m->m[0][2] * z) >> 12;
    v1->vy = (m->m[1][0] * x + m->m[1][1] * y + m->m[1][2] * z) >> 12;
    v1->vz = (m->m[2][0] * x + m->m[2][1] * y + m->m[2][2] * z) >> 12;
    return v1;
}

VECTOR *ApplyMatrixLV(MATRIX *m, VECTOR *v0, VECTOR *v1)
{
    long long x = v0->vx, y = v0->vy, z = v0->vz;

    v1->vx = (long)((m->m[0][0] * x + m->m[0][1] * y + m->m[0][2] * z) >> 12);
    v1->vy = (long)((m->m[1][0] * x + m->m[1][1] * y + m->m[1][2] * z) >> 12);
    v1->vz = (long)((m->m[2][0] * x + m->m[2][1] * y + m->m[2][2] * z) >> 12);
    return v1;
}

SVECTOR *ApplyMatrixSV(MATRIX *m, SVECTOR *v0, SVECTOR *v1)
{
    VECTOR t;

    ApplyMatrix(m, v0, &t);
    v1->vx = (short)t.vx;
    v1->vy = (short)t.vy;
    v1->vz = (short)t.vz;
    return v1;
}

/* ---- transforms ---------------------------------------------------------------- */

void RotTrans(SVECTOR *v0, VECTOR *v1, long *flag)
{
    psx_gte_ldv0(v0);
    psx_gte_op(0x0480012); /* rtv0tr */
    psx_gte_stlvnl(v1);
    psx_gte_stflg(flag);
}

long RotTransPers(SVECTOR *v0, long *sxy, long *p, long *flag)
{
    long z;

    psx_gte_ldv0(v0);
    psx_gte_op(0x0180001);
    psx_gte_stsxy(sxy);
    psx_gte_stdp(p);
    psx_gte_stflg(flag);
    psx_gte_stsz(&z);
    return z >> 2;
}

long RotTransPers3(SVECTOR *v0, SVECTOR *v1, SVECTOR *v2, long *sxy0, long *sxy1, long *sxy2, long *p, long *flag)
{
    long z;

    psx_gte_ldv3(v0, v1, v2);
    psx_gte_op(0x0280030);
    psx_gte_stsxy3(sxy0, sxy1, sxy2);
    psx_gte_stdp(p);
    psx_gte_stflg(flag);
    psx_gte_stsz(&z);
    return z >> 2;
}

long RotTransPers4(SVECTOR *v0, SVECTOR *v1, SVECTOR *v2, SVECTOR *v3, long *sxy0, long *sxy1, long *sxy2, long *sxy3,
                   long *p, long *flag)
{
    long f;

    RotTransPers3(v0, v1, v2, sxy0, sxy1, sxy2, p, &f);
    {
        long z = RotTransPers(v3, sxy3, p, flag);

        *flag |= f;
        return z;
    }
}

long RotAverage3(SVECTOR *v0, SVECTOR *v1, SVECTOR *v2, long *sxy0, long *sxy1, long *sxy2, long *p, long *flag)
{
    long z;

    psx_gte_ldv3(v0, v1, v2);
    psx_gte_op(0x0280030);
    psx_gte_stsxy3(sxy0, sxy1, sxy2);
    psx_gte_stdp(p);
    psx_gte_stflg(flag);
    psx_gte_op(0x158002D);
    psx_gte_stotz(&z);
    return z;
}

long RotAverage4(SVECTOR *v0, SVECTOR *v1, SVECTOR *v2, SVECTOR *v3, long *sxy0, long *sxy1, long *sxy2, long *sxy3,
                 long *p, long *flag)
{
    long z;

    psx_gte_ldv3(v0, v1, v2);
    psx_gte_op(0x0280030);
    psx_gte_stsxy3(sxy0, sxy1, sxy2);
    psx_gte_ldv0(v3);
    psx_gte_op(0x0180001);
    psx_gte_stsxy(sxy3);
    psx_gte_stdp(p);
    psx_gte_stflg(flag);
    psx_gte_op(0x168002E);
    psx_gte_stotz(&z);
    return z;
}

long NormalClip(long sxy0, long sxy1, long sxy2)
{
    long r;

    psx_gte_ldsxy3(sxy0, sxy1, sxy2);
    psx_gte_op(0x1400006);
    psx_gte_stopz(&r);
    return r;
}

long AverageZ3(long sz0, long sz1, long sz2)
{
    long r;

    psx_gte_ldsz3(sz0, sz1, sz2);
    psx_gte_op(0x158002D);
    psx_gte_stotz(&r);
    return r;
}

long AverageZ4(long sz0, long sz1, long sz2, long sz3)
{
    long r;

    psx_gte_ldsz4(sz0, sz1, sz2, sz3);
    psx_gte_op(0x168002E);
    psx_gte_stotz(&r);
    return r;
}

void LightColor(SVECTOR *v0, VECTOR *v1)
{
    psx_gte_ldsv(v0);
    psx_gte_op(0x04DE012); /* lcir */
    psx_gte_stlvnl(v1);
}

void DpqColor(CVECTOR *v0, long p, CVECTOR *v1)
{
    psx_gte_ldrgb(v0);
    psx_gte_lddp(p);
    psx_gte_op(0x0780010);
    psx_gte_strgb(v1);
}

void DpqColorLight(VECTOR *v0, CVECTOR *v1, long p, CVECTOR *v2)
{
    psx_gte_ldlvl(v0);
    psx_gte_ldrgb(v1);
    psx_gte_lddp(p);
    psx_gte_op(0x0680029); /* dcpl */
    psx_gte_strgb(v2);
}

void Intpl(VECTOR *v0, long p, CVECTOR *v1)
{
    psx_gte_ldlvl(v0);
    psx_gte_lddp(p);
    psx_gte_op(0x0980011);
    psx_gte_strgb(v1);
}

void Square0(VECTOR *v0, VECTOR *v1)
{
    psx_gte_ldlvl(v0);
    psx_gte_op(0x0A00428);
    psx_gte_stlvnl(v1);
}

void Square12(VECTOR *v0, VECTOR *v1)
{
    psx_gte_ldlvl(v0);
    psx_gte_op(0x0A80428);
    psx_gte_stlvnl(v1);
}

void OuterProduct0(VECTOR *v0, VECTOR *v1, VECTOR *v2)
{
    v2->vx = v0->vy * v1->vz - v0->vz * v1->vy;
    v2->vy = v0->vz * v1->vx - v0->vx * v1->vz;
    v2->vz = v0->vx * v1->vy - v0->vy * v1->vx;
}

void OuterProduct12(VECTOR *v0, VECTOR *v1, VECTOR *v2)
{
    v2->vx = (v0->vy * v1->vz - v0->vz * v1->vy) >> 12;
    v2->vy = (v0->vz * v1->vx - v0->vx * v1->vz) >> 12;
    v2->vz = (v0->vx * v1->vy - v0->vy * v1->vx) >> 12;
}

void VectorNormal(VECTOR *v0, VECTOR *v1)
{
    double l = sqrt((double)v0->vx * v0->vx + (double)v0->vy * v0->vy + (double)v0->vz * v0->vz);

    if (l == 0)
    {
        v1->vx = v1->vy = v1->vz = 0;
        return;
    }
    v1->vx = (long)(v0->vx * 4096.0 / l);
    v1->vy = (long)(v0->vy * 4096.0 / l);
    v1->vz = (long)(v0->vz * 4096.0 / l);
}

void VectorNormalS(VECTOR *v0, SVECTOR *v1)
{
    VECTOR t;

    VectorNormal(v0, &t);
    v1->vx = (short)t.vx;
    v1->vy = (short)t.vy;
    v1->vz = (short)t.vz;
}

void VectorNormalSS(SVECTOR *v0, SVECTOR *v1)
{
    VECTOR a, t;

    a.vx = v0->vx;
    a.vy = v0->vy;
    a.vz = v0->vz;
    VectorNormal(&a, &t);
    v1->vx = (short)t.vx;
    v1->vy = (short)t.vy;
    v1->vz = (short)t.vz;
}

/* m1 = (the GTE's rotation) * m1 */
MATRIX *MulRotMatrix0(MATRIX *m0, MATRIX *m1)
{
    MATRIX rot;

    psx_gte_get_rot(&rot);
    return MulMatrix0(&rot, m0, m1);
}

VECTOR *ApplyRotMatrix(SVECTOR *v0, VECTOR *v1)
{
    psx_gte_ldv0(v0);
    psx_gte_op(0x0486012); /* rtv0 */
    psx_gte_stlvnl(v1);
    return v1;
}

/* The game's name for ApplyRotMatrix, called with a third argument that
 * comes back as the result. */
PSXAPI int psx_apply_rot_matrix(SVECTOR *v0, VECTOR *v1, int c)
{
    ApplyRotMatrix(v0, v1);
    return c;
}

void NormalColorCol(SVECTOR *v0, CVECTOR *v1, CVECTOR *v2)
{
    psx_gte_ldv0(v0);
    psx_gte_ldrgb(v1);
    psx_gte_op(0x108041B); /* nccs */
    psx_gte_strgb(v2);
}

void ReadSZfifo3(long *sz0, long *sz1, long *sz2)
{
    psx_gte_stsz3(sz0, sz1, sz2);
}

void ReadSZfifo4(long *szx, long *sz0, long *sz1, long *sz2)
{
    psx_gte_stsz4(szx, sz0, sz1, sz2);
}

/* v2 = (v0 * p0 + v1 * p1) / 4096 */
void LoadAverageCol(u_char *v0, u_char *v1, long p0, long p1, u_char *v2)
{
    int i;

    for (i = 0; i < 3; i++)
    {
        v2[i] = (u_char)((v0[i] * (short)p0 + v1[i] * (short)p1) >> 12);
    }
}
