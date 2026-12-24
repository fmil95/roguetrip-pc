/*
 * model_file.cpp: pointers in model files (.DMD).
 *
 * The files were made to be loaded at 0x800201D0 and hold the addresses
 * their parts would have there. The game used the level's file, the first
 * one, just as it was; for the cars' files, loaded after it, it moved the
 * pointers itself (func_80131518 in vram.cpp, which still does so). On PC
 * the first file is not at its address either, so its pointers are moved
 * here. Its trees also have kinds of nodes that no car has.
 */
#include <stdint.h>
#include <string.h>

#include "rt_native.h"
#include "rt_pickups.h"

#define FILE_ADDRESS 0x800201D0u
#define FILE_MAGIC   0x50535844u

#define MAX_TODO     4096

extern "C" unsigned char rt_low_ram[];

static int32_t delta;
static uint32_t *todo[MAX_TODO];
static int todo_count;
static int grids;
static unsigned char seen[RT_LOW_RAM_SIZE / 4]; /* for each word: a node that was done */

/* moves the pointer at p; what it points at now, or 0 */
static uint32_t *fix(uint32_t *p)
{
    if (*p != 0)
    {
        *p += delta;
    }
    return (uint32_t *)*p;
}

static void fix_nodes(uint32_t *p, unsigned n, int step)
{
    for (; n > 0; n--, p += step)
    {
        if (todo_count == MAX_TODO)
        {
            psx_fatal("A model file is nested too deep.");
        }
        todo[todo_count++] = fix(p);
    }
}

/* a grid of polygons (Mesh in the decomp's src/main/main_b.h) */
static void fix_grid(uint32_t *g)
{
    size_t at = (unsigned char *)g - rt_low_ram;
    unsigned shade;

    if (g == NULL || at >= RT_LOW_RAM_SIZE || seen[at / 4])
    {
        return;
    }
    seen[at / 4] = 1;
    shade = g[0] >> 16 & 3;
    if (shade < 2 && !(g[1] & 0x80000000))
    {
        fix(&g[2]); /* a color for each cell, not one for all */
        grids++;
    }
    if (shade == 1)
    {
        fix(&g[3]); /* a normal for each cell */
        grids++;
    }
}

/* The money pickup turns as 16 pictures on a square that always faces the camera, but in the game's
 * data the first is on one that stands still and has no back: from behind, the money is gone for that
 * step. Makes it as the others (money_pickup_fix= in roguetrip.ini). `n` is a node of frames. */
#define MONEY_FRAMES 16
#define SQUARE_STILL 0x7963 /* the low half of a primitive's first word */
#define SQUARE_FACES 0x7967

static int fix_money(uint32_t *n)
{
    uint32_t **frame = (uint32_t **)&n[8], *first = frame[0], *next = frame[1], uv;

    if ((n[0] >> 24 & 0x7F) != MONEY_FRAMES)
    {
        return 0;
    }
    for (int i = 0; i < MONEY_FRAMES; i++)
    {
        uint32_t *f = frame[i];

        /* each is a model of one primitive, right after it */
        if (f == NULL || (size_t)((unsigned char *)f - rt_low_ram) >= RT_LOW_RAM_SIZE - 48 || (f[0] & 0xF) != 0 ||
            f[3] != (uint32_t)&f[5] || (f[5] & 0xFFFF) != (i == 0 ? SQUARE_STILL : SQUARE_FACES) ||
            (i > 0 && (f[1] != next[1] || f[6] != next[6] || f[7] != next[7])))
        {
            return 0;
        }
    }
    first[1] = next[1];
    first[5] = (first[5] & 0xFFFF0000) | SQUARE_FACES;
    first[6] = next[6]; /* its middle and size, and not four corners */
    first[7] = next[7];
    /* its corners were the other way around: half a turn of the texture (the low half of two words, and all of the third) */
    uv = first[8] & 0xFFFF;
    first[8] = (first[8] & 0xFFFF0000) | first[10] >> 16;
    first[10] = (first[10] & 0xFFFF) | uv << 16;
    uv = first[9] & 0xFFFF;
    first[9] = (first[9] & 0xFFFF0000) | (first[10] & 0xFFFF);
    first[10] = (first[10] & 0xFFFF0000) | uv;
    return 1;
}

