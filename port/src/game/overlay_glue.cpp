/*
 * overlay_glue.cpp: the running overlay, and the memory the game used by
 * address (port/include/rt_pc.h).
 */
#include <stdlib.h>
#include <string.h>

#include "rt_native.h"

typedef void (*OverlayFn)(void);

typedef struct Overlay
{
    const char *name;
    const OverlayFn *calls;
    int *begin, *end;     /* its variables */
    unsigned char *clean; /* their initial values */
} Overlay;

#include "overlay_table.inc"

extern "C"
{

__declspec(align(16)) unsigned char rt_low_ram[RT_LOW_RAM_SIZE];
__declspec(align(16)) unsigned char rt_scratchpad[0x400];

/* what overlay_calls.asm jumps through */
OverlayFn rt_overlay_fn[OVERLAY_CALLS];

/* The game calls a function that the running overlay does not have. On the
 * PS1 that ran whatever code was at the address. */
static void missing(void)
{
    psx_log("overlay: call to a function the running overlay does not have\n");
}

/* Its variables as they are in the file on the disc: on the PS1, loading an
 * overlay brought them back. */
void rt_overlay_load(const char *path)
{
    const char *slash = strrchr(path, '\\');
    const char *name = slash != NULL ? slash + 1 : path;

    for (size_t i = 0; i < sizeof(overlays) / sizeof(overlays[0]); i++)
    {
        Overlay *o = &overlays[i];
        size_t size = (unsigned char *)o->end - (unsigned char *)o->begin;

        if (o->clean == NULL)
        {
            /* the first load, before any overlay has run */
            o->clean = (unsigned char *)malloc(size);
            memcpy(o->clean, o->begin, size);
        }
        if (_stricmp(o->name, name) == 0)
        {
            memcpy(o->begin, o->clean, size);
            for (int k = 0; k < OVERLAY_CALLS; k++)
            {
                rt_overlay_fn[k] = o->calls[k] != NULL ? o->calls[k] : missing;
            }
            psx_log("overlay: %s\n", o->name);
        }
    }
}

/* A debugging aid: level=0 to 11 starts that level, whatever is chosen. */
int rt_test_level(int level)
{
    int n = psx_setting("level", -1);

    return n >= 0 && n < 12 && level >= 0 && level < 12 ? n : level;
}

int rt_skip_intros(void)
{
    return psx_setting("skip_intros", 0);
}

int rt_fps_limit(void)
{
    static int limit;

    if (limit == 0)
    {
        limit = psx_setting("fps_limit", 20) >= 60 ? 60 : 20;
    }
    return limit;
}

int rt_credits_music(void)
{
    return psx_setting("credits_music", 1) != 0;
}

int rt_minimap_upgraders(void)
{
    return psx_setting("minimap_upgraders", 1) != 0;
}

int rt_start_car(void)
{
    int n = psx_setting("start_car", 0);

    return n >= 0 && n < 17 && n != 11 ? n : 0; /* 11 is not on the disc */
}

int rt_start_level(void)
{
    int n = psx_setting("start_level", 0);

    if (rt_start_car() == 14)
    {
        return 11; /* Big Daddy's model and movement are in NUKE.BIN */
    }
    return n >= 0 && n < 12 ? n : 0;
}

} /* extern "C" */
