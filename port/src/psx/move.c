/*
 * move.c: primitives for a picture between two of the game's steps.
 *
 * What the step drew besides models (smoke, sparks) is copied from its picture.
 * A vertex with an exact position (exact.c) has its place from the camera
 * again, and so where it is once the camera is somewhere else.
 */
#include <math.h>
#include <string.h>

#include "psx_internal.h"

static uint32_t limited(float x, float y)
{
    int ix = (int)floorf(x), iy = (int)floorf(y);

    ix = ix < -1024 ? -1024 : ix > 1023 ? 1023 : ix;
    iy = iy < -1024 ? -1024 : iy > 1023 ? 1023 : iy;
    return (uint32_t)(ix & 0xFFFF) | (uint32_t)iy << 16;
}

static void vertex(uint32_t *dst, const uint32_t *src, const PsxMove *m)
{
    PsxExact e;
    float v[3], o[3];
    int i;

    *dst = *src;
    if (m != NULL && psx_exact_load(src, *src, &e))
    {
        v[0] = (e.x - m->x) * e.z / m->h;
        v[1] = (e.y - m->y) * e.z / m->h;
        v[2] = e.z;
        for (i = 0; i < 3; i++)
        {
            o[i] = m->m[i][0] * v[0] + m->m[i][1] * v[1] + m->m[i][2] * v[2] + m->t[i];
        }
        if (o[2] > -1.0f / 64 && o[2] < 1.0f / 64)
        {
            o[2] = o[2] < 0 ? -1.0f / 64 : 1.0f / 64;
        }
        e.x = m->x + o[0] * m->h / o[2];
        e.y = m->y + o[1] * m->h / o[2];
        e.z = o[2];
        *dst = limited(e.x, e.y);
        e.word = *dst;
    }
    else
    {
        psx_exact_load(src, *src, &e);
    }
    psx_exact_store(dst, *dst, &e);
}

static uint32_t corner(uint32_t w, int dx, int dy)
{
    return (w & 0xFF000000) | (((w & 0x3FF) + dx) & 0x3FF) | ((((w >> 10) + dy) & psx_vram_ymask) << 10);
}

void psx_move_prim(unsigned int *dst, const unsigned int *src, int len, const PsxMove *move, int dx, int dy)
{
    int i = 0, k;

    memcpy(dst, src, len * 4);
    while (i < len)
    {
        uint32_t w = src[i], op = w >> 24;

        if (op >= 0x20 && op < 0x40)
        {
            int n = op & 0x08 ? 4 : 3;

            for (k = 0; k < n; k++)
            {
                i += k == 0 || (op & 0x10); /* its color */
                if (i < len)
                {
                    vertex((uint32_t *)&dst[i], (const uint32_t *)&src[i], move);
                }
                i += op & 0x04 ? 2 : 1;
            }
        }
        else if (op >= 0x40 && op < 0x60)
        {
            if (op & 0x08)
            {
                return; /* a line of many, and nothing after it */
            }
            for (k = 0; k < 2; k++)
            {
                i += k == 0 || (op & 0x10);
                if (i < len)
                {
                    vertex((uint32_t *)&dst[i], (const uint32_t *)&src[i], move);
                }
                i++;
            }
        }
        else if (op >= 0x60 && op < 0x80)
        {
            vertex((uint32_t *)&dst[i + 1], (const uint32_t *)&src[i + 1], NULL);
            i += 2 + ((op & 0x04) != 0) + ((op & 0x18) == 0);
        }
        else if (op == 0x02)
        {
            i += 3;
        }
        else if (op == 0x80)
        {
            i += 4;
        }
        else
        {
            if (op == 0xE3 || op == 0xE4)
            {
                dst[i] = corner(w, dx, dy);
            }
            else if (op == 0xE5)
            {
                dst[i] = 0xE5000000 | ((w + dx) & 0x7FF) | ((((w >> 11) + dy) & 0x7FF) << 11);
            }
            i++;
        }
    }
}

void psx_shift_prim(unsigned int *dst, const unsigned int *src, int len, float dx, float dy, float z)
{
    uint32_t op = src[0] >> 24;
    int sprite = op >= 0x60 && op < 0x80;
    int n = sprite ? 1 : op >= 0x20 && op < 0x40 ? (op & 0x08 ? 4 : 3) : 0;
    int step = sprite ? 1 : 1 + ((op & 0x04) != 0) + ((op & 0x10) != 0), k;

    memmove(dst, src, len * 4);
    for (k = 0; k < n; k++)
    {
        int i = 1 + k * step;
        uint32_t was = src[i];
        PsxExact e;

        if (!psx_exact_load(&src[i], was, &e))
        {
            e.x = (int16_t)was;
            e.y = (int16_t)(was >> 16);
        }
        e.x += dx;
        e.y += dy;
        e.z = z;
        e.scale = 0; /* it shows through anything */
        e.ok = 1;
        dst[i] = e.word = limited(e.x + 0.5f, e.y + 0.5f);
        psx_exact_store(&dst[i], dst[i], &e);
    }
}
