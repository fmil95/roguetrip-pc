/*
 * launcher.exe: picks the video settings, writes them to roguetrip.ini and starts
 * roguetrip.exe.
 *
 * roguetrip.ini keys written here (the game reads them in platform.c):
 *   disc=PATH of the Rogue Trip (USA) .bin or .cue, asked for when it is not found
 *   display=windowed | fullscreen | borderless | horplus: borderless, and the levels show
 *           more at the sides to fill a screen wider than 4:3
 *   resolution=WIDTHxHEIGHT@HZ
 *   renderer=software | hardware
 *   scaling=nearest | bilinear: how the picture is scaled to the window
 *   filter=off | bilinear: texture filtering (hardware renderer)
 *   stable_geometry=0 | 1: exact vertices, perspective textures and full detail at a
 *     distance (hardware renderer)
 *   antialias=0 | 2 | 4 | 8: samples a pixel (hardware renderer)
 *   scale=0 (auto) | 1..8: the hardware renderer's internal resolution
 *   skip_intros=0 | 1 | 2: start with the intros, at the main menu, or in a game
 *   start_level=0..11, start_car=0..16: that game's level and character, by the game's numbers
 *   minimap_upgraders=0 | 1: the places that repair cars and upgrade weapons, on the minimap
 *   money_pickup_fix=0 | 1: the money pickup does not disappear from some sides
 *   animate_stinger=0 | 1: the Stinger pickup turns, as the others do
 *   upgrade_cash_message=0 | 1: "YOU NEED X CASH." when a weapon upgrade costs too much
 * and those of the controls (controls.c, ../psx/binds.c).
 * Every other line of the file is kept as it is.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../psx/binds.h"
#include "controls.h"
#include "update.h"

#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' "  \
                        "version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' " \
                        "language='*'\"")
#pragma comment(lib, "comdlg32.lib")

enum
{
    ID_DISPLAY = 100,
    ID_RESOLUTION,
    ID_FPS,
    ID_SCALING,
    ID_RENDERER,
    ID_SCALE,
    ID_DITHER,
    ID_VSYNC,
    ID_FILTER,
    ID_ANTIALIAS,
    ID_STABLE,
    ID_KEYS,
    ID_JOYSTICK,
    ID_SKIP,
    ID_LEVEL,
    ID_CAR,
    ID_CREDITS,
    ID_UPGRADERS,
    ID_MONEY,
    ID_STINGER,
    ID_CASH,
    ID_UPDATE,
    ID_PLAY
};

static const char *const display_keys[] = {"fullscreen", "horplus", "borderless", "windowed"};
static const char *const display_names[] = {"Fullscreen", "Hor+", "Borderless", "Windowed"};
#define DISPLAYS 4
static const char *const renderer_keys[] = {"software", "hardware"};
static const char *const renderer_names[] = {"Software", "Direct3D 11"};
static const char *const scaling_keys[] = {"nearest", "bilinear"};
static const char *const scaling_names[] = {"Nearest", "Bilinear"};
static const char *const filter_keys[] = {"off", "bilinear"};
static const char *const filter_names[] = {"Off", "Bilinear"};
static const char *const antialias_keys[] = {"0", "2", "4", "8"};
static const char *const antialias_names[] = {"Off", "x2", "x4", "x8"};
static const char *const skip_keys[] = {"0", "1", "2"};
static const char *const skip_names[] = {"Don't Skip", "Skip to Menu", "Skip to Game"};
#define SKIP_TO_GAME 2
static const char *const level_keys[] = {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11"};
static const char *const level_names[] = {"1. Xlax", "2. Daddywood", "3. The Maul", "4. Area 51", "5. Funtopia",
                                          "6. Neon Nightmare", "7. Eternal Acres", "8. So Cal", "9. Hellostone",
                                          "10. Quake A Roni", "11. The Gulch", "12. Nuke York"};
#define LEVELS 12
/* 11, Cycle Babe, has a name in the game but no files on the disc */
static const char *const car_keys[] = {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "12", "13", "14", "15", "16"};
static const char *const car_names[] = {"Meat Wagon", "Destroying Angel", "Pyro", "Biohazard", "Intruder", "Ozone",
                                        "Bitchin' Wheels", "Rock N' Rule", "Gator Bait", "Sidewinder", "Vermin", "Goliath",
                                        "Nightshade", "Big Daddy", "Alien Saucer", "Helicopter"};
