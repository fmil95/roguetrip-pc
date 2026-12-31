/*
 * platform.c: the window, the 60 Hz clock, configuration and the start of
 * the game.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <dbghelp.h>
#include <ctype.h>
#include <stdlib.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "disc.h"
#include "psx_internal.h"
#include "psxpc.h"

#define GAME_TITLE "Rogue Trip: Vacation 2012"

/* What primitive links are offsets from (libgpu.h). */
__declspec(dllexport) u_char *psx_prim_base;

/* ---- logging ------------------------------------------------------------- */

static FILE *log_file;

void psx_log(const char *fmt, ...)
{
    va_list ap;
    char buf[1024];

    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    OutputDebugStringA(buf);
    if (log_file != NULL)
    {
        fputs(buf, log_file);
        fflush(log_file);
    }
}

static HWND window;
static int display_changed; /* the fullscreen mode is set */

/* Every way out of the game: puts the desktop's own display mode back. */
static void quit(UINT code)
{
    if (display_changed)
    {
        ChangeDisplaySettingsExA(NULL, NULL, NULL, 0, NULL);
    }
    psx_shot_finish();
    ExitProcess(code);
}

void psx_quit(void)
{
    quit(0);
}

void psx_fatal(const char *fmt, ...)
{
    va_list ap;
    char buf[1024];

    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    psx_log("FATAL: %s\n", buf);
    if (display_changed)
    {
        /* so that the message can be seen */
        ChangeDisplaySettingsExA(NULL, NULL, NULL, 0, NULL);
        display_changed = 0;
        ShowWindow(window, SW_MINIMIZE);
    }
    MessageBoxA(NULL, buf, GAME_TITLE, MB_ICONERROR | MB_OK);
    quit(1);
}

/* ---- configuration -------------------------------------------------------- */

static char base_dir[MAX_PATH];
static char disc_path[MAX_PATH];

const char *psx_base_dir(void)
{
    return base_dir;
}

const char *psx_disc_path(void)
{
    return disc_path;
}

static void trim(char *s)
{
    char *e = s + strlen(s);
    while (e > s && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t' || e[-1] == '"'))
    {
        *--e = 0;
    }
}

static int dump_frames; /* dump=N: save the screen every N vertical blanks */
/* Video settings (written by launcher.exe):
 *   display=windowed | fullscreen | borderless | horplus (borderless, with a wider 3D view)
 *   resolution=WIDTHxHEIGHT@HZ  window client size, or the monitor's mode in fullscreen
 *                               and borderless
 *   renderer=software | hardware */
enum
{
    DISPLAY_WINDOWED,
    DISPLAY_FULLSCREEN,
    DISPLAY_BORDERLESS
};
/* What is not in roguetrip.ini is as the launcher has it at first (its main.c). */
static int display_mode = DISPLAY_BORDERLESS;
static int res_w = 960, res_h = 720, res_hz = 0; /* the display's own, when not given */
static int res_given; /* resolution= was in the settings */
static int horplus;  /* display=horplus, or horplus=1 with any display= */
static int render_hw = 1;    /* renderer=hardware (the default) or software */
static int render_scale = 0; /* scale=: VRAM resolution for it, 0 = from the screen */
int psx_wide_w;
int psx_vram_h = 512;
int psx_vram_ymask = 511;
int psx_opt_pillarbox = -1; /* not given: on in fullscreen, off elsewhere */
int psx_opt_dither = 0;
int psx_opt_vsync = 1;
int psx_opt_bilinear = 1;
int psx_opt_filter = 1;
int psx_opt_antialias = 8;
/* The disc image is the first command-line argument, else disc= in roguetrip.ini, else what is in the disk folder. */
static void load_config(int argc, char **argv)
{
    char path[MAX_PATH];
    char disc[MAX_PATH] = "";
    DEVMODEA cur;
    int wide = 1; /* display=horplus */
    char line[1024];
    FILE *f;
    char *p;

    GetModuleFileNameA(NULL, base_dir, sizeof(base_dir));
    p = strrchr(base_dir, '\\');
    if (p != NULL)
    {
        p[1] = 0;
    }

    snprintf(path, sizeof(path), "%sroguetrip.log", base_dir);
    log_file = fopen(path, "w");
    psx_log("build: %s\n", PSX_BUILD);

    if (argc > 1)
    {
        snprintf(disc, sizeof(disc), "%s", argv[1]);
    }
    memset(&cur, 0, sizeof(cur));
    cur.dmSize = sizeof(cur);
    if (EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, &cur))
    {
        res_w = cur.dmPelsWidth;
        res_h = cur.dmPelsHeight;
        res_hz = cur.dmDisplayFrequency;
    }
    psx_exact_draw = 1;
    snprintf(path, sizeof(path), "%sroguetrip.ini", base_dir);
    f = fopen(path, "r");
    if (f != NULL)
    {
        while (fgets(line, sizeof(line), f) != NULL)
        {
            trim(line);
            if (disc[0] == 0 && strncmp(line, "disc=", 5) == 0)
            {
                snprintf(disc, sizeof(disc), "%s", line + 5);
            }
            if (strncmp(line, "dump=", 5) == 0)
            {
                dump_frames = atoi(line + 5);
            }
            if (strncmp(line, "display=", 8) == 0)
            {
                wide = 0;
                if (_stricmp(line + 8, "fullscreen") == 0)
                {
                    display_mode = DISPLAY_FULLSCREEN;
                }
                else if (_stricmp(line + 8, "borderless") == 0)
                {
                    display_mode = DISPLAY_BORDERLESS;
                }
                else if (_stricmp(line + 8, "horplus") == 0)
                {
                    display_mode = DISPLAY_BORDERLESS;
                    wide = 1;
                }
                else
                {
                    display_mode = DISPLAY_WINDOWED;
                }
            }
            if (strncmp(line, "horplus=", 8) == 0 && atoi(line + 8) != 0)
            {
                horplus = 1;
            }
            if (strncmp(line, "resolution=", 11) == 0)
            {
                int w = 0, h = 0, hz = 0;
                if (sscanf(line + 11, "%dx%d@%d", &w, &h, &hz) >= 2 && w >= 320 && h >= 240)
                {
                    res_w = w;
                    res_h = h;
                    res_hz = hz;
                    res_given = 1;
                }
            }
            if (strncmp(line, "renderer=", 9) == 0)
            {
                render_hw = _stricmp(line + 9, "hardware") == 0;
            }
            if (strncmp(line, "scale=", 6) == 0)
            {
                render_scale = atoi(line + 6);
            }
            if (strncmp(line, "pillarbox=", 10) == 0)
            {
                psx_opt_pillarbox = atoi(line + 10) != 0;
            }
            if (strncmp(line, "dither=", 7) == 0)
            {
                psx_opt_dither = atoi(line + 7) != 0;
            }
            if (strncmp(line, "vsync=", 6) == 0)
            {
                psx_opt_vsync = atoi(line + 6) != 0;
            }
            if (strncmp(line, "scaling=", 8) == 0)
            {
                psx_opt_bilinear = _stricmp(line + 8, "bilinear") == 0;
            }
            if (strncmp(line, "filter=", 7) == 0)
            {
                psx_opt_filter = _stricmp(line + 7, "bilinear") == 0;
            }
            if (strncmp(line, "antialias=", 10) == 0)
            {
                int n = atoi(line + 10);
                psx_opt_antialias = n >= 8 ? 8 : n >= 4 ? 4 : n >= 2 ? 2 : 0;
            }
            if (strncmp(line, "stable_geometry=", 16) == 0)
            {
                psx_exact_draw = atoi(line + 16) != 0;
            }
        }
        fclose(f);
    }
    if (psx_opt_pillarbox < 0)
    {
        psx_opt_pillarbox = display_mode == DISPLAY_FULLSCREEN;
    }
    horplus = horplus || wide;
    disc_make_folder(base_dir);
    if (!disc_find(base_dir, disc, disc_path, sizeof(disc_path)))
    {
        psx_fatal("%s", DISC_MISSING);
    }
}

