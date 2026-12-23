/*
 * trace.c: the performance tracer (trace=1 in roguetrip.ini). Once a second
 * it writes to roguetrip.log where the time went: game frames drawn, how long
 * the game itself ran and how long it waited for the vertical blank, what
 * it drew, VRAM reads (which stall the hardware renderer), the time spent
 * presenting, how late the vertical blanks came, and the memory in use. A
 * slow second is marked SLOW and, a few times at most, its frame is saved
 * as dump\slow_<vblank>.bmp, to show where in the game it happened.
 */
#include "psx_internal.h"

#include <windows.h>
#include <psapi.h>

int psx_trace_on;
volatile double psx_disp_time;

static CRITICAL_SECTION lock;
static double start, last_frame;
static uint32_t start_vblank;
static TraceCounts now_counts;

void trace_init(void)
{
    psx_trace_on = psx_setting("trace", 0) != 0;
    if (!psx_trace_on)
    {
        return;
    }
    InitializeCriticalSection(&lock);
    psx_log("trace: on (trace=1); one line a second; times in ms\n");
}

void trace_add(int what, double secs)
{
    EnterCriticalSection(&lock);
    now_counts.n[what]++;
    now_counts.t[what] += secs;
    if (secs > now_counts.max[what])
    {
        now_counts.max[what] = secs;
    }
    LeaveCriticalSection(&lock);
}

void trace_count(int what, int n)
{
    EnterCriticalSection(&lock);
    now_counts.n[what] += n;
    LeaveCriticalSection(&lock);
}

void trace_frame(void)
{
    double t = psx_time();

    if (last_frame != 0)
    {
        trace_add(TR_FRAME, t - last_frame);
    }
    last_frame = t;
}

/* On the vertical blank thread, after each present: a line every second.
 * Returns whether this second was slow and its frame should be saved. */
int trace_vblank(void)
{
    static int saved, normal_since = 1;
    TraceCounts c;
    PROCESS_MEMORY_COUNTERS mem;
    double t = psx_time(), secs = t - start;
    uint32_t blanks = psx_vblank_count - start_vblank;
    int slow, save = 0;

    if (start == 0)
    {
        start = t; /* the clock starts after trace_init */
        start_vblank = psx_vblank_count;
        return 0;
    }
    if (secs < 1.0)
    {
        return 0;
    }
    EnterCriticalSection(&lock);
    c = now_counts;
    memset(&now_counts, 0, sizeof(now_counts));
    LeaveCriticalSection(&lock);
    start = t;
    start_vblank = psx_vblank_count;

    memset(&mem, 0, sizeof(mem));
    mem.cb = sizeof(mem);
    GetProcessMemoryInfo(GetCurrentProcess(), &mem, sizeof(mem));

    /* the game draws at 30 or 60 frames a second */
    slow = c.n[TR_FRAME] < 25 || c.max[TR_FRAME] > 0.1 || blanks < 55;
    psx_log("trace v%u%s: %d frames (longest %.0f) in %.0f, %u blanks | game ran %.0f, waited %.0f |"
            " %d tris %d rects %d lines %d fills | load %d, move %d, store %d (%.1f, longest %.1f),"
            " scanout %d (%.1f) | present %.1f (longest %.1f) | new frame shown after %.1f (longest %.1f) |"
            " blank late by up to %.1f | %u MB\n",
            (unsigned)psx_vblank_count, slow ? " SLOW" : "", c.n[TR_FRAME], c.max[TR_FRAME] * 1000, secs * 1000,
            (unsigned)blanks, (secs - c.t[TR_WAIT]) * 1000, c.t[TR_WAIT] * 1000, c.n[TR_TRI], c.n[TR_RECT],
            c.n[TR_LINE], c.n[TR_FILL], c.n[TR_LOAD], c.n[TR_MOVE], c.n[TR_STORE], c.t[TR_STORE] * 1000,
            c.max[TR_STORE] * 1000, c.n[TR_SCANOUT], c.t[TR_SCANOUT] * 1000, c.t[TR_PRESENT] * 1000,
            c.max[TR_PRESENT] * 1000, c.n[TR_SHOW] ? c.t[TR_SHOW] * 1000 / c.n[TR_SHOW] : 0.0,
            c.max[TR_SHOW] * 1000, c.max[TR_LATE] * 1000, (unsigned)(mem.WorkingSetSize >> 20));
    if (psx_exact_draw)
    {
        psx_log("trace: stable geometry: %d polygons exact, %d rounded\n", c.n[TR_EXACT], c.n[TR_ROUNDED]);
    }
    if (slow && normal_since && saved < 40)
    {
        saved++;
        save = 1;
    }
    normal_since = !slow;
    return save;
}