#define CARS 16
#define BIG_DADDY 13 /* he is part of Nuke York: no other level has his code */
#define NUKE_YORK 11
static const char *const scale_keys[] = {"0", "1", "2", "3", "4", "5", "6", "7", "8"};
static const char *const fps_names[] = {"20 FPS", "60 FPS"};
static const char *const fps_keys[] = {"20", "60"};
static const char *const scale_names[] = {"Auto", "1x", "2x", "3x", "4x", "5x", "6x", "7x", "8x"};

typedef struct Mode
{
    int w, h, hz;
} Mode;

static Mode modes[512];
static int mode_count;

static char ini_path[MAX_PATH];
static char exe_dir[MAX_PATH];
#define DEFAULT_DISPLAY 3 /* windowed */
#define TITLE "Rogue Trip: Vacation 2012"

static HWND display_box, resolution_box, fps_box, renderer_box, scale_box;
static HWND dither_check, vsync_check, stable_check;
static HWND skip_box, level_box, car_box, credits_check, upgraders_check, money_check, stinger_check, cash_check;
static HWND version_text, update_button, play_button;
static int starting; /* the game was started and its window is not there yet */
static int updating; /* 1: looking for an update, 2: installing it */
static HWND scaling_box, filter_box, antialias_box;
static HFONT ui_font;
static int dpi = 96;

static int scale(int v)
{
    return MulDiv(v, dpi, 96);
}

/* ---- display modes ------------------------------------------------------- */

static int mode_cmp(const void *a, const void *b)
{
    const Mode *x = a, *y = b;

    if (x->w != y->w)
        return y->w - x->w;
    if (x->h != y->h)
        return y->h - x->h;
    return y->hz - x->hz;
}

/* The modes the primary display offers in 32-bit colour, largest first. */
static void list_modes(void)
{
    DEVMODEA dm;
    DWORD i;
    int j;

    for (i = 0;; i++)
    {
        memset(&dm, 0, sizeof(dm));
        dm.dmSize = sizeof(dm);
        if (!EnumDisplaySettingsExA(NULL, i, &dm, 0))
        {
            break;
        }
        if (dm.dmBitsPerPel != 32 || dm.dmPelsWidth < 640 || dm.dmPelsHeight < 480)
        {
            continue;
        }
        for (j = 0; j < mode_count; j++)
        {
            if (modes[j].w == (int)dm.dmPelsWidth && modes[j].h == (int)dm.dmPelsHeight &&
                modes[j].hz == (int)dm.dmDisplayFrequency)
            {
                break;
            }
        }
        if (j == mode_count && mode_count < (int)(sizeof(modes) / sizeof(modes[0])))
        {
            modes[mode_count].w = dm.dmPelsWidth;
            modes[mode_count].h = dm.dmPelsHeight;
            modes[mode_count].hz = dm.dmDisplayFrequency;
            mode_count++;
        }
    }
    qsort(modes, mode_count, sizeof(Mode), mode_cmp);
}

/* ---- roguetrip.ini ------------------------------------------------------------ */

static void ini_get(const char *key, char *out, int size)
{
    char line[1024];
    size_t n = strlen(key);
    FILE *f = fopen(ini_path, "r");

    out[0] = 0;
    if (f == NULL)
    {
        return;
    }
    while (fgets(line, sizeof(line), f) != NULL)
    {
        if (strncmp(line, key, n) == 0 && line[n] == '=')
        {
            char *e;
            strncpy(out, line + n + 1, size - 1);
            out[size - 1] = 0;
            e = out + strlen(out);
            while (e > out && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' '))
            {
                *--e = 0;
            }
        }
    }
    fclose(f);
}