/* ---- Hor+ -------------------------------------------------------------------- */

/* The monitor a borderless window goes to: the one the cursor was on at start. */
static RECT start_monitor(void)
{
    static POINT pt;
    static int known;
    MONITORINFO mi;

    if (!known)
    {
        GetCursorPos(&pt);
        known = 1;
    }
    mi.cbSize = sizeof(mi);
    GetMonitorInfoA(MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY), &mi);
    return mi.rcMonitor;
}

/* The width of the 3D view: the height stays 240, and the pixels square. */
static void wide_init(void)
{
    int w = res_w, h = res_h;

    if (!horplus)
    {
        return;
    }
    if (display_mode == DISPLAY_BORDERLESS && !res_given)
    {
        RECT rc = start_monitor();

        w = rc.right - rc.left;
        h = rc.bottom - rc.top;
    }
    w = (240 * w + h) / (2 * h) * 2;
    if (w <= 320)
    {
        psx_log("hor+: the screen is not wider than 4:3\n");
        return;
    }
    /* the PS1's limit for a polygon is 1023 pixels */
    psx_wide_w = w > 960 ? 960 : w;
    /* the two buffers side by side when they fit, else one above the other */
    psx_vram_h = psx_wide_w <= 512 ? 768 : 1008;
    psx_vram_ymask = 1023;
    psx_log("hor+: a view of %dx240\n", psx_wide_w);
}

PSXAPI int psx_wide_width(void)
{
    return psx_wide_w != 0 ? psx_wide_w : 320;
}

PSXAPI void psx_wide_buffer(int i, int *x, int *y)
{
    int side = psx_wide_w <= 512;

    *x = side ? i * 512 : 0;
    *y = 512 + (side ? 0 : i * 256);
}

void psx_fit(int cw, int ch, int w, int h, int *vx, int *vy, int *vw, int *vh)
{
    int aw = 4, ah = 3, fill = !psx_opt_pillarbox;

    if (psx_wide_w != 0 && w == psx_wide_w)
    {
        /* made for this window: fills it but for a rounding error */
        int off = abs(cw * h - ch * w);

        aw = w;
        ah = h;
        fill = fill || off <= ch * w / 50;
    }
    *vw = cw;
    *vh = fill ? ch : cw * ah / aw;
    if (*vh > ch)
    {
        *vh = ch;
        *vw = ch * aw / ah;
    }
    *vx = (cw - *vw) / 2;
    *vy = (ch - *vh) / 2;
}

/* ---- window (hardware thread) ---------------------------------------------- */

static BITMAPINFO frame_info;
static uint32_t frame_pixels[1024 * 512];
static int frame_w = 320, frame_h = 240;

static void paint(HDC dc)
{
    RECT rc;
    int cw, ch, w, h, x, y;

    GetClientRect(window, &rc);
    cw = rc.right;
    ch = rc.bottom;
    psx_fit(cw, ch, frame_w, frame_h, &x, &y, &w, &h);
    PatBlt(dc, 0, 0, cw, y, BLACKNESS);
    PatBlt(dc, 0, y + h, cw, ch - y - h, BLACKNESS);
    PatBlt(dc, 0, y, x, h, BLACKNESS);
    PatBlt(dc, x + w, y, cw - x - w, h, BLACKNESS);
    frame_info.bmiHeader.biWidth = frame_w;
    frame_info.bmiHeader.biHeight = -frame_h;
    SetStretchBltMode(dc, psx_opt_bilinear ? HALFTONE : COLORONCOLOR);
    SetBrushOrgEx(dc, 0, 0, NULL);
    StretchDIBits(dc, x, y, w, h, 0, 0, frame_w, frame_h, frame_pixels, &frame_info, DIB_RGB_COLORS, SRCCOPY);
}

