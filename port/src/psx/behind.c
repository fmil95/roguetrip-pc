/*
 * behind.c: a thread that draws a picture while the game makes the next.
 *
 * Only with 60 pictures a second (tween.cpp, psx_show). Nothing else is
 * different for the game: what it asks of the GPU meanwhile waits until the
 * picture is done or, when it is only a move in VRAM, is done after it.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "psx_internal.h"

#define MOVES 64
static HANDLE thread, ready, done;
static DWORD thread_id;
static volatile LONG busy; /* a picture was given to the thread */
static CRITICAL_SECTION lock; /* of the moves put off, and the end of a picture */
static struct
{
    short r[4];
    int x, y;
} moves[MOVES];
static int num_moves;

int psx_behind_thread(void)
{
    return thread_id != 0 && GetCurrentThreadId() == thread_id;
}

/* is a picture being drawn, for any other thread? */
int psx_drawing_behind(void)
{
    return busy && !psx_behind_thread();
}

void psx_draw_finish(void)
{
    if (psx_drawing_behind())
    {
        WaitForSingleObject(done, INFINITE);
    }
}

int psx_put_off(const short *r, int x, int y)
{
    int late = 0;

    if (psx_drawing_behind())
    {
        EnterCriticalSection(&lock);
        if (busy && num_moves < MOVES)
        {
            memcpy(moves[num_moves].r, r, sizeof(moves[0].r));
            moves[num_moves].x = x;
            moves[num_moves].y = y;
            num_moves++;
            late = 1;
        }
        LeaveCriticalSection(&lock);
        if (!late)
        {
            psx_draw_finish();
        }
    }
    return late;
}

static DWORD WINAPI draw_behind(LPVOID unused)
{
    for (;;)
    {
        int i = 0, last = 0;

        WaitForSingleObject(ready, INFINITE);
        psx_draw_behind();
        while (!last)
        {
            EnterCriticalSection(&lock);
            last = i == num_moves;
            if (last)
            {
                num_moves = 0;
                busy = 0;
                SetEvent(done);
            }
            LeaveCriticalSection(&lock);
            if (!last)
            {
                psx_move_behind(moves[i].r, moves[i].x, moves[i].y);
                i++;
            }
        }
    }
}

/* psx_draw_behind (libgpu.c) has what it needs, and the last picture is done */
void psx_behind_start(void)
{
    if (thread == NULL)
    {
        InitializeCriticalSection(&lock);
        ready = CreateEventA(NULL, FALSE, FALSE, NULL);
        done = CreateEventA(NULL, TRUE, TRUE, NULL); /* stays set until there is another picture */
        thread = CreateThread(NULL, 0, draw_behind, NULL, CREATE_SUSPENDED, &thread_id);
        ResumeThread(thread);
    }
    ResetEvent(done);
    InterlockedExchange(&busy, 1);
    SetEvent(ready);
}