/* Rewrites roguetrip.ini with the video keys set, other lines kept. */
static int checked(HWND c)
{
    return SendMessageA(c, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

/* The key of a dropdown's selection, the first when there is none. */
static const char *picked(HWND box, const char *const *keys)
{
    int i = (int)SendMessageA(box, CB_GETCURSEL, 0, 0);

    return keys[i < 0 ? 0 : i];
}

static int ini_save(const char *disc, const char *display, const char *resolution, const char *renderer,
                    const char *scale_key)
{
    static char text[64 * 1024];
    char line[1024];
    size_t len = 0;
    FILE *f = fopen(ini_path, "r");

    text[0] = 0;
    if (f != NULL)
    {
        while (fgets(line, sizeof(line), f) != NULL)
        {
            if (strncmp(line, "disc=", 5) == 0 || strncmp(line, "display=", 8) == 0 || strncmp(line, "resolution=", 11) == 0 ||
                strncmp(line, "renderer=", 9) == 0 || strncmp(line, "scale=", 6) == 0 ||
                strncmp(line, "pillarbox=", 10) == 0 || strncmp(line, "dither=", 7) == 0 ||
                strncmp(line, "vsync=", 6) == 0 || strncmp(line, "minimap_upgraders=", 18) == 0 ||
                strncmp(line, "scaling=", 8) == 0 || strncmp(line, "filter=", 7) == 0 ||
                strncmp(line, "antialias=", 10) == 0 || strncmp(line, "stable_geometry=", 16) == 0 ||
                strncmp(line, "skip_intros=", 12) == 0 || strncmp(line, "start_level=", 12) == 0 ||
                strncmp(line, "start_car=", 10) == 0 || strncmp(line, "credits_music=", 14) == 0 ||
                strncmp(line, "fps_limit=", 10) == 0 || strncmp(line, "money_pickup_fix=", 17) == 0 ||
                strncmp(line, "animate_stinger=", 16) == 0 || strncmp(line, "upgrade_cash_message=", 21) == 0)
            {
                continue;
            }
            if (len + strlen(line) + 2 >= sizeof(text))
            {
                break;
            }
            strcpy(text + len, line);
            len += strlen(line);
            if (len > 0 && text[len - 1] != '\n')
            {
                text[len++] = '\n';
                text[len] = 0;
            }
        }
        fclose(f);
    }
    f = fopen(ini_path, "w");
    if (f == NULL)
    {
        return 0;
    }
    fputs(text, f);
    if (disc[0] != 0)
    {
        fprintf(f, "disc=%s\n", disc);
    }
    fprintf(f, "display=%s\nresolution=%s\nrenderer=%s\nscale=%s\ndither=%d\nvsync=%d\n", display,
            resolution, renderer, scale_key, checked(dither_check), checked(vsync_check));
    fprintf(f, "scaling=%s\nfilter=%s\nantialias=%s\nstable_geometry=%d\n", picked(scaling_box, scaling_keys), picked(filter_box, filter_keys),
            picked(antialias_box, antialias_keys), checked(stable_check));
    fprintf(f, "fps_limit=%s\n", picked(fps_box, fps_keys));
    fprintf(f, "skip_intros=%s\n", picked(skip_box, skip_keys));
    fprintf(f, "start_level=%s\nstart_car=%s\ncredits_music=%d\nminimap_upgraders=%d\n", picked(level_box, level_keys), picked(car_box, car_keys),
            checked(credits_check), checked(upgraders_check));
    fprintf(f, "money_pickup_fix=%d\nanimate_stinger=%d\n", checked(money_check), checked(stinger_check));
    fprintf(f, "upgrade_cash_message=%d\n", checked(cash_check));
    fclose(f);
    return 1;
}

/* ---- window ------------------------------------------------------------------ */

static int find_key(const char *const *keys, int n, const char *value, int fallback)
{
    int i;

    for (i = 0; i < n; i++)
    {
        if (_stricmp(keys[i], value) == 0)
        {
            return i;
        }
    }
    return fallback;
}

/* Fills a dropdown and selects the value roguetrip.ini has for `key`, else the first. */
static void fill_box(HWND box, const char *const *names, const char *const *keys, int n, const char *key)
{
    char value[64];
    int i;

    for (i = 0; i < n; i++)
    {
        SendMessageA(box, CB_ADDSTRING, 0, (LPARAM)names[i]);
    }
    ini_get(key, value, sizeof(value));
    SendMessageA(box, CB_SETCURSEL, find_key(keys, n, value, 0), 0);
}

static void update_enabled(void)
{
    static int level_before = -1; /* the level chosen before Big Daddy */
    int game = SendMessageA(skip_box, CB_GETCURSEL, 0, 0) == SKIP_TO_GAME;
    int daddy = SendMessageA(car_box, CB_GETCURSEL, 0, 0) == BIG_DADDY;

    if (daddy && level_before < 0)
    {
        level_before = (int)SendMessageA(level_box, CB_GETCURSEL, 0, 0);
        SendMessageA(level_box, CB_SETCURSEL, NUKE_YORK, 0);
    }
    else if (!daddy && level_before >= 0)
    {
        SendMessageA(level_box, CB_SETCURSEL, level_before, 0);
        level_before = -1;
    }
    /* the menus ask for these themselves */
    EnableWindow(level_box, game && !daddy);
    EnableWindow(car_box, game);
    /* the software renderer draws at the PS1's own resolution */
    EnableWindow(scale_box, SendMessageA(renderer_box, CB_GETCURSEL, 0, 0) == 1);
    EnableWindow(filter_box, SendMessageA(renderer_box, CB_GETCURSEL, 0, 0) == 1);
    EnableWindow(stable_check, SendMessageA(renderer_box, CB_GETCURSEL, 0, 0) == 1);
    EnableWindow(antialias_box, SendMessageA(renderer_box, CB_GETCURSEL, 0, 0) == 1);
    /* the software renderer paints through GDI, which cannot wait for the refresh */
    EnableWindow(vsync_check, SendMessageA(renderer_box, CB_GETCURSEL, 0, 0) == 1);
}

static void fill_controls(void)
{
    char value[64];
    DEVMODEA cur;
    int i, sel = 0;
    Mode want = {0, 0, 0};

    for (i = 0; i < DISPLAYS; i++)
    {
        SendMessageA(display_box, CB_ADDSTRING, 0, (LPARAM)display_names[i]);
    }
    ini_get("display", value, sizeof(value));
    SendMessageA(display_box, CB_SETCURSEL, find_key(display_keys, DISPLAYS, value, DEFAULT_DISPLAY), 0);

    memset(&cur, 0, sizeof(cur));
    cur.dmSize = sizeof(cur);
    if (EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, &cur))
    {
        want.w = cur.dmPelsWidth;
        want.h = cur.dmPelsHeight;
        want.hz = cur.dmDisplayFrequency;
    }
    ini_get("resolution", value, sizeof(value));
    if (value[0] != 0)
    {
        sscanf(value, "%dx%d@%d", &want.w, &want.h, &want.hz);
    }
    /* the saved mode, else the same size at any rate, else the largest */
    sel = -1;
    for (i = 0; i < mode_count; i++)
    {
        char text[64];
        snprintf(text, sizeof(text), "%d x %d @ %d Hz", modes[i].w, modes[i].h, modes[i].hz);
        SendMessageA(resolution_box, CB_ADDSTRING, 0, (LPARAM)text);
        if (modes[i].w == want.w && modes[i].h == want.h)
        {
            if (modes[i].hz == want.hz || sel < 0)
            {
                sel = i;
            }
        }
    }
    if (sel < 0)
    {
        sel = 0;
    }
    SendMessageA(resolution_box, CB_SETCURSEL, sel, 0);

    for (i = 0; i < 2; i++)
    {
        SendMessageA(renderer_box, CB_ADDSTRING, 0, (LPARAM)renderer_names[i]);
    }
    ini_get("renderer", value, sizeof(value));
    SendMessageA(renderer_box, CB_SETCURSEL, find_key(renderer_keys, 2, value, 1), 0); /* default: hardware */

    for (i = 0; i < 9; i++)
    {
        SendMessageA(scale_box, CB_ADDSTRING, 0, (LPARAM)scale_names[i]);
    }
    ini_get("scale", value, sizeof(value));
    SendMessageA(scale_box, CB_SETCURSEL, find_key(scale_keys, 9, value, 4), 0); /* default: 4x */

    fill_box(fps_box, fps_names, fps_keys, 2, "fps_limit");
    fill_box(scaling_box, scaling_names, scaling_keys, 2, "scaling");
    fill_box(filter_box, filter_names, filter_keys, 2, "filter");
    fill_box(antialias_box, antialias_names, antialias_keys, 4, "antialias");

    ini_get("stable_geometry", value, sizeof(value));
    SendMessageA(stable_check, BM_SETCHECK, atoi(value) != 0 ? BST_CHECKED : BST_UNCHECKED, 0); /* default: off */

    /* both on unless roguetrip.ini says 0 */
    ini_get("dither", value, sizeof(value));
    SendMessageA(dither_check, BM_SETCHECK, value[0] == '0' ? BST_UNCHECKED : BST_CHECKED, 0);
    ini_get("vsync", value, sizeof(value));
    SendMessageA(vsync_check, BM_SETCHECK, value[0] == '0' ? BST_UNCHECKED : BST_CHECKED, 0);

    fill_box(skip_box, skip_names, skip_keys, 3, "skip_intros");
    fill_box(level_box, level_names, level_keys, LEVELS, "start_level");
    fill_box(car_box, car_names, car_keys, CARS, "start_car");
    ini_get("credits_music", value, sizeof(value));
    SendMessageA(credits_check, BM_SETCHECK, value[0] == '0' ? BST_UNCHECKED : BST_CHECKED, 0); /* default: on */
    ini_get("minimap_upgraders", value, sizeof(value));
    SendMessageA(upgraders_check, BM_SETCHECK, value[0] == '0' ? BST_UNCHECKED : BST_CHECKED, 0); /* and this */
    ini_get("money_pickup_fix", value, sizeof(value));
    SendMessageA(money_check, BM_SETCHECK, value[0] == '0' ? BST_UNCHECKED : BST_CHECKED, 0); /* and this */
    ini_get("animate_stinger", value, sizeof(value));
    SendMessageA(stinger_check, BM_SETCHECK, value[0] == '0' ? BST_UNCHECKED : BST_CHECKED, 0); /* and this */
    ini_get("upgrade_cash_message", value, sizeof(value));
    SendMessageA(cash_check, BM_SETCHECK, value[0] == '0' ? BST_UNCHECKED : BST_CHECKED, 0); /* and this */
    update_enabled();
}

/* ---- disc image -------------------------------------------------------------- */

/* Whether the disc image exists; a relative path is taken from the game's folder, as the game does. */
static int disc_found(const char *disc)
{
    char path[MAX_PATH];
    char name[MAX_PATH];
    size_t n;
    DWORD a;

    /* quotes around the path are allowed, as in the game */
    while (*disc == ' ' || *disc == '"')
    {
        disc++;
    }
    snprintf(name, sizeof(name), "%s", disc);
    n = strlen(name);
    while (n > 0 && (name[n - 1] == '"' || name[n - 1] == ' '))
    {
        name[--n] = 0;
    }
    disc = name;
    if (disc[0] == 0)
    {
        return 0;
    }
    if (disc[0] == '\\' || disc[0] == '/' || (disc[0] != 0 && disc[1] == ':'))
    {
        snprintf(path, sizeof(path), "%s", disc);
    }
    else
    {
        snprintf(path, sizeof(path), "%s%s", exe_dir, disc);
    }
    a = GetFileAttributesA(path);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

/* Says the disc image was not found and lets the player pick it. 0 if they gave up. */
static int ask_for_disc(HWND hwnd, char *disc, int size)
{
    char msg[MAX_PATH + 512];
    OPENFILENAMEA ofn;
    char file[MAX_PATH];

    if (disc[0] == 0)
    {
        snprintf(msg, sizeof(msg),
                 "The port requires you to provide your own disk image of the NTSC-U version of Rogue Trip.\n\n"
                 "Choose OK to look for it.");
    }
    else
    {
        snprintf(msg, sizeof(msg),
                 "The disc image was not found:\n\n%s\n\n"
                 "The port requires you to provide your own disk image of the NTSC-U version of Rogue Trip.\n\n"
                 "Choose OK to look for it.",
                 disc);
    }
    if (MessageBoxA(hwnd, msg, TITLE, MB_ICONWARNING | MB_OKCANCEL) != IDOK)
    {
        return 0;
    }
    file[0] = 0;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = "PlayStation disc image (*.bin, *.cue)\0*.bin;*.cue\0All files (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = sizeof(file);
    ofn.lpstrTitle = "Find your Rogue Trip (USA) disc image";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameA(&ofn))
    {
        return 0;
    }
    snprintf(disc, size, "%s", file);
    return 1;
}

/* Writes what the window has to roguetrip.ini. */
static int save_settings(HWND hwnd, const char *disc)
{
    char resolution[64];
    int d = (int)SendMessageA(display_box, CB_GETCURSEL, 0, 0);
    int m = (int)SendMessageA(resolution_box, CB_GETCURSEL, 0, 0);
    int r = (int)SendMessageA(renderer_box, CB_GETCURSEL, 0, 0);
    int s = (int)SendMessageA(scale_box, CB_GETCURSEL, 0, 0);

    if (r < 0)
    {
        r = 1;
    }
    if (s < 0)
    {
        s = 4;
    }

    if (m < 0 || m >= mode_count)
    {
        m = 0;
    }
    if (mode_count > 0)
    {
        snprintf(resolution, sizeof(resolution), "%dx%d@%d", modes[m].w, modes[m].h, modes[m].hz);
    }
    else
    {
        strcpy(resolution, "960x720@60");
    }
    if (!ini_save(disc, display_keys[d < 0 ? DEFAULT_DISPLAY : d], resolution, renderer_keys[r < 0 ? 0 : r], scale_keys[s < 0 ? 0 : s]))
    {
        MessageBoxA(hwnd, "Could not write roguetrip.ini.", TITLE, MB_ICONERROR | MB_OK);
        return 0;
    }
    return 1;
}

static void play(HWND hwnd)
{
    char disc[MAX_PATH];
    char exe[MAX_PATH];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;

    ini_get("disc", disc, sizeof(disc));
    if ((!disc_found(disc) && !ask_for_disc(hwnd, disc, sizeof(disc))) || !save_settings(hwnd, disc))
    {
        return;
    }
    snprintf(exe, sizeof(exe), "%sroguetrip.exe", exe_dir);
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    if (!CreateProcessA(exe, NULL, NULL, NULL, FALSE, 0, NULL, exe_dir, &si, &pi))
    {
        MessageBoxA(hwnd, "Could not start roguetrip.exe.", TITLE, MB_ICONERROR | MB_OK);
        return;
    }
    /* Stay up, and so in the foreground, until the game's window exists:
     * the game takes the foreground then, which Windows allows only while
     * the process that started it has it. Closing at once handed the
     * foreground back to the window behind (in fullscreen, where switching
     * the display mode takes a while), so keys went there: Enter in the
     * Explorer window the launcher was started from ran it again. */
    AllowSetForegroundWindow(pi.dwProcessId);
    starting = 1;
    {
        /* messages keep flowing meanwhile: the game's display mode change
         * waits for every window to take its WM_DISPLAYCHANGE */
        DWORD until = GetTickCount() + 10000;
        while ((LONG)(until - GetTickCount()) > 0)
        {
            MSG msg;
            HWND game;

            if (MsgWaitForMultipleObjects(1, &pi.hProcess, FALSE, 50, QS_ALLINPUT) == WAIT_OBJECT_0)
            {
                break; /* the game quit */
            }
            while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE))
            {
                TranslateMessage(&msg);
                DispatchMessageA(&msg);
            }
            game = FindWindowA("RogueTripPC", NULL);
            if (game != NULL && IsWindowVisible(game))
            {
                break;
            }
        }
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    starting = 0;
    DestroyWindow(hwnd);
}