/* What paint() shows, without the black around it, for shot.c. */
static void take_shot(HDC dc)
{
    BITMAPINFO info = frame_info;
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bitmap = NULL;
    HGDIOBJ old;
    void *pixels;
    RECT rc;
    int x, y, w, h;

    GetClientRect(window, &rc);
    psx_fit(rc.right, rc.bottom, frame_w, frame_h, &x, &y, &w, &h);
    if (mem != NULL && w > 0 && h > 0)
    {
        info.bmiHeader.biWidth = w;
        info.bmiHeader.biHeight = -h;
        bitmap = CreateDIBSection(mem, &info, DIB_RGB_COLORS, &pixels, NULL, 0);
    }
    if (bitmap != NULL)
    {
        old = SelectObject(mem, bitmap);
        SetStretchBltMode(mem, psx_opt_bilinear ? HALFTONE : COLORONCOLOR);
        SetBrushOrgEx(mem, 0, 0, NULL);
        StretchDIBits(mem, 0, 0, w, h, 0, 0, frame_w, frame_h, frame_pixels, &frame_info, DIB_RGB_COLORS, SRCCOPY);
        GdiFlush();
        psx_shot_take(pixels, w * 4, w, h);
        SelectObject(mem, old);
        DeleteObject(bitmap);
    }
    DeleteDC(mem);
}

/* Exclusive fullscreen: switches the display to the chosen mode. */
static int set_fullscreen_mode(void)
{
    DEVMODEA dm;

    memset(&dm, 0, sizeof(dm));
    dm.dmSize = sizeof(dm);
    dm.dmPelsWidth = res_w;
    dm.dmPelsHeight = res_h;
    dm.dmBitsPerPel = 32;
    dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
    if (res_hz > 0)
    {
        dm.dmDisplayFrequency = res_hz;
        dm.dmFields |= DM_DISPLAYFREQUENCY;
    }
    display_changed = ChangeDisplaySettingsExA(NULL, &dm, NULL, CDS_FULLSCREEN, NULL) == DISP_CHANGE_SUCCESSFUL;
    return display_changed;
}

const char *psx_ini_path(void)
{
    static char path[MAX_PATH];

    snprintf(path, sizeof(path), "%sroguetrip.ini", base_dir);
    return path;
}

PSXAPI int psx_setting(const char *key, int fallback)
{
    char path[MAX_PATH];
    char line[1024];
    size_t n = strlen(key);
    int value = fallback;
    FILE *f;

    snprintf(path, sizeof(path), "%sroguetrip.ini", base_dir);
    f = fopen(path, "r");
    if (f == NULL)
    {
        return fallback;
    }
    while (fgets(line, sizeof(line), f) != NULL)
    {
        if (strncmp(line, key, n) == 0 && line[n] == '=')
        {
            value = atoi(line + n + 1);
        }
    }
    fclose(f);
    return value;
}

static void pad_key(WPARAM vk, LPARAM lp, int down)
{
    if (vk == VK_SHIFT)
    {
        /* With both Shifts held, Windows sends no release for the first one
         * let go: take both from the key state instead. */
        psx_pad_key(VK_LSHIFT, (GetKeyState(VK_LSHIFT) & 0x8000) != 0);
        psx_pad_key(VK_RSHIFT, (GetKeyState(VK_RSHIFT) & 0x8000) != 0);
        return;
    }
    if (vk == VK_CONTROL)
    {
        vk = (lp & (1 << 24)) ? VK_RCONTROL : VK_LCONTROL; /* extended: the right one */
    }
    psx_pad_key((int)vk, down);
}

/* Outside a window the pointer stays on the game's screen: a click on another
 * one would leave the game. */
static void hold_pointer(HWND hwnd, int on)
{
    RECT rc;

    if (display_mode != DISPLAY_WINDOWED)
    {
        ClipCursor(on && GetWindowRect(hwnd, &rc) ? &rc : NULL);
    }
}

static void pad_mouse(HWND hwnd, int button, int down, WPARAM held)
{
    if (down)
    {
        hold_pointer(hwnd, 1);
        SetCapture(hwnd); /* to hear of its release outside the window too */
    }
    psx_pad_mouse(button, down);
    if (!(held & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON | MK_XBUTTON1 | MK_XBUTTON2)))
    {
        ReleaseCapture();
    }
}

/* How far the mouse moved, whether or not the pointer can. */
static void raw_mouse(HRAWINPUT h)
{
    static LONG last_x, last_y;
    static int known;
    RAWINPUT in;
    UINT size = sizeof(in);
    const RAWMOUSE *m = &in.data.mouse;

    if (GetRawInputData(h, RID_INPUT, &in, &size, sizeof(RAWINPUTHEADER)) == (UINT)-1 || in.header.dwType != RIM_TYPEMOUSE)
    {
        return;
    }
    if (!(m->usFlags & MOUSE_MOVE_ABSOLUTE))
    {
        psx_pad_move(m->lLastX, m->lLastY);
        return;
    }
    /* a remote desktop or a tablet: the place on a screen of 65536 x 65536 */
    if (known)
    {
        psx_pad_move((m->lLastX - last_x) * GetSystemMetrics(SM_CXSCREEN) / 65536,
                     (m->lLastY - last_y) * GetSystemMetrics(SM_CYSCREEN) / 65536);
    }
    known = 1;
    last_x = m->lLastX;
    last_y = m->lLastY;
}

