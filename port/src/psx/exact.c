/*
 * exact.c: stable geometry (stable_geometry=1).
 *
 * The GTE rounds a projected vertex to a whole pixel and drops its depth, so
 * on the PS1 models wobble and textures bend. Here each vertex the GTE
 * projects also keeps its exact position and depth, on the side: when its
 * packed x, y word is stored, they are remembered for that address and that
 * value, and the polygon decoder (libgpu.c) asks for them by the address of
 * the packet's word. The game's own data is never changed, and a word nobody
 * projected (a sprite, the HUD) simply has none, but for the names over things
 * in the level (tween.cpp).
 */
#include <stddef.h>
#include <string.h>

#include "psx_internal.h"

int psx_exact_on, psx_exact_draw, psx_fps60;

typedef struct
{
    uint32_t tag; /* what is not in the slot's own number of the address, the scale and the frame */
    uint32_t word;
    float x, y, z;
} Slot;

/* By address: 16 MB of consecutive words without two sharing a slot (both of the
 * buffers that the game makes its primitives in, and tween.cpp's). */
#define SLOTS (1 << 22)
static Slot slots[SLOTS];
static uint32_t frame = 2;
#define ADDR_TAG(p) ((uint32_t)(size_t)(p) >> 23) /* what the slot does not say: 9 bits */
#define SCALE_BITS  (63 << 9) /* up to PSX_EXACT_BEHIND + 16 */
#define TAG(p, f)   (ADDR_TAG(p) | (f) << 15)

static Slot *slot(const void *p)
{
    return &slots[((uint32_t)(size_t)p >> 2) & (SLOTS - 1)];
}

/* The display switched: what was stored two frames ago is forgotten. */
void psx_exact_frame(void)
{
    frame++;
}

void psx_exact_store(const void *p, uint32_t word, const PsxExact *e)
{
    Slot *s;

    if (!psx_exact_on)
    {
        return;
    }
    s = slot(p);
    if (e->ok && e->word == word)
    {
        s->tag = TAG(p, frame) | (uint32_t)e->scale << 9;
        s->word = word;
        s->x = e->x;
        s->y = e->y;
        s->z = e->z;
    }
    else if ((s->tag & 511) == ADDR_TAG(p))
    {
        s->tag = 0;
    }
}

int psx_exact_load(const void *p, uint32_t word, PsxExact *e)
{
    const Slot *s;
    uint32_t tag;

    e->ok = 0;
    if (!psx_exact_on)
    {
        return 0;
    }
    s = slot(p);
    tag = s->tag & ~SCALE_BITS;
    if (s->word == word && (tag == TAG(p, frame) || tag == TAG(p, frame - 1)))
    {
        e->x = s->x;
        e->y = s->y;
        e->z = s->z;
        e->word = word;
        e->scale = (int)(s->tag >> 9 & 63);
        e->ok = 1;
    }
    return e->ok;
}

void psx_exact_copy(const void *dst, const void *src)
{
    PsxExact e;

    psx_exact_load(src, *(const uint32_t *)src, &e);
    psx_exact_store(dst, *(const uint32_t *)dst, &e);
}

void psx_exact_moved(const void *dst, const void *src)
{
    uint32_t was = *(const uint32_t *)src, now = *(const uint32_t *)dst;
    PsxExact e;

    psx_exact_load(src, was, &e);
    psx_exact_move(&e, was, now);
    psx_exact_store(dst, now, &e);
}

int psx_exact_enabled(void)
{
    return psx_exact_draw;
}

int psx_exact_has(const void *p)
{
    PsxExact e;

    return psx_exact_draw && psx_exact_load(p, *(const uint32_t *)p, &e);
}

float psx_exact_depth(const void *p)
{
    PsxExact e;

    return psx_exact_draw && psx_exact_load(p, *(const uint32_t *)p, &e) ? e.z : 0;
}

/* The game moved a vertex held in a register by whole pixels. */
void psx_exact_move(PsxExact *e, uint32_t was, uint32_t now)
{
    if (e->ok && e->word == was)
    {
        e->x += (int16_t)now - (int16_t)was;
        e->y += (int16_t)(now >> 16) - (int16_t)(was >> 16);
        e->word = now;
    }
}
