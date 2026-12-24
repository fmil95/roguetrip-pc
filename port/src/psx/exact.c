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
#include <emmintrin.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "psx_internal.h"

int psx_exact_on, psx_exact_draw, psx_fps60;

typedef struct
{
    uint32_t tag; /* what is not in the slot's own number of the address, the scale and the frame */
    uint32_t word;
    float x, y, z;
} Slot;

/* One for each word of the game's image, as its packets, tween.cpp's and what they are made
 * from are all in it: any two that shared a slot would lose vertices to each other, and
 * polygons drawn with rounded corners leave lines between them and the ones next to them.
 * The stack, where polygons are also made, has slots of its own. */
#define OTHERS (1 << 18)
static Slot others[OTHERS]; /* by address, 1 MB of consecutive words */
static Slot *slots;
static uint32_t image, image_size;
static uint32_t frame = 2;
#define ADDR_TAG(p) ((uint32_t)(size_t)(p) >> 20) /* what the slot does not say: 12 bits */
#define ADDR_BITS   4095
#define SCALE_BITS  (127 << 12) /* up to PSX_EXACT_FIXED + PSX_EXACT_BEHIND + 16 */
#define TAG(p, f)   (ADDR_TAG(p) | (f) << 19)

/* the game's image is at `base`; called before anything is projected */
void psx_exact_init(const void *base, uint32_t size)
{
    slots = calloc(size / 4 + 1, sizeof(*slots)); /* only the pages used take memory */
    if (slots != NULL)
    {
        image = (uint32_t)(size_t)base;
        image_size = size;
    }
}

static __forceinline Slot *slot(const void *p)
{
    uint32_t at = (uint32_t)(size_t)p - image;

    return at < image_size ? &slots[at >> 2] : &others[((uint32_t)(size_t)p >> 2) & (OTHERS - 1)];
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
        s->tag = TAG(p, frame) | (uint32_t)e->scale << 12;
        s->word = word;
        s->x = e->x;
        s->y = e->y;
        s->z = e->z;
    }
    else if ((s->tag & ADDR_BITS) == ADDR_TAG(p))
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
        e->scale = (int)(s->tag >> 12 & 127);
        e->ok = 1;
    }
    return e->ok;
}

void psx_exact_soon(const void *p)
{
    const char *s;
    int i;

    if (psx_exact_on)
    {
        s = (const char *)slot(p);
        for (i = 0; i < 5; i++) /* 13 words, of a quad with textures and colors */
        {
            _mm_prefetch(s + i * 64, _MM_HINT_T0);
        }
    }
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

void psx_exact_moved_by(const void *dst, const void *src, float dx, float dy)
{
    uint32_t was = *(const uint32_t *)src, now = *(const uint32_t *)dst;
    PsxExact e;

    psx_exact_load(src, was, &e);
    e.x += dx;
    e.y += dy;
    e.word = now;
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