/* Fullscreen covers everything, so once another window has been switched to it
 * must go: the desktop gets its mode back and the game is minimised. Not while
 * the switch is going on: minimising then is undone, or picks another window.
 * A timer waits for the end of it. */
#define LEAVE_TIMER 1

static void leave_fullscreen(HWND hwnd)
{
    HWND front = GetForegroundWindow();
    char name[64] = "";

    if (front == hwnd)
    {
        KillTimer(hwnd, LEAVE_TIMER); /* it came back */
        return;
    }
    if (front != NULL)
    {
        GetClassNameA(front, name, sizeof(name));
    }
    /* Alt+Tab's list, in Windows 11 and 10, and what is in front for a moment between windows */
    if (front == NULL || strcmp(name, "XamlExplorerHostIslandWindow") == 0 || strcmp(name, "MultitaskingViewFrame") == 0 ||
        strcmp(name, "TaskSwitcherWnd") == 0 || strcmp(name, "ForegroundStaging") == 0)
    {
        return;
    }
    KillTimer(hwnd, LEAVE_TIMER);
    ShowWindow(hwnd, SW_SHOWMINNOACTIVE);
    if (display_changed)
    {
        ChangeDisplaySettingsExA(NULL, NULL, NULL, 0, NULL);
        display_changed = 0;
    }
}

static LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
        case WM_ACTIVATEAPP:
            if (display_mode == DISPLAY_FULLSCREEN)
            {
                if (wp)
                {
                    KillTimer(hwnd, LEAVE_TIMER);
                    if (!display_changed)
                    {
                        set_fullscreen_mode();
                    }
                    if (IsIconic(hwnd))
                    {
                        ShowWindow(hwnd, SW_RESTORE);
                    }
                    SetWindowPos(hwnd, HWND_TOP, 0, 0, res_w, res_h, SWP_SHOWWINDOW);
                }
                else
                {
                    SetTimer(hwnd, LEAVE_TIMER, 50, NULL);
                }
            }
            return 0;
        case WM_TIMER:
            if (wp == LEAVE_TIMER)
            {
                leave_fullscreen(hwnd);
            }
            return 0;
        case WM_SETCURSOR:
            if ((display_mode != DISPLAY_WINDOWED || psx_pad_steering()) && LOWORD(lp) == HTCLIENT)
            {
                SetCursor(NULL);
                return TRUE;
            }
            break;
        case WM_CLOSE:
            quit(0);
            return 0;
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            if (wp == VK_F4 && (GetKeyState(VK_MENU) & 0x8000))
            {
                quit(0);
            }
            if (wp == VK_F12)
            {
                if (!(lp & (1 << 30))) /* not again while it is held */
                {
                    psx_shot_ask();
                }
                return 0;
            }
            pad_key(wp, lp, 1);
            return 0;
        case WM_KEYUP:
        case WM_SYSKEYUP:
            pad_key(wp, lp, 0);
            return 0;
        case WM_MOUSEACTIVATE:
            /* the click that brings the game to the front does not shoot */
            if (LOWORD(lp) == HTCLIENT)
            {
                return MA_ACTIVATEANDEAT;
            }
            break;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
            pad_mouse(hwnd, VK_LBUTTON, msg == WM_LBUTTONDOWN, wp);
            return 0;
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP:
            pad_mouse(hwnd, VK_RBUTTON, msg == WM_RBUTTONDOWN, wp);
            return 0;
        case WM_MBUTTONDOWN:
        case WM_MBUTTONUP:
            pad_mouse(hwnd, VK_MBUTTON, msg == WM_MBUTTONDOWN, wp);
            return 0;
        case WM_XBUTTONDOWN:
        case WM_XBUTTONUP:
            pad_mouse(hwnd, HIWORD(wp) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2, msg == WM_XBUTTONDOWN, LOWORD(wp));
            return TRUE;
        case WM_CAPTURECHANGED:
            if ((HWND)lp != hwnd)
            {
                psx_pad_mouse(VK_LBUTTON, 0);
                psx_pad_mouse(VK_RBUTTON, 0);
                psx_pad_mouse(VK_MBUTTON, 0);
                psx_pad_mouse(VK_XBUTTON1, 0);
                psx_pad_mouse(VK_XBUTTON2, 0);
            }
            return 0;
        case WM_INPUT:
            raw_mouse((HRAWINPUT)lp);
            break; /* DefWindowProc frees it */
        case WM_MOUSEWHEEL:
        {
            static int turned; /* fine wheels send parts of a notch */

            turned += (short)HIWORD(wp);
            if (turned / WHEEL_DELTA != 0)
            {
                psx_pad_wheel(turned / WHEEL_DELTA);
                turned %= WHEEL_DELTA;
            }
            return 0;
        }
        case WM_SETFOCUS:
            hold_pointer(hwnd, 1);
            break;
        case WM_KILLFOCUS:
            hold_pointer(hwnd, 0);
            psx_pad_release();
            break;
        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            if (!render_is_hardware())
            {
                paint(dc); /* the hardware renderer presents at each vblank */
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static void create_window(void)
{
    WNDCLASSA wc;
    RECT rc = {0, 0, res_w, res_h};
    DWORD style = WS_OVERLAPPEDWINDOW;
    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;

    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon = LoadIcon(GetModuleHandleA(NULL), MAKEINTRESOURCE(1));
    wc.lpszClassName = "RogueTripPC";
    RegisterClassA(&wc);
    if (display_mode == DISPLAY_FULLSCREEN && !set_fullscreen_mode())
    {
        psx_log("display: %dx%d@%d is not available; using a window\n", res_w, res_h, res_hz);
        display_mode = DISPLAY_WINDOWED;
    }
    if (display_mode == DISPLAY_FULLSCREEN)
    {
        style = WS_POPUP;
        /* not WS_EX_TOPMOST: it would stay over the windows switched to */
        x = y = 0;
        SetRect(&rc, 0, 0, res_w, res_h);
    }
    else if (display_mode == DISPLAY_BORDERLESS)
    {
        /* The whole monitor (the one the cursor is on), at the desktop's mode, or in the chosen one
           on the main monitor. Unlike fullscreen, the mode stays while the game is in the
           background, so switching away is quick. */
        DEVMODEA cur;

        rc = start_monitor();
        memset(&cur, 0, sizeof(cur));
        cur.dmSize = sizeof(cur);
        if (res_given && EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, &cur) &&
            (cur.dmPelsWidth != (DWORD)res_w || cur.dmPelsHeight != (DWORD)res_h ||
             (res_hz > 0 && cur.dmDisplayFrequency != (DWORD)res_hz)))
        {
            if (set_fullscreen_mode())
            {
                SetRect(&rc, 0, 0, res_w, res_h);
            }
            else
            {
                psx_log("display: %dx%d@%d is not available; using the desktop's mode\n", res_w, res_h, res_hz);
            }
        }
        style = WS_POPUP;
        x = rc.left;
        y = rc.top;
    }
    else
    {
        AdjustWindowRect(&rc, style, FALSE);
    }
    window = CreateWindowExA(0, "RogueTripPC", GAME_TITLE, style, x, y, rc.right - rc.left, rc.bottom - rc.top, NULL,
                             NULL, wc.hInstance, NULL);
    {
        RAWINPUTDEVICE mouse = {1, 2, 0, NULL}; /* generic desktop, mouse; while the game has the focus */

        mouse.hwndTarget = window;
        if (!RegisterRawInputDevices(&mouse, 1, sizeof(mouse)))
        {
            psx_log("mouse: no raw input (error %lu)\n", GetLastError());
        }
    }
    ShowWindow(window, SW_SHOW);
    SetForegroundWindow(window);

    frame_info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    frame_info.bmiHeader.biPlanes = 1;
    frame_info.bmiHeader.biBitCount = 32;
    frame_info.bmiHeader.biCompression = BI_RGB;
}

