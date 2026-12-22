/*
 * vsync.c: the monitor's vertical blank, as a clock for the emulated one.
 *
 * With vsync on, every frame reaches the screen at a vertical blank of
 * the monitor. If the game's 59.94 Hz blank ran on its own timer, the two
 * would drift apart and frames would stay up for one or three refreshes
 * instead of two. A thread waits for the monitor's blanks here
 * (IDXGIOutput::WaitForVBlank) and reports them, every n-th one when the
 * monitor runs at a multiple of 60 Hz, so the game's blank falls on the
 * monitor's. When the monitor is at no such rate, or its blanks cannot
 * be had, vsync_ticking() says so and the timer is used.
 *
 * The rate comes from the monitor's display mode, not from timing the
 * blanks: this thread sometimes wakes late while the game loads, and a
 * measured rate wandered across the limits, switching between the two.
 */
#define COBJMACROS
#include <windows.h>
#include <dxgi.h>
#include <math.h>

#include "psx_internal.h"

static HWND vs_window;
static HANDLE vs_event;              /* set at each reported blank */
static volatile LONG vs_tick;        /* a blank is waiting to be taken */
static volatile LONG vs_good;        /* the monitor's rate suits */
static volatile LONG vs_stop;

/* The output (monitor) the window is on, or NULL; its device name in name. */
static IDXGIOutput *find_output(IDXGIFactory1 *factory, HMONITOR monitor, WCHAR *name, int size)
{
    IDXGIAdapter1 *adapter;
    UINT a, o;

    for (a = 0; IDXGIFactory1_EnumAdapters1(factory, a, &adapter) == S_OK; a++)
    {
        IDXGIOutput *output;

        for (o = 0; IDXGIAdapter1_EnumOutputs(adapter, o, &output) == S_OK; o++)
        {
            DXGI_OUTPUT_DESC desc;

            if (SUCCEEDED(IDXGIOutput_GetDesc(output, &desc)) && desc.Monitor == monitor)
            {
                lstrcpynW(name, desc.DeviceName, size);
                IDXGIAdapter1_Release(adapter);
                return output;
            }
            IDXGIOutput_Release(output);
        }
        IDXGIAdapter1_Release(adapter);
    }
    return NULL;
}

static DWORD WINAPI vsync_thread(LPVOID unused)
{
    IDXGIFactory1 *factory = NULL;
    IDXGIOutput *output = NULL;
    HMONITOR monitor = NULL;
    WCHAR name[32] = {0};
    int every = 1, count = 0, checked = 0, told = -1, told_hz = -1;

    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&factory)))
    {
        return 0;
    }
    while (!vs_stop)
    {
        /* follow the window to another monitor, and the monitor to another mode */
        if (checked-- <= 0)
        {
            HMONITOR m = MonitorFromWindow(vs_window, MONITOR_DEFAULTTONEAREST);
            DEVMODEW dm;

            checked = 60;
            if (m != monitor || output == NULL)
            {
                if (output != NULL)
                {
                    IDXGIOutput_Release(output);
                }
                monitor = m;
                output = find_output(factory, monitor, name, sizeof(name) / sizeof(name[0]));
                told = -1;
                InterlockedExchange(&vs_good, 0);
            }
            memset(&dm, 0, sizeof(dm));
            dm.dmSize = sizeof(dm);
            if (output != NULL && EnumDisplaySettingsW(name, ENUM_CURRENT_SETTINGS, &dm) &&
                dm.dmDisplayFrequency > 1)
            {
                /* 59 stands for 59.94 Hz */
                double rate = dm.dmDisplayFrequency % 60 == 59 ? (dm.dmDisplayFrequency + 1) / 1.001
                                                                : (double)dm.dmDisplayFrequency;
                int n = (int)floor(rate / 59.94 + 0.5);
                LONG good = n >= 1 && n <= 4 && fabs(rate / n - 59.94) < 1.0;

                if (good && n != every)
                {
                    every = n;
                    count = 0;
                }
                InterlockedExchange(&vs_good, good);
                if (told != good || told_hz != (int)dm.dmDisplayFrequency)
                {
                    told = good;
                    told_hz = (int)dm.dmDisplayFrequency;
                    if (good)
                    {
                        psx_log("vsync: monitor at %.2f Hz, the game's refresh follows it\n", rate);
                    }
                    else
                    {
                        psx_log("vsync: monitor at %.2f Hz, not a multiple of 60: the game's 30 frames a second "
                                "cannot be shown evenly (choose a 60 Hz resolution)\n",
                                rate);
                    }
                }
            }
        }
        if (output == NULL || FAILED(IDXGIOutput_WaitForVBlank(output)))
        {
            InterlockedExchange(&vs_good, 0);
            Sleep(100);
            checked = 0;
            continue;
        }
        if (++count >= every)
        {
            count = 0;
            InterlockedExchange(&vs_tick, 1);
            SetEvent(vs_event);
        }
    }
    if (output != NULL)
    {
        IDXGIOutput_Release(output);
    }
    IDXGIFactory1_Release(factory);
    return 0;
}

void vsync_start(void *window, void *wake)
{
    vs_window = (HWND)window;
    vs_event = (HANDLE)wake;
    CloseHandle(CreateThread(NULL, 0, vsync_thread, NULL, 0, NULL));
}

int vsync_ticking(void)
{
    return vs_good != 0;
}

int vsync_take_tick(void)
{
    return InterlockedExchange(&vs_tick, 0) != 0;
}
