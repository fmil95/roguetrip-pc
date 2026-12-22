/*
 * libetc.c: VSync and the interrupt-callback services of libetc.
 */
#include "libetc.h"
#include "psx_internal.h"

static void (*vsync_cb)(void);
static void (*vsync_cbs[8])(void);
static uint32_t last_vsync;

void psx_etc_vblank(void)
{
    int i;

    if (vsync_cb != NULL)
    {
        vsync_cb();
    }
    for (i = 0; i < 8; i++)
    {
        if (vsync_cbs[i] != NULL)
        {
            vsync_cbs[i]();
        }
    }
}

void psx_etc_reset(void)
{
    int i;

    vsync_cb = NULL;
    for (i = 0; i < 8; i++)
    {
        vsync_cbs[i] = NULL;
    }
}

static int reached(void *target)
{
    return (int32_t)(psx_vblank_count - *(uint32_t *)target) >= 0;
}

/* mode 0: wait for the next vertical blank; n > 1: wait until n blanks
 * after the previous VSync; 1: horizontal lines since the last blank;
 * negative: blanks since start. */
int VSync(int mode)
{
    uint32_t target;

    if (mode < 0)
    {
        psx_safe_point();
        return (int)psx_vblank_count;
    }
    if (mode == 1)
    {
        psx_safe_point();
        return 0;
    }
    psx_gpu_frame_drawn(); /* waiting: the frame is drawn */
    if (mode == 0)
    {
        target = psx_vblank_count + 1;
    }
    else
    {
        target = last_vsync + mode;
        if ((int32_t)(target - psx_vblank_count) <= 0)
        {
            target = psx_vblank_count + 1;
        }
    }
    if (psx_trace_on)
    {
        double t0 = psx_time();

        psx_park_until(reached, &target);
        trace_add(TR_WAIT, psx_time() - t0);
    }
    else
    {
        psx_park_until(reached, &target);
    }
    last_vsync = psx_vblank_count;
    return 0;
}

int VSyncCallback(void (*f)())
{
    vsync_cb = (void (*)(void))f;
    return 0;
}

int VSyncCallbacks(int ch, void (*f)())
{
    if (ch >= 0 && ch < 8)
    {
        vsync_cbs[ch] = (void (*)(void))f;
    }
    return 0;
}

int ResetCallback(void)
{
    psx_etc_reset();
    return 0;
}

int StopCallback(void)
{
    return 0;
}

int RestartCallback(void)
{
    return 0;
}

int CheckCallback(void)
{
    return 0;
}

static long video_mode = MODE_NTSC;

long SetVideoMode(long mode)
{
    long old = video_mode;
    video_mode = mode;
    return old;
}

long GetVideoMode(void)
{
    return video_mode;
}