/* ---- updates ------------------------------------------------------------------- */

static void set_updating(int to)
{
    updating = to;
    EnableWindow(update_button, to == 0);
    EnableWindow(play_button, to == 0);
    SetWindowTextA(update_button, to == 0 ? "Update" : to == 1 ? "Checking..." : "0%");
}

/* How the update goes (update.h). */
static void on_update(HWND hwnd, int what, int percent)
{
    char text[512];
    char disc[MAX_PATH];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;

    switch (what)
    {
        case UPDATE_CURRENT:
            MessageBoxA(hwnd, "You are already up to date.", TITLE, MB_ICONINFORMATION | MB_OK);
            break;
        case UPDATE_FOUND:
            snprintf(text, sizeof(text),
                     "Version %s is available. You have %s.\n\n"
                     "Download and install it now? The launcher starts again by itself, and your settings and saves stay.",
                     update_version(), PORT_VERSION);
            if (MessageBoxA(hwnd, text, TITLE, MB_ICONQUESTION | MB_YESNO) == IDYES)
            {
                set_updating(2);
                update_install(hwnd, exe_dir);
                return;
            }
            break;
        case UPDATE_PROGRESS:
            snprintf(text, sizeof(text), "%d%%", percent);
            SetWindowTextA(update_button, text);
            return;
        case UPDATE_DONE:
            ini_get("disc", disc, sizeof(disc));
            save_settings(hwnd, disc);
            snprintf(text, sizeof(text), "%slauncher.exe", exe_dir);
            memset(&si, 0, sizeof(si));
            si.cb = sizeof(si);
            if (CreateProcessA(text, NULL, NULL, NULL, FALSE, 0, NULL, exe_dir, &si, &pi))
            {
                AllowSetForegroundWindow(pi.dwProcessId);
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
            }
            else
            {
                MessageBoxA(hwnd, "The update is installed. Start the launcher again.", TITLE, MB_ICONINFORMATION | MB_OK);
            }
            DestroyWindow(hwnd);
            return;
        case UPDATE_FAILED:
            MessageBoxA(hwnd, update_error(), TITLE, MB_ICONERROR | MB_OK);
            break;
    }
    set_updating(0);
}

