/* Surfaces of a model that run into each other in one plane, such as the
 * upgraders' crossbar and the pillars it rests on. No depth tells which is in
 * front. The game goes by their distance in steps of a few units: as the
 * camera came closer now one was on top and now the other, and the edge between
 * them jumped. Here the same one always is: the first in the model, which is
 * also what the game does with two at the same step.
 *
 * What lies on another (a sign, that may reach over two pieces of a wall) is
 * left to the game, which has it right: only plain surfaces, without a texture,
 * of about the same size count. */
#include "common.h"
#include "main_b.h"
#include <string.h>

extern "C" double sqrt(double);

#define sqrtf(x) ((float)sqrt(x))
#define fabsf(x) ((x) < 0 ? -(x) : (x))

extern "C" {

#define MODELS 1024 /* a power of 2 */
#define PAIRS  64

struct Planes
{
    const PolyModel *model;
    u32 sum;            /* of its polygons and corners: a level's models take the place of another's */
    int numPairs;
    u8 pairs[PAIRS][2]; /* the one on top, the one under it */
};

struct Shape
{
    int num;
    const SVECTOR *v[4]; /* all around */
    float n[3], length;  /* across it */
};

static Planes known[MODELS];
static s32 depths[256]; /* of the model being drawn */

static int shapeOf(const PolyModel *model, const u32 *poly, Shape *s)
{
    u32 flags = poly[0];
    const SVECTOR *v = model->verts;
    float a[3], b[3];

    s->num = 0;
    if (((flags & 1) && PRIM_KIND(flags) != KIND_QUAD) || (flags & PRIM_TEXTURED) || (poly[3] & 0x02000000)) /* see-through */
    {
        return 0;
    }
    s->v[0] = &v[flags & 1 ? (s16)poly[1] : (u16)poly[1]];
    s->v[1] = &v[(s32)poly[1] >> 16];
    s->v[2] = &v[(s16)poly[2]];
    a[0] = (float)(s->v[1]->vx - s->v[0]->vx);
    a[1] = (float)(s->v[1]->vy - s->v[0]->vy);
    a[2] = (float)(s->v[1]->vz - s->v[0]->vz);
    b[0] = (float)(s->v[2]->vx - s->v[0]->vx);
    b[1] = (float)(s->v[2]->vy - s->v[0]->vy);
    b[2] = (float)(s->v[2]->vz - s->v[0]->vz);
    s->n[0] = a[1] * b[2] - a[2] * b[1];
    s->n[1] = a[2] * b[0] - a[0] * b[2];
    s->n[2] = a[0] * b[1] - a[1] * b[0];
    s->length = sqrtf(s->n[0] * s->n[0] + s->n[1] * s->n[1] + s->n[2] * s->n[2]);
    if (s->length == 0)
    {
        return 0;
    }
    s->num = 3;
    if (flags & 1)
    {
        s->v[3] = s->v[2];
        s->v[2] = &v[(s32)poly[2] >> 16];
        s->num = 4;
    }
    return 1;
}

/* whether b lies in a's plane and faces the same way */
static int samePlane(const Shape *a, const Shape *b)
{
    int i;

    if (a->n[0] * b->n[0] + a->n[1] * b->n[1] + a->n[2] * b->n[2] < 0.999f * a->length * b->length)
    {
        return 0;
    }
    for (i = 0; i < b->num; i++)
    {
        float d = a->n[0] * (b->v[i]->vx - a->v[0]->vx) + a->n[1] * (b->v[i]->vy - a->v[0]->vy) +
                  a->n[2] * (b->v[i]->vz - a->v[0]->vz);

        if (d > 1.5f * a->length || d < -1.5f * a->length)
        {
            return 0;
        }
    }
    return 1;
}

static float areaOf(const float (*p)[2], int n)
{
    float sum = 0;
    int i;

    for (i = 0; i < n; i++)
    {
        const float *q = p[(i + 1) % n];

        sum += (p[i][0] - p[0][0]) * (q[1] - p[0][1]) - (q[0] - p[0][0]) * (p[i][1] - p[0][1]);
    }
    return sum / 2;
}

/* the corners, seen along the axis the plane faces most */
static float flatten(const Shape *s, int axis, float (*p)[2])
{
    int i;

    for (i = 0; i < s->num; i++)
    {
        p[i][0] = (float)(axis == 0 ? s->v[i]->vy : s->v[i]->vx);
        p[i][1] = (float)(axis == 2 ? s->v[i]->vy : s->v[i]->vz);
    }
    return areaOf(p, s->num);
}

/* whether they share some of the plane, and each has some of its own; a much smaller one lies on the other */
static int runInto(const Shape *a, const Shape *b)
{
    float pa[4][2], pb[4][2], in[12][2], out[12][2];
    float x = fabsf(a->n[0]), y = fabsf(a->n[1]), z = fabsf(a->n[2]);
    int axis = x >= y && x >= z ? 0 : y >= z ? 1 : 2;
    float areaA = flatten(a, axis, pa), areaB = flatten(b, axis, pb);
    float side = areaB < 0 ? -1.0f : 1.0f, least, most, shared;
    int num = a->num, i, k;

    memcpy(in, pa, sizeof(pa));
    for (k = 0; k < b->num && num > 0; k++)
    {
        const float *e = pb[k], *f = pb[(k + 1) % b->num];
        int left = 0;

        for (i = 0; i < num; i++)
        {
            const float *p = in[i], *q = in[(i + 1) % num];
            float dp = side * ((f[0] - e[0]) * (p[1] - e[1]) - (f[1] - e[1]) * (p[0] - e[0]));
            float dq = side * ((f[0] - e[0]) * (q[1] - e[1]) - (f[1] - e[1]) * (q[0] - e[0]));

            if (dp >= 0)
            {
                out[left][0] = p[0];
                out[left++][1] = p[1];
            }
            if ((dp >= 0) != (dq >= 0))
            {
                float t = dp / (dp - dq);

                out[left][0] = p[0] + (q[0] - p[0]) * t;
                out[left++][1] = p[1] + (q[1] - p[1]) * t;
            }
        }
        num = left;
        memcpy(in, out, sizeof(in));
    }
    shared = num < 3 ? 0 : fabsf(areaOf(in, num));
    least = min2(fabsf(areaA), fabsf(areaB));
    most = max2(fabsf(areaA), fabsf(areaB));
    return shared > 0.01f * least && shared < 0.98f * least && most < 4 * least;
}

static void find(Planes *p, const PolyModel *model)
{
    static Shape shapes[256];
    const u32 *poly = model->polys;
    int i, j;

    p->numPairs = 0;
    for (j = 0; j < model->numPolys; j++, poly += PRIM_NEXT(poly[0]))
    {
        if (!shapeOf(model, poly, &shapes[j]))
        {
            continue;
        }
        for (i = 0; i < j; i++)
        {
            if (shapes[i].num != 0 && p->numPairs < PAIRS && samePlane(&shapes[i], &shapes[j]) &&
                runInto(&shapes[i], &shapes[j]))
            {
                p->pairs[p->numPairs][0] = i;
                p->pairs[p->numPairs++][1] = j;
            }
        }
    }
}

/* before a model's polygons: 0 if it has no such surfaces */
const void *rtPlanes(const void *of)
{
    const PolyModel *model = (const PolyModel *)of;
    Planes *p = &known[((u32)model >> 2 ^ (u32)model >> 12) & (MODELS - 1)];
    const u32 *poly = model->polys;
    u32 sum = model->numPolys;
    int i, k;

    for (i = 0; i < model->numPolys; i++, poly += PRIM_NEXT(poly[0]))
    {
        u32 flags = poly[0];

        sum = (sum ^ flags) * 0x01000193;
        if (!(flags & 1) || PRIM_KIND(flags) == KIND_QUAD)
        {
            const SVECTOR *v[4];

            v[0] = &model->verts[flags & 1 ? (s16)poly[1] : (u16)poly[1]];
            v[1] = &model->verts[(s32)poly[1] >> 16];
            v[2] = &model->verts[(s16)poly[2]];
            v[3] = flags & 1 ? &model->verts[(s32)poly[2] >> 16] : v[2];
            sum = (sum ^ (flags & PRIM_TEXTURED ? poly[6] : poly[3]) >> 24) * 0x01000193;
            for (k = 0; k < 4; k++)
            {
                sum = (sum ^ ((u16)v[k]->vx | (u32)(u16)v[k]->vy << 16)) * 0x01000193;
                sum = (sum ^ (u16)v[k]->vz) * 0x01000193;
            }
        }
    }
    if (p->model != model || p->sum != sum)
    {
        find(p, model);
        p->model = model;
        p->sum = sum;
    }
    if (p->numPairs == 0)
    {
        return 0;
    }
    memset(depths, 0, sizeof(depths));
    return p;
}

/* where in the ordering table the model's polygon `at` goes, instead of otz: no nearer than what lies on it */
int rtPlanesDepth(const void *planes, int at, int otz)
{
    const Planes *p = (const Planes *)planes;
    int i;

    for (i = 0; i < p->numPairs; i++)
    {
        if (p->pairs[i][1] == at)
        {
            otz = max2(otz, depths[p->pairs[i][0]]);
        }
    }
    depths[at] = otz;
    return otz;
}

} /* extern "C" */