/* Debugging aid: writes the frame to dump\<prefix>NNNNNN.bmp. */
static void dump_frame_named(const char *prefix)
{
    char path[MAX_PATH];
    BITMAPFILEHEADER fh;
    BITMAPINFOHEADER ih;
    FILE *f;

    snprintf(path, sizeof(path), "%sdump", base_dir);
    CreateDirectoryA(path, NULL);
    snprintf(path, sizeof(path), "%sdump\\%s%06u.bmp", base_dir, prefix, (unsigned)psx_vblank_count);
    f = fopen(path, "wb");
    if (f == NULL)
    {
        return;
    }
    memset(&fh, 0, sizeof(fh));
    memset(&ih, 0, sizeof(ih));
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(fh) + sizeof(ih);
    fh.bfSize = fh.bfOffBits + frame_w * frame_h * 4;
    ih.biSize = sizeof(ih);
    ih.biWidth = frame_w;
    ih.biHeight = -frame_h;
    ih.biPlanes = 1;
    ih.biBitCount = 32;
    fwrite(&fh, sizeof(fh), 1, f);
    fwrite(&ih, sizeof(ih), 1, f);
    fwrite(frame_pixels, 4, frame_w * frame_h, f);
    fclose(f);

    /* ROGUETRIP_VRAM=1: the whole of VRAM as well, as vram_NNNNNN.bmp */
    if (getenv("ROGUETRIP_VRAM") != NULL)
    {
        static uint32_t vram_pixels[1024 * VRAM_MAX_H];

        render_scanout(vram_pixels, 1024, 0, 0, 1024, psx_vram_h, 0);
        snprintf(path, sizeof(path), "%sdump\\vram_%06u.bmp", base_dir, (unsigned)psx_vblank_count);
        f = fopen(path, "wb");
        if (f == NULL)
        {
            return;
        }
        fh.bfSize = fh.bfOffBits + 1024 * psx_vram_h * 4;
        ih.biWidth = 1024;
        ih.biHeight = -psx_vram_h;
        fwrite(&fh, sizeof(fh), 1, f);
        fwrite(&ih, sizeof(ih), 1, f);
        fwrite(vram_pixels, 4, 1024 * psx_vram_h, f);
        fclose(f);
    }
}

static void dump_frame(void)
{
    dump_frame_named("");
}

/* trace=1: the frame of a slow second, as dump\\slow_<vblank>.bmp */
static void save_slow_frame(void)
{
    int w, h;

    if (psx_gpu_scanout(frame_pixels, &w, &h))
    {
        frame_w = w;
        frame_h = h;
        dump_frame_named("slow_");
    }
}

static void present(void)
{
    HDC dc;
    int w, h;

    if (render_is_hardware())
    {
        int x, y, rgb24;
        int on = psx_gpu_display(&x, &y, &w, &h, &rgb24);

        render_present(window, on, x, y, w, h, rgb24);
        if (dump_frames > 0 && psx_vblank_count % dump_frames == 0 && psx_gpu_scanout(frame_pixels, &w, &h))
        {
            frame_w = w;
            frame_h = h;
            dump_frame();
        }
        return;
    }
    if (psx_gpu_scanout(frame_pixels, &w, &h))
    {
        frame_w = w;
        frame_h = h;
    }
    else
    {
        frame_w = 320;
        frame_h = 240;
        memset(frame_pixels, 0, 320 * 240 * 4);
    }
    if (dump_frames > 0 && psx_vblank_count % dump_frames == 0)
    {
        dump_frame();
    }
    dc = GetDC(window);
    paint(dc);
    if (psx_shot_asked())
    {
        take_shot(dc);
    }
    ReleaseDC(window, dc);
}