static HWND add(HWND parent, const char *cls, const char *text, DWORD style, int x, int y, int w, int h, int id)
{
    HWND c = CreateWindowExA(0, cls, text, WS_CHILD | WS_VISIBLE | style, scale(x), scale(y), scale(w), scale(h),
                             parent, (HMENU)(INT_PTR)id, GetModuleHandleA(NULL), NULL);
    SendMessageA(c, WM_SETFONT, (WPARAM)ui_font, TRUE);
    return c;
}

#define WIDTH   500
#define HEIGHT  660
#define GROUP_W (WIDTH - 24)

static void create_controls(HWND hwnd)
{
    const DWORD combo = CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP;
    const int lx = 24, cx = 120, cw = 356, row = 34;
    const int col2 = 228; /* the second column of checkboxes */
    int y = 40;

    add(hwnd, "BUTTON", "Video", BS_GROUPBOX, 12, 10, GROUP_W, 340, 0);
    add(hwnd, "STATIC", "Renderer", SS_LEFT, lx, y + 4, 90, 20, 0);
    renderer_box = add(hwnd, "COMBOBOX", "", combo, cx, y, cw, 200, ID_RENDERER);
    y += row;
    add(hwnd, "STATIC", "Display", SS_LEFT, lx, y + 4, 90, 20, 0);
    display_box = add(hwnd, "COMBOBOX", "", combo, cx, y, cw, 200, ID_DISPLAY);
    y += row;
    add(hwnd, "STATIC", "Resolution", SS_LEFT, lx, y + 4, 90, 20, 0);
    resolution_box = add(hwnd, "COMBOBOX", "", combo, cx, y, cw, 400, ID_RESOLUTION);
    y += row;
    add(hwnd, "STATIC", "FPS Limit", SS_LEFT, lx, y + 4, 90, 20, 0);
    fps_box = add(hwnd, "COMBOBOX", "", combo, cx, y, cw, 200, ID_FPS);
    y += row;
    add(hwnd, "STATIC", "Scaling", SS_LEFT, lx, y + 4, 90, 20, 0);
    scaling_box = add(hwnd, "COMBOBOX", "", combo, cx, y, cw, 200, ID_SCALING);
    y += row;
    add(hwnd, "STATIC", "Internal Reso", SS_LEFT, lx, y + 4, 90, 20, 0);
    scale_box = add(hwnd, "COMBOBOX", "", combo, cx, y, cw, 300, ID_SCALE);
    y += row;
    add(hwnd, "STATIC", "Filtering", SS_LEFT, lx, y + 4, 90, 20, 0);
    filter_box = add(hwnd, "COMBOBOX", "", combo, cx, y, cw, 200, ID_FILTER);
    y += row;
    add(hwnd, "STATIC", "Antialiasing", SS_LEFT, lx, y + 4, 90, 20, 0);
    antialias_box = add(hwnd, "COMBOBOX", "", combo, cx, y, cw, 200, ID_ANTIALIAS);
    y += row;
    stable_check = add(hwnd, "BUTTON", "Stable 3D", BS_AUTOCHECKBOX | WS_TABSTOP, lx, y + 2, 100, 20, ID_STABLE);
    vsync_check = add(hwnd, "BUTTON", "VSync", BS_AUTOCHECKBOX | WS_TABSTOP, 190, y + 2, 100, 20, ID_VSYNC);
    dither_check = add(hwnd, "BUTTON", "Dithering", BS_AUTOCHECKBOX | WS_TABSTOP, 356, y + 2, 100, 20, ID_DITHER);

    add(hwnd, "BUTTON", "Game", BS_GROUPBOX, 12, 360, GROUP_W, 246, 0);
    add(hwnd, "STATIC", "Controls", SS_LEFT, lx, 390, 90, 20, 0);
    add(hwnd, "BUTTON", "Keyboard and Mouse", BS_PUSHBUTTON | WS_TABSTOP, cx, 385, 174, 25, ID_KEYS);
    add(hwnd, "BUTTON", "Joystick", BS_PUSHBUTTON | WS_TABSTOP, cx + 182, 385, 174, 25, ID_JOYSTICK);
    add(hwnd, "STATIC", "Skip Intros", SS_LEFT, lx, 424, 90, 20, 0);
    skip_box = add(hwnd, "COMBOBOX", "", combo, cx, 420, cw, 200, ID_SKIP);
    add(hwnd, "STATIC", "Level", SS_LEFT, lx, 458, 90, 20, 0);
    level_box = add(hwnd, "COMBOBOX", "", combo, cx, 454, cw, 340, ID_LEVEL);
    add(hwnd, "STATIC", "Auto Mercenary", SS_LEFT, lx, 492, 94, 20, 0);
    car_box = add(hwnd, "COMBOBOX", "", combo, cx, 488, cw, 340, ID_CAR);
    credits_check = add(hwnd, "BUTTON", "Enable Credits music", BS_AUTOCHECKBOX | WS_TABSTOP, lx, 526, 196, 20, ID_CREDITS);
    money_check = add(hwnd, "BUTTON", "Add missing sprite to Cash pickup", BS_AUTOCHECKBOX | WS_TABSTOP, col2, 526, 250, 20, ID_MONEY);
    upgraders_check = add(hwnd, "BUTTON", "Show Upgraders in minimap", BS_AUTOCHECKBOX | WS_TABSTOP, lx, 550, 196, 20, ID_UPGRADERS);
    cash_check = add(hwnd, "BUTTON", "Show Cash needed for weapon upgrades", BS_AUTOCHECKBOX | WS_TABSTOP, col2, 550, 250, 20, ID_CASH);
    stinger_check = add(hwnd, "BUTTON", "Animate Stinger pickup", BS_AUTOCHECKBOX | WS_TABSTOP, lx, 574, 196, 20, ID_STINGER);

    version_text = add(hwnd, "STATIC", PORT_VERSION, SS_LEFT | SS_NOPREFIX, 14, 630, 200, 18, 0);
    update_button = add(hwnd, "BUTTON", "Update", BS_PUSHBUTTON | WS_TABSTOP, WIDTH - 200, 620, 90, 28, ID_UPDATE);
    play_button = add(hwnd, "BUTTON", "Play", BS_DEFPUSHBUTTON | WS_TABSTOP, WIDTH - 102, 620, 90, 28, ID_PLAY);
    fill_controls();
}

static LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
        case WM_CREATE:
            create_controls(hwnd);
            return 0;
        case WM_CLOSE:
            if (starting || updating == 2)
            {
                return 0; /* it closes by itself */
            }
            break;
        case WM_COMMAND:
            if (starting)
            {
                return 0; /* the second click of a double one started a second game */
            }
            if (updating && HIWORD(wp) == BN_CLICKED && !(LOWORD(wp) == IDCANCEL && updating == 1))
            {
                return 0;
            }
            switch (LOWORD(wp))
            {
                case ID_DISPLAY:
                case ID_RENDERER:
                case ID_SKIP:
                case ID_CAR:
                    if (HIWORD(wp) == CBN_SELCHANGE)
                    {
                        update_enabled();
                    }
                    break;
                case ID_KEYS:
                case ID_JOYSTICK:
                    controls_window(hwnd, LOWORD(wp) == ID_KEYS ? DEV_KEYS : DEV_JOY, ini_path, ui_font, dpi);
                    break;
                case ID_UPDATE:
                    set_updating(1);
                    update_check(hwnd);
                    break;
                case ID_PLAY:
                case IDOK:
                    play(hwnd);
                    break;
                case IDCANCEL: /* Escape */
                    DestroyWindow(hwnd);
                    break;
            }
            return 0;
        case WM_UPDATE:
            on_update(hwnd, (int)wp, (int)lp);
            return 0;
        case WM_CTLCOLORSTATIC:
            SetBkMode((HDC)wp, TRANSPARENT);
            if ((HWND)lp == version_text)
            {
                SetTextColor((HDC)wp, GetSysColor(COLOR_GRAYTEXT));
            }
            return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    WNDCLASSA wc;
    NONCLIENTMETRICSA ncm;
    RECT rc;
    HWND hwnd;
    HDC dc;
    MSG msg;
    char *p;
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;

    (void)prev;
    (void)cmd;
    SetProcessDPIAware();
    dc = GetDC(NULL);
    dpi = GetDeviceCaps(dc, LOGPIXELSY);
    ReleaseDC(NULL, dc);

    GetModuleFileNameA(NULL, exe_dir, sizeof(exe_dir));
    p = strrchr(exe_dir, '\\');
    if (p != NULL)
    {
        p[1] = 0;
    }
    snprintf(ini_path, sizeof(ini_path), "%sroguetrip.ini", exe_dir);

    InitCommonControls();
    memset(&ncm, 0, sizeof(ncm));
    ncm.cbSize = sizeof(ncm);
    SystemParametersInfoA(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    ui_font = CreateFontIndirectA(&ncm.lfMessageFont);
    list_modes();

    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = wndproc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    wc.lpszClassName = "RogueTripLauncher";
    RegisterClassA(&wc);

    SetRect(&rc, 0, 0, scale(WIDTH), scale(HEIGHT));
    AdjustWindowRect(&rc, style, FALSE);
    hwnd = CreateWindowA("RogueTripLauncher", TITLE, style, CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left,
                         rc.bottom - rc.top, NULL, NULL, inst, NULL);
    update_clean(exe_dir);
    ShowWindow(hwnd, show);

    while (GetMessageA(&msg, NULL, 0, 0) > 0)
    {
        if (!IsDialogMessageA(hwnd, &msg))
        {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    }
    update_clean(exe_dir); /* the launcher before this one may still have been closing */
    return 0;
}