/* The round corners of Eternal Acres: near the camera, the wall on top of them stands 16 units further in
 * than the straight ones at both sides, and through the step between them one sees out of the level. In the
 * models for far away they do meet. Here the wall's ends go to where the straight ones are (4 units past the
 * corner's origin, 16 further out and down). The fourth corner has a tower, whose sides end 8 units before
 * the straight walls: they go to just behind them. `n` is a model; its points are from the corner's origin. */
#define CORNER_SIZE   512 /* where the wall is */
#define CORNER_BEFORE 2   /* where it begins, before the origin */
#define CORNER_FOOT   512 /* heights: of the wall's foot, which the slope ends at too, and of the ends' others */
#define CORNER_MIDDLE 608
#define CORNER_TOP    800
#define TOWER_SIZE    520
#define TOWER_REACH   12
#define MAX_CORNERS   16
#define CORNER_POINTS 256

typedef struct
{
    int16_t x, y, z, pad;
} Point;

static Point corner_points[MAX_CORNERS][CORNER_POINTS];
static int corners;

static int is_end(const Point *v)
{
    int x = v->x < 0 ? -v->x : v->x, y = v->y < 0 ? -v->y : v->y;

    return (x == CORNER_SIZE && y == CORNER_BEFORE) || (y == CORNER_SIZE && x == CORNER_BEFORE);
}

static int is_tower_end(const Point *v)
{
    int x = v->x < 0 ? -v->x : v->x, y = v->y < 0 ? -v->y : v->y;

    return (x == TOWER_SIZE && y == 0) || (y == TOWER_SIZE && x == 0);
}

static void fix_corner(uint32_t *n)
{
    unsigned count = ((unsigned char *)n)[0x12], i, k, pass, used = 0, tops = 0, tower_tops = 0;
    const Point *v = (const Point *)n[1];
    Point *own = corner_points[corners];
    uint16_t from[CORNER_POINTS];

    if (corners == MAX_CORNERS)
    {
        return;
    }
    /* first whether it is one, and then its polygons get points of its own, as others share them */
    for (pass = 0; pass < 2; pass++)
    {
        uint32_t *q = (uint32_t *)n[3];

        for (i = 0; i < count; i++, q += q[0] >> 12 & 15)
        {
            uint16_t *at = (uint16_t *)&q[1];
            unsigned size = (q[0] & 1) ? 4 : 3, wall = 0;

            if ((q[0] >> 12 & 15) == 0 || (size == 4 && (q[0] & 15) != 3))
            {
                return; /* no plain polygon: not a corner */
            }
            for (k = 0; k < size; k++)
            {
                const Point *c = &v[at[k]];

                if (pass == 0 && (at[k] >= 0x8000 || (size_t)((unsigned char *)c - rt_low_ram) >= RT_LOW_RAM_SIZE - sizeof(*c)))
                {
                    return;
                }
                wall |= is_end(c) && c->z == CORNER_MIDDLE;
                tops += pass == 0 && is_end(c) && c->z == CORNER_TOP;
                tower_tops += pass == 0 && is_tower_end(c) && c->z == CORNER_TOP;
            }
            for (k = 0; pass == 1 && k < size; k++)
            {
                /* the foot is of the slope as well, where it stays: the wall's has the high bit */
                int moves = is_end(&v[at[k]]) && (v[at[k]].z > CORNER_FOOT || (wall && v[at[k]].z == CORNER_FOOT));
                uint16_t key = at[k] | (moves ? 0x8000 : 0);
                unsigned j = 0;

                while (j < used && from[j] != key)
                {
                    j++;
                }
                if (j == used)
                {
                    Point *o = &own[used];

                    from[used++] = key;
                    *o = v[at[k]];
                    if (tower_tops != 0 && is_tower_end(o))
                    {
                        o->x += o->x > 0 ? TOWER_REACH : o->x < 0 ? -TOWER_REACH : 0;
                        o->y += o->y > 0 ? TOWER_REACH : o->y < 0 ? -TOWER_REACH : 0;
                    }
                    else if (moves)
                    {
                        int16_t *out = o->x == CORNER_SIZE || o->x == -CORNER_SIZE ? &o->x : &o->y;
                        int16_t *along = out == &o->x ? &o->y : &o->x;

                        *out += *out > 0 ? 16 : -16;
                        *along = *along > 0 ? -4 : 4;
                        o->z -= o->z == CORNER_FOOT ? 16 : 0;
                    }
                }
                at[k] = (uint16_t)j;
            }
        }
        if (pass == 0 && (tops + tower_tops != 2 || count * 4 > CORNER_POINTS))
        {
            return;
        }
    }
    n[1] = (uint32_t)own;
    corners++;
}