/* ---- clock and interrupts ---------------------------------------------------- */

#define FRAME_TIME (1001.0 / 60000.0) /* NTSC field rate, 59.94 Hz */

static LARGE_INTEGER clock_freq, clock_start;
volatile uint32_t psx_vblank_count;

static CRITICAL_SECTION cpu;      /* held by the game thread while it runs */
static HANDLE game_thread;
static HANDLE hw_wake;            /* wakes the hardware thread early */
static HANDLE irq_done;           /* set after each delivery */
static HANDLE hw_ready;
static volatile LONG vblank_due;
static volatile LONG irq_flag;
volatile LONG psx_critical;       /* EnterCriticalSection depth */
static uintptr_t game_lo, game_hi;
static DWORD hw_thread_id;

double psx_time(void)
{
    LARGE_INTEGER now;

    QueryPerformanceCounter(&now);
    return (double)(now.QuadPart - clock_start.QuadPart) / (double)clock_freq.QuadPart;
}

void psx_irq_raise(void)
{
    InterlockedExchange(&irq_flag, 1);
    SetEvent(hw_wake);
}

static int irq_pending(void)
{
    return vblank_due || irq_flag || psx_cd_irq_pending() || psx_gpu_irq_pending() || psx_mdec_irq_pending();
}

/* Runs on the hardware thread while the game thread is stopped. */
static void deliver(void)
{
    InterlockedExchange(&irq_flag, 0);
    if (InterlockedExchange(&vblank_due, 0))
    {
        psx_vblank_count++;
        psx_pad_vblank();
        psx_snd_vblank();
        psx_etc_vblank();
    }
    psx_cd_irq();
    psx_gpu_irq();
    psx_mdec_irq();
    SetEvent(irq_done);
}

static void try_deliver(void)
{
    CONTEXT ctx;

    if (psx_critical)
    {
        return;
    }
    if (TryEnterCriticalSection(&cpu))
    {
        /* the game thread is parked in a library wait */
        if (!psx_critical)
        {
            deliver();
        }
        LeaveCriticalSection(&cpu);
        return;
    }
    if (SuspendThread(game_thread) == (DWORD)-1)
    {
        return;
    }
    ctx.ContextFlags = CONTEXT_CONTROL;
    if (GetThreadContext(game_thread, &ctx) && !psx_critical && ctx.Eip >= game_lo && ctx.Eip < game_hi)
    {
        deliver();
    }
    ResumeThread(game_thread);
}

/* PutDispEnv (game thread): the game has switched to a new frame. The
 * hardware thread shows it at once, rather than at the next vertical blank. */
static volatile LONG disp_switched;

void psx_display_switched(void)
{
    InterlockedExchange(&disp_switched, 1);
    SetEvent(hw_wake);
}

static void present_traced(void)
{
    double t0 = psx_time();

    present();
    trace_add(TR_PRESENT, psx_time() - t0);
    if (psx_disp_time != 0)
    {
        trace_add(TR_SHOW, psx_time() - psx_disp_time);
        psx_disp_time = 0;
    }
    if (trace_vblank())
    {
        save_slow_frame();
    }
}

/* How long after a vertical blank the frame is shown when the game has not
 * switched to a new one (it does so straight after the blank, when it does). */
#define PRESENT_WAIT 0.004

static DWORD WINAPI hw_thread(LPVOID unused)
{
    double next_vblank = FRAME_TIME, present_at = 0, last_tick = 0;
    int present_due = 0;

    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    create_window();
    if (psx_opt_vsync)
    {
        vsync_start(window, hw_wake);
    }
    SetEvent(hw_ready);
    for (;;)
    {
        MSG msg;
        double now;
        int tick;

        MsgWaitForMultipleObjects(1, &hw_wake, FALSE, 1, QS_ALLINPUT);
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        now = psx_time();
        /* The blank: the monitor's when it can be followed (vsync.c), so
         * frames reach the screen two refreshes apart; else the timer's.
         * A blank of the monitor's that goes missing is made up a little
         * late. */
        if (vsync_ticking())
        {
            tick = vsync_take_tick() ? now - last_tick > 0.008 : now >= next_vblank + 0.004;
        }
        else
        {
            vsync_take_tick();
            tick = now >= next_vblank;
        }
        if (tick)
        {
            if (present_due && !psx_gpu_switch_drawing())
            {
                /* the last blank's frame was not shown yet */
                if (psx_trace_on)
                    present_traced();
                else
                    present();
            }
            if (psx_trace_on)
            {
                trace_add(TR_LATE, now > next_vblank ? now - next_vblank : 0);
            }
            if (vsync_ticking())
            {
                next_vblank = now + FRAME_TIME;
            }
            else
            {
                next_vblank += FRAME_TIME;
                if (now - next_vblank > 0.1)
                {
                    next_vblank = now + FRAME_TIME; /* fell far behind */
                }
            }
            last_tick = now;
            InterlockedExchange(&disp_switched, 0);
            InterlockedExchange(&vblank_due, 1);
            present_due = 1;
            present_at = now + PRESENT_WAIT;
        }
        if (irq_pending())
        {
            try_deliver();
        }
        /* The game swaps frames right after the vertical blank it waited
         * for: show the new frame then, as the PS1 starts showing it within
         * that blank, instead of a whole frame later; never while the game
         * is still drawing a frame it switched to. */
        if (present_due && (disp_switched || psx_time() >= present_at) && !psx_gpu_switch_drawing())
        {
            present_due = 0;
            if (psx_trace_on)
                present_traced();
            else
                present();
        }
    }
}

