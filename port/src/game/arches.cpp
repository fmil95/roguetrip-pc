/*
 * arches.cpp: the arches that repair a car and upgrade weapons hold still.
 *
 * An arch is a checkerboard of grey and colored bands, each a polygon that
 * reaches a few units under the next one. They lie in one plane, so no depth
 * tells which is in front: the game goes by their distance, in steps of
 * several units, and as the camera moved now one was on top and now the other,
 * and the edge between them jumped. With stable geometry a grey band is always
 * drawn before the colored ones that it touches. No grey band touches another,
 * so each goes no farther back than its own neighbors.
 *
 * All levels have the same arch, in other colors. Nothing else is changed.
 */
#include "common.h"
#include "main_b.h"
#include "render.h"

extern "C" {

#define ARCH_POLYS 45
#define BANDS      (sizeof(bands) / sizeof(bands[0]))

/* the grey bands, and the colored ones around each */
static const struct
{
    u8 grey, num, by[3];
} bands[] = {
    {2, 2, {0, 3}},         /* the front */
    {4, 2, {1, 5}},
    {7, 3, {0, 6, 11}},
    {9, 3, {1, 8, 11}},
    {10, 3, {6, 8, 11}},
    {13, 3, {12, 15, 17}},  /* the back */
    {14, 3, {12, 15, 22}},
    {16, 3, {12, 17, 23}},
    {19, 2, {18, 22}},
    {21, 2, {20, 23}},
    {25, 2, {24, 26}},      /* the outer sides */
    {27, 2, {26, 28}},
    {30, 2, {29, 31}},
    {32, 2, {31, 33}},
    {35, 2, {34, 36}},      /* the top */
    {38, 2, {37, 39}},      /* the inner sides */
    {42, 2, {41, 43}},
};

static int isGrey(u32 color)
{
    return ((color ^ color >> 8) & 0xFFFF) == 0;
}

/* An arch, by its size and which of its bands are grey: then its polygons, else 0. */
static int findPolys(const PolyModel *model, const u32 **polys)
{
    const u32 *poly = model->polys;
    u32 i, next = 0;

    if (model->numPolys != ARCH_POLYS)
    {
        return 0;
    }
    for (i = 0; i < ARCH_POLYS - 1; i++, poly += PRIM_NEXT(poly[0]))
    {
        int grey = next < BANDS && bands[next].grey == i;

        if (!(poly[0] & 1) || PRIM_KIND(poly[0]) != KIND_QUAD || (poly[0] & PRIM_TEXTURED) ||
            (i != 40 && isGrey(poly[3]) != grey)) /* 40: under the crossbar, touches none */
        {
            return 0;
        }
        next += grey;
        polys[i] = poly;
    }
    return 1;
}

/* Before a model's polygons, its matrix in the GTE. For an arch: the place in the
 * ordering table that each polygon is at least as far as; 0 for any other model. */
const int *rtArch(const void *of, int shift)
{
    static int least[ARCH_POLYS];
    const PolyModel *model = (const PolyModel *)of;
    const u32 *polys[ARCH_POLYS];
    int at[ARCH_POLYS];
    u32 i, k;

    if (!findPolys(model, polys))
    {
        return 0;
    }
    for (i = 0; i < ARCH_POLYS - 1; i++)
    {
        const u32 *poly = polys[i];
        s32 z[4];

        /* as the game does for its own place */
        gte_ldv0(&model->verts[(s16)poly[1]]);
        gte_ldv1(&model->verts[(s32)poly[1] >> 16]);
        gte_ldv2(&model->verts[(s16)poly[2]]);
        gte_rtpt();
        gte_stsz3(&z[0], &z[1], &z[2]);
        gte_ldv0(&model->verts[(s32)poly[2] >> 16]);
        gte_rtps();
        gte_stsz(&z[3]);
        at[i] = otIndex(max2(max3(z[0], z[1], z[2]), z[3]) >> shift, poly[0]);
        least[i] = 0;
    }
    for (i = 0; i < BANDS; i++)
    {
        int grey = bands[i].grey;

        for (k = 0; k < bands[i].num; k++)
        {
            int by = bands[i].by[k];

            /* of two in one place the later one is drawn first */
            least[grey] = max2(least[grey], at[by] + (by > grey));
        }
    }
    return least;
}

} /* extern "C" */