/* the node kinds are those of the decomp's src/main/model_walk.h */
extern "C" void rt_model_relocate(void *file)
{
    uint32_t *f = (uint32_t *)file;
    uint32_t *list;
    unsigned nodes = 0;
    static uint32_t *frames[256], *pickups[256];
    static uint32_t *models[8192];
    int frames_count = 0, pickups_count = 0, models_count = 0, money = 0;

    if (f[0] != FILE_MAGIC)
    {
        psx_log("model file: not one\n");
        return;
    }
    memset(seen, 0, sizeof(seen));
    delta = (int32_t)((uint32_t)f - FILE_ADDRESS);
    fix(&f[3]);
    fix(&f[7]); /* the level's map of cells */
    list = fix(&f[5]);
    fix_nodes(list + 1, list[0], 1);
    while (todo_count > 0)
    {
        uint32_t *n = todo[--todo_count];
        size_t at = (unsigned char *)n - rt_low_ram;
        unsigned count;

        if (n == NULL || at >= RT_LOW_RAM_SIZE || seen[at / 4])
        {
            continue;
        }
        seen[at / 4] = 1;
        nodes++;
        if ((n[0] & 0xFFFF) >> 4 >= 400 && (n[0] & 0xFFFF) >> 4 < 419 && pickups_count < 256)
        {
            pickups[pickups_count++] = n;
        }
        count = n[0] >> 24 & 0x7F;
        switch (n[0] & 0xF)
        {
            case 0:  /* a model: its points, normals and primitives */
                fix(&n[1]);
                fix(&n[2]);
                fix(&n[3]);
                if (models_count < 8192)
                {
                    models[models_count++] = n;
                }
                break;
            case 10: /* the same with a grid, drawn after the others */
                fix(&n[1]);
                fix(&n[2]);
                fix_grid(fix(&n[3]));
                break;
            case 1: /* group */
                fix_nodes(&n[6], count, 1);
                break;
            case 2: /* by distance */
                fix_nodes(&n[6], count, 3);
                break;
            case 3: /* frames */
                fix(&n[7]);
                fix_nodes(&n[8], count, 1);
                if (frames_count < 256)
                {
                    frames[frames_count++] = n;
                }
                break;
            case 4: /* moved */
                fix_nodes(&n[4], count, 1);
                break;
            case 5: /* turned */
                fix_nodes(&n[9], count, 1);
                break;
            case 9: /* chosen */
                fix(&n[2]);
                fix_nodes(&n[3], count, 1);
                break;
            case 11: /* by side */
                fix_nodes(&n[1], 2, 1);
                break;
            case 12: /* scaled */
                fix_nodes(&n[2], count, 1);
                break;
            case 14: /* animated: a model, and its clips */
                fix(&n[2]);
                fix(&n[3]);
                fix(&n[5]);
                fix_nodes(&n[1], 1, 1);
                for (unsigned i = 0; i < ((unsigned char *)n)[0x13]; i++)
                {
                    fix(&n[6 + i]);
                }
                break;
            case 15: /* a grid of heights */
                fix(&n[1]);
                fix_nodes(&n[3], count, 1);
                break;
            case 8:  /* a hull */
            case 13: /* a light or a place */
                break;
            default:
                psx_log("model file: a node of kind %u\n", (unsigned)(n[0] & 0xF));
        }
    }
    if (psx_setting("money_pickup_fix", 1))
    {
        for (int i = 0; i < frames_count; i++)
        {
            money += fix_money(frames[i]);
        }
    }
    corners = 0;
    for (int i = 0; i < models_count; i++)
    {
        fix_corner(models[i]);
    }
    rt_stinger_new_file();
    for (int i = 0; i < pickups_count; i++)
    {
        rt_stinger_node(pickups[i]);
    }
    psx_log("model file: %u nodes, %d grid pointers, %d money pickups fixed, %d Stinger darts turn, %d corners closed\n", nodes, grids, money,
            rt_stinger_darts(), corners);
    grids = 0;
}