void psx_safe_point(void)
{
    if (GetCurrentThreadId() == hw_thread_id)
    {
        return; /* inside an interrupt */
    }
    if (irq_pending() && !psx_critical)
    {
        ResetEvent(irq_done);
        LeaveCriticalSection(&cpu);
        SetEvent(hw_wake);
        WaitForSingleObject(irq_done, 2);
        EnterCriticalSection(&cpu);
    }
}

void psx_park_until(int (*cond)(void *), void *arg)
{
    if (cond(arg) || GetCurrentThreadId() == hw_thread_id)
    {
        return; /* done, or inside an interrupt (which must not wait) */
    }
    LeaveCriticalSection(&cpu);
    for (;;)
    {
        ResetEvent(irq_done); /* before the look: what comes after it ends the wait */
        if (cond(arg))
        {
            break;
        }
        SetEvent(hw_wake);
        WaitForSingleObject(irq_done, 1);
    }
    EnterCriticalSection(&cpu);
}

static void start_hardware(void)
{
    QueryPerformanceFrequency(&clock_freq);
    QueryPerformanceCounter(&clock_start);
    timeBeginPeriod(1);
    InitializeCriticalSection(&cpu);
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &game_thread,
                    THREAD_ALL_ACCESS, FALSE, 0);
    hw_wake = CreateEventA(NULL, FALSE, FALSE, NULL);
    irq_done = CreateEventA(NULL, TRUE, FALSE, NULL);
    hw_ready = CreateEventA(NULL, TRUE, FALSE, NULL);
    EnterCriticalSection(&cpu);
    CreateThread(NULL, 0, hw_thread, NULL, 0, &hw_thread_id);
    WaitForSingleObject(hw_ready, INFINITE);
    psx_audio_start();
}

static void set_game_range(HMODULE module)
{
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)module;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)((uint8_t *)module + dos->e_lfanew);

    game_lo = (uintptr_t)module;
    game_hi = game_lo + nt->OptionalHeader.SizeOfImage;
}

/* ---- crash reports ---------------------------------------------------------- */

static void log_address(const char *what, uintptr_t addr)
{
    HMODULE mod = NULL;
    char name[MAX_PATH] = "?";

    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)addr, &mod);
    if (mod != NULL)
    {
        char *base;
        GetModuleFileNameA(mod, name, sizeof(name));
        base = strrchr(name, '\\');
        psx_log("  %s %08x = %s+0x%x\n", what, (unsigned)addr, base ? base + 1 : name,
                (unsigned)(addr - (uintptr_t)mod));
    }
    else
    {
        psx_log("  %s %08x\n", what, (unsigned)addr);
    }
}

/* Log eip, the registers and the return addresses found on the stack
 * (frame pointers are omitted, so these are candidates). */
static void log_context(const CONTEXT *c, int max_returns)
{
    uintptr_t *sp = (uintptr_t *)c->Esp;
    int found = 0;
    int i;

    log_address("eip", c->Eip);
    psx_log("  eax %08x ebx %08x ecx %08x edx %08x esi %08x edi %08x esp %08x ebp %08x\n", (unsigned)c->Eax,
            (unsigned)c->Ebx, (unsigned)c->Ecx, (unsigned)c->Edx, (unsigned)c->Esi, (unsigned)c->Edi,
            (unsigned)c->Esp, (unsigned)c->Ebp);
    for (i = 0; i < 2048 && found < max_returns; i++)
    {
        MEMORY_BASIC_INFORMATION mbi;
        uintptr_t v;
        if (IsBadReadPtr(&sp[i], 4))
        {
            break;
        }
        v = sp[i];
        if (VirtualQuery((void *)v, &mbi, sizeof(mbi)) && (mbi.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE)) &&
            mbi.Type == MEM_IMAGE)
        {
            log_address("ret?", v);
            found++;
        }
    }
}

/* Log the frames of a stopped thread's stack by name, walked with the
 * PDBs' frame data (the code omits frame pointers). */
static void log_stack(HANDLE thread, const CONTEXT *ctx)
{
    static int sym_ready;
    HANDLE proc = GetCurrentProcess();
    CONTEXT c = *ctx;
    STACKFRAME64 f;
    int i;

    if (!sym_ready)
    {
        SymSetOptions(SYMOPT_DEFERRED_LOADS | SYMOPT_UNDNAME);
        SymInitialize(proc, base_dir, TRUE);
        sym_ready = 1;
    }
    SymRefreshModuleList(proc);
    memset(&f, 0, sizeof(f));
    f.AddrPC.Offset = c.Eip;
    f.AddrPC.Mode = AddrModeFlat;
    f.AddrStack.Offset = c.Esp;
    f.AddrStack.Mode = AddrModeFlat;
    f.AddrFrame.Offset = c.Ebp;
    f.AddrFrame.Mode = AddrModeFlat;
    for (i = 0; i < 24 && StackWalk64(IMAGE_FILE_MACHINE_I386, proc, thread, &f, &c, NULL,
                                      SymFunctionTableAccess64, SymGetModuleBase64, NULL);
         i++)
    {
        char buf[sizeof(SYMBOL_INFO) + 256];
        SYMBOL_INFO *s = (SYMBOL_INFO *)buf;
        DWORD64 disp = 0;

        s->SizeOfStruct = sizeof(SYMBOL_INFO);
        s->MaxNameLen = 255;
        if (SymFromAddr(proc, f.AddrPC.Offset, &disp, s))
        {
            psx_log("  %s+0x%x\n", s->Name, (unsigned)disp);
        }
        else
        {
            log_address("at", (uintptr_t)f.AddrPC.Offset);
        }
    }
}

