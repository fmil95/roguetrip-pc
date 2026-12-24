/*
 * order.cpp: which of a model's polygons is on top where two lie in one plane,
 * for the few models that the game gets wrong. Only with stable geometry.
 *
 * The arches that repair a car and upgrade weapons hold still. An arch is a checkerboard of grey and colored bands, each a polygon that
 * reaches a few units under the next one. They lie in one plane, so no depth
 * tells which is in front: the game goes by their distance, in steps of
 * several units, and as the camera moved now one was on top and now the other,
 * and the edge between them jumped. Here a grey band is always drawn before the
 * colored ones that it touches. No grey band touches another,
 * so each goes no farther back than its own neighbors.
 *
 * All levels have the same arch, in other colors.
 *
 * The numbers over the doors of Area 51's hangars stay whole. Each hangs over
 * the seam of two pieces of wall. The game moves it nearer by an allowance of
 * its own, that falls a few units short from some places: then one of the
 * pieces hid half of it. Here it is always just before both.
 */
#include "common.h"
#include "main_b.h"
#include "render.h"
#include "game_main.h"

extern "C" {

#define ARCH_POLYS 45
#define BANDS      (sizeof(bands) / sizeof(bands[0]))

/* the grey bands, and the colored ones around each, which are always over it */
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
    {40, 2, {39, 41}},      /* under the crossbar, no band: both sides go a little through it */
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
            (i != 40 && isGrey(poly[3]) != grey))
        {
            return 0;
        }
        next += grey;
        polys[i] = poly;
    }
    return 1;
}

/* the hangars' numbers */
static const struct
{
    u8 polys, sign, wall[2]; /* how many the model has, and which these are */
    s16 corner[3];           /* the sign's first */
} signs[] = {
    {42, 40, {2, 3}, {954, 256, 210}},
    {42, 41, {0, 1}, {954, -256, 262}},
    {55, 52, {4, 5}, {-63, 384, 296}},
};
#define SIGNS (sizeof(signs) / sizeof(signs[0]))

static int least[ARCH_POLYS]; /* of an arch: the place in the ordering table that each polygon is at least as far as */
static int wallAt[SIGNS][2];  /* of a hangar: where the pieces of wall went, 0: not drawn */
static u32 hangar;            /* which of the signs the model has, a bit each */

static u32 findSigns(const PolyModel *model)
{
    u32 found = 0, i, k;

    for (k = 0; k < SIGNS; k++)
    {
        if (model->numPolys == signs[k].polys)
        {
            const u32 *poly = model->polys;
            const SVECTOR *v;

            for (i = 0; i < signs[k].sign; i++)
            {
                poly += PRIM_NEXT(poly[0]);
            }
            if (!(poly[0] & 1) || PRIM_KIND(poly[0]) != KIND_QUAD || !(poly[0] & PRIM_TEXTURED))
            {
                continue;
            }
            v = &model->verts[(s16)poly[1]];
            if (v->vx == signs[k].corner[0] && v->vy == signs[k].corner[1] && v->vz == signs[k].corner[2])
            {
                found |= 1 << k;
                wallAt[k][0] = wallAt[k][1] = 0;
            }
        }
    }
    return found;
}

static int startArch(const PolyModel *model, int shift)
{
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
    return 1;
}

/* Before a model's polygons, its matrix in the GTE: whether to ask rtOrder() about them. */
int rtOrderStart(const void *of, int shift)
{
    const PolyModel *model = (const PolyModel *)of;

    hangar = findSigns(model);
    return hangar != 0 || startArch(model, shift);
}

/* The Maul: the roofs of its gateposts and their sides, and walls with others behind them, are fewer units
 * apart than what counts as clearly behind. As the car turned at a crossing, now one was on top and now
 * the other. The other levels look right without this. */
int rtFixed(void)
{
    return D_801B3960.level == 2 ? PSX_EXACT_FIXED : 0;
}

/* The Maul: from afar a stretch of road is one flat piece, drawn first of all, as the sky is, and with no
 * depth. The underpass below it, which is drawn from outside too (REC_OTHER_SIDE), was then on top of the
 * road. With a depth the road hides it. */
#define FAR_GROUND 1533 /* PolyModel.otz of these */
int rtFarGround(const void *of)
{
    const PolyModel *model = (const PolyModel *)of;
    const u32 *poly = model->polys;
    int i, z = 0;

    if (model->otz != FAR_GROUND || D_801B3960.level != 2)
    {
        return 0;
    }
    for (i = 0; i < model->numPolys; i++, poly += PRIM_NEXT(poly[0]))
    {
        int four = poly[0] & 1, k;
        int at[4] = {four ? (s16)poly[1] : (u16)poly[1], (s32)poly[1] >> 16, (s16)poly[2], (s32)poly[2] >> 16};

        if (four && PRIM_KIND(poly[0]) != KIND_QUAD)
        {
            return 0;
        }
        z = i == 0 ? model->verts[at[0]].vz : z;
        for (k = 0; k < 3 + four; k++)
        {
            if (model->verts[at[k]].vz != z)
            {
                return 0; /* the banks of the pool */
            }
        }
    }
    return 1;
}

/* Where in the ordering table the model's polygon `at` goes, instead of otz. */
int rtOrder(int at, int otz)
{
    u32 i, k;

    if (hangar == 0)
    {
        return max2(otz, least[at]);
    }
    for (i = 0; i < SIGNS; i++)
    {
        if (!(hangar & 1 << i))
        {
            continue;
        }
        for (k = 0; k < 2; k++)
        {
            if (at == signs[i].wall[k])
            {
                wallAt[i][k] = otz;
            }
            /* of two in one place the later one is drawn first */
            if (at == signs[i].sign && wallAt[i][k] > 1)
            {
                otz = min2(otz, wallAt[i][k] - 1);
            }
        }
    }
    return otz;
}

} /* extern "C" */
