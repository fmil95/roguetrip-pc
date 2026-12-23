/*
 * stinger.cpp: the Stinger pickup turns (animate_stinger= in roguetrip.ini).
 * The other pickups do; in the game's data its three darts just stand there.
 * Each hangs from a node that turns and places it, and those are moved around
 * the middle of the three. tween.cpp takes care of the pictures between steps.
 */
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "rt_native.h"
#include "rt_pickups.h"

#define PICKUP_STINGER 410
#define TURN_TIME      2.5 /* seconds for one time around */
#define TICKS          60  /* a second */
#define MAX_DARTS      32

/* a node of that kind, as in the decomp's src/main/model_walk.h */
typedef struct Turn
{
    uint32_t head;
    int16_t m[3][3]; /* from the level's directions to the model's */
    int32_t pos[3];
} Turn;

static struct Dart
{
    Turn *node;
    int16_t m[3][3];
    double pos[3], middle[2];
} darts[MAX_DARTS];
static int num_darts;
static double angle;

static void find(uint32_t *n, int depth)
{
    unsigned kind = n != NULL ? n[0] & 0xF : 0, count = n != NULL ? n[0] >> 24 & 0x7F : 0;
    /* where a group's children are, or those of a node that moves them */
    uint32_t **child = (uint32_t **)(kind == 1 ? &n[6] : kind == 4 ? &n[4] : NULL);
    double x = 0, y = 0;
    int first = num_darts;

    if (child == NULL || depth > 8)
    {
        return;
    }
    for (unsigned i = 0; i < count; i++)
    {
        uint32_t *c = child[i];
        bool known = c == NULL || (c[0] & 0xFFFF) != 5; /* a turn that nothing moves yet */

        for (int k = 0; k < num_darts && !known; k++)
        {
            known = darts[k].node == (Turn *)c; /* the pickups of a level share them */
        }
        if (!known && num_darts < MAX_DARTS)
        {
            Dart *d = &darts[num_darts++];

            d->node = (Turn *)c;
            memcpy(d->m, d->node->m, sizeof(d->m));
            for (int k = 0; k < 3; k++)
            {
                d->pos[k] = d->node->pos[k];
            }
            x += d->pos[0];
            y += d->pos[1];
        }
    }
    for (int k = first; k < num_darts; k++)
    {
        darts[k].middle[0] = x / (num_darts - first);
        darts[k].middle[1] = y / (num_darts - first);
    }
    for (unsigned i = 0; i < count; i++)
    {
        find(child[i], depth + 1);
    }
}

void rt_stinger_new_file(void)
{
    num_darts = 0;
    angle = 0;
}

void rt_stinger_node(uint32_t *n)
{
    if ((n[0] & 0xFFFF) >> 4 == PICKUP_STINGER && psx_setting("animate_stinger", 1))
    {
        find(n, 0);
    }
}

int rt_stinger_darts(void)
{
    return num_darts;
}

/* Each step of the game, which took that many ticks. */
extern "C" void rtStingerStep(int ticks)
{
    const double pi = 3.14159265358979;
    double s, c;

    angle = fmod(angle + ticks * 2 * pi / (TURN_TIME * TICKS), 2 * pi);
    s = sin(angle);
    c = cos(angle);
    for (int i = 0; i < num_darts; i++)
    {
        Dart *d = &darts[i];
        double x = d->pos[0] - d->middle[0], y = d->pos[1] - d->middle[1];

        d->node->pos[0] = (int32_t)floor(d->middle[0] + x * c - y * s + 0.5);
        d->node->pos[1] = (int32_t)floor(d->middle[1] + x * s + y * c + 0.5);
        for (int k = 0; k < 3; k++)
        {
            d->node->m[k][0] = (int16_t)floor(d->m[k][0] * c - d->m[k][1] * s + 0.5);
            d->node->m[k][1] = (int16_t)floor(d->m[k][0] * s + d->m[k][1] * c + 0.5);
        }
    }
}