/* With ROGUETRIP_SAMPLE=<seconds>, log where the game thread is every so often:
 * for finding where it waits when it hangs. */
static DWORD WINAPI sampler(void *arg)
{
    DWORD ms = (DWORD)(uintptr_t)arg;

    for (;;)
    {
        CONTEXT c;

        Sleep(ms);
        if (SuspendThread(game_thread) == (DWORD)-1)
        {
            return 0;
        }
        c.ContextFlags = CONTEXT_FULL;
        if (GetThreadContext(game_thread, &c))
        {
            psx_log("sample at vblank %u:\n", (unsigned)psx_vblank_count);
            log_stack(game_thread, &c);
        }
        ResumeThread(game_thread);
    }
}

static void start_sampler(void)
{
    const char *s = getenv("ROGUETRIP_SAMPLE");

    if (s != NULL && atof(s) > 0)
    {
        CreateThread(NULL, 0, sampler, (void *)(uintptr_t)(atof(s) * 1000), 0, NULL);
    }
}

/* With ROGUETRIP_WATCH=game+<offset>, e.g. game+0x57848, log every write
 * to those 4 bytes of the game's image, with the writer's stack: a
 * debug-register watchpoint on the game thread. */
static uintptr_t watch_addr;

static DWORD WINAPI set_watch(void *addr)
{
    CONTEXT c;

    SuspendThread(game_thread);
    c.ContextFlags = CONTEXT_DEBUG_REGISTERS;
    if (GetThreadContext(game_thread, &c))
    {
        c.Dr0 = (DWORD)(uintptr_t)addr;
        c.Dr7 = addr != NULL ? 0x000D0001 : 0; /* local 0, on write, 4 bytes */
        SetThreadContext(game_thread, &c);
    }
    ResumeThread(game_thread);
    return 0;
}

static void arm_watch(const char *what, HMODULE module)
{
    const char *s = getenv("ROGUETRIP_WATCH");
    const char *plus = s != NULL ? strchr(s, '+') : NULL;
    HANDLE t;

    watch_addr = 0;
    if (plus != NULL && (size_t)(plus - s) == strlen(what) && _strnicmp(s, what, plus - s) == 0)
    {
        watch_addr = (uintptr_t)module + strtoul(plus + 1, NULL, 0);
        psx_log("watch: %s = %08x\n", s, (unsigned)watch_addr);
    }
    t = CreateThread(NULL, 0, set_watch, (void *)watch_addr, 0, NULL);
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
}

static LONG WINAPI crash_handler(EXCEPTION_POINTERS *ep)
{
    CONTEXT *c = ep->ContextRecord;

    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_SINGLE_STEP && watch_addr != 0 && (c->Dr6 & 1))
    {
        static int hits;
        psx_log("watch: %08x is now %08x, at vblank %u:\n", (unsigned)watch_addr, *(unsigned *)watch_addr,
                (unsigned)psx_vblank_count);
        log_context(c, 0);
        log_stack(GetCurrentThread(), c);
        c->Dr6 = 0;
        if (++hits == 50)
        {
            c->Dr7 = 0;
            psx_log("watch: 50 writes, stopped\n");
        }
        return EXCEPTION_CONTINUE_EXECUTION;
    }

    psx_log("crash: exception %08x on thread %u\n", (unsigned)ep->ExceptionRecord->ExceptionCode,
            (unsigned)GetCurrentThreadId());
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION)
    {
        psx_log("  %s address %08x\n", ep->ExceptionRecord->ExceptionInformation[0] ? "writing" : "reading",
                (unsigned)ep->ExceptionRecord->ExceptionInformation[1]);
    }
    log_context(c, 16);
    psx_log("stack:\n");
    log_stack(GetCurrentThread(), c);
    quit(3);
    return EXCEPTION_EXECUTE_HANDLER;
}

/* The game's executable calls this from its main(): sets up the host and
 * runs `game` on this thread. `image` is any address in the executable;
 * interrupts are delivered only while the thread runs code there. */
PSXAPI int psx_main(int argc, char **argv, void (*game)(void), void *image)
{
    HMODULE module = (HMODULE)image;

    SetUnhandledExceptionFilter(crash_handler);
    SetProcessDPIAware(); /* sizes are in real pixels: the resolution chosen is the one shown */
    load_config(argc, argv);
    wide_init();
    if (render_scale <= 0)
    {
        /* VRAM drawn at about the height it is shown at */
        int h = display_mode == DISPLAY_BORDERLESS && !res_given ? GetSystemMetrics(SM_CYSCREEN) : res_h;
        render_scale = (h + 239) / 240;
    }
    psx_exact_draw = render_init(render_hw, render_scale) && psx_exact_draw; /* the software renderer has no use for it */
    psx_fps60 = psx_setting("fps_limit", 60) >= 60;
    psx_exact_on = psx_exact_draw || psx_fps60; /* pictures between steps move what was drawn */
    if (psx_exact_on)
    {
        const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)module;

        psx_exact_init(module, ((const IMAGE_NT_HEADERS *)((const char *)module + dos->e_lfanew))->OptionalHeader.SizeOfImage);
    }
    psx_gte_init();
    trace_init();
    psx_prim_base = (u_char *)module;
    start_hardware();
    start_sampler();
    set_game_range(module);
    psx_null_reads_init(game_lo, game_hi);
    arm_watch("game", module);
    game();
    psx_log("the game returned from main\n");
    return 0;
}
