/*
 * pad.c: controllers (libpad). The driver filled the buffers given to
 * PadInitDirect at each vertical blank; here keyboard and XInput state is
 * written there in the same format: status, id, active-low button bits,
 * then the sticks (right x, y, left x, y). An XInput controller is a
 * DualShock in analog mode, the keyboard alone a digital pad.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <xinput.h>
#include <stdlib.h>
#include <string.h>

#include "libpad.h"
#include "psx_internal.h"
#include "psxpc.h"

/* PS1 button bits, as read from buffer bytes 2-3 (active low). */
enum
{
    PAD_SELECT = 0x0001,
    PAD_L3 = 0x0002,
    PAD_R3 = 0x0004,
    PAD_START = 0x0008,
    PAD_UP = 0x0010,
    PAD_RIGHT = 0x0020,
    PAD_DOWN = 0x0040,
    PAD_LEFT = 0x0080,
    PAD_L2 = 0x0100,
    PAD_R2 = 0x0200,
    PAD_L1 = 0x0400,
    PAD_R1 = 0x0800,
    PAD_TRIANGLE = 0x1000,
    PAD_CIRCLE = 0x2000,
    PAD_CROSS = 0x4000,
    PAD_SQUARE = 0x8000,
};

static u_char *pad_buf[2];
static int pad_started;
static volatile unsigned keys;
static volatile unsigned wasd; /* the D-pad's buttons held with W, A, S and D */

static const struct
{
    int vk;
    unsigned bit;
} keymap[] = {
    /* platform.c passes left and right Shift/Ctrl apart */
    {VK_UP, PAD_UP},          {'W', PAD_UP},
    {VK_DOWN, PAD_DOWN},      {'S', PAD_DOWN},
    {VK_LEFT, PAD_LEFT},      {'A', PAD_LEFT},
    {VK_RIGHT, PAD_RIGHT},    {'D', PAD_RIGHT},
    {'I', PAD_TRIANGLE},      {VK_BACK, PAD_TRIANGLE}, {VK_ESCAPE, PAD_TRIANGLE},
    {'J', PAD_SQUARE},
    {'K', PAD_CROSS},
    {'L', PAD_CIRCLE},        {VK_LCONTROL, PAD_CIRCLE},
    {'Q', PAD_L1},            {'E', PAD_R1},
    {'Z', PAD_L2},            {'C', PAD_R2},
    {VK_RETURN, PAD_START},   {VK_TAB, PAD_SELECT},
};

/* ---- mouse, and keys that do what took several buttons ---------------------- */

/* The left button is R2 (machine gun), the right one L2 (special weapon). A
 * quick click lasts long enough for the game to see it. */
#define CLICK_BLANKS 5
static const unsigned mouse_bit[2] = {PAD_R2, PAD_L2};
static volatile int mouse_down[2], mouse_left[2];

/* The rest goes to the game directly, once a frame of a level
 * (psx_shortcuts): Space jumps, left Shift is the turbo, right Shift the
 * energy shield, the wheel changes weapon, and E, which is R1 as well,
 * upgrades one where that is done. */
static volatile LONG shield_down, shield_hit, use_down, use_hit, wheel;
static volatile LONG escape_down, escapes; /* psx_menu_quit */

/* Space and left Shift are buttons outside a level. What they were when
 * pressed stays so until they are let go. */
typedef struct DualKey
{
    int vk;
    unsigned bit;
    volatile LONG button;    /* held, as that button */
    volatile LONG down, hit; /* held, as the game's own; and pressed since it asked */
} DualKey;
static DualKey dual[] = {{VK_SPACE, PAD_CROSS}, {VK_LSHIFT, PAD_SQUARE}};
#define JUMP  dual[0]
#define TURBO dual[1]
static volatile unsigned playing_at; /* when the game last asked, or 0 */

static int keyboard_port(void);

static int playing(void)
{
    return playing_at != 0 && psx_vblank_count - playing_at < 15;
}

/* The Prowler, a missile the player flies, is steered with the mouse. */
static volatile LONG moved_x, moved_y;
static volatile unsigned steering_at; /* when the game last asked, or 0 */

int psx_pad_steering(void)
{
    return steering_at != 0 && psx_vblank_count - steering_at < 15;
}

/* The mouse moved: right and down are positive. */
void psx_pad_move(int x, int y)
{
    InterlockedExchangeAdd(&moved_x, x);
    InterlockedExchangeAdd(&moved_y, y);
}

int psx_mouse_steer(int port, int *x, int *y)
{
    static int speed = -1;
    int was = psx_pad_steering();

    *x = *y = 0;
    if (port != keyboard_port())
    {
        return 0;
    }
    if (speed < 0)
    {
        speed = psx_setting("mouse_speed", 100);
        speed = speed < 1 ? 1 : speed > 1000 ? 1000 : speed;
    }
    steering_at = psx_vblank_count != 0 ? psx_vblank_count : 1;
    *x = InterlockedExchange(&moved_x, 0);
    *y = InterlockedExchange(&moved_y, 0);
    if (!was)
    {
        *x = *y = 0; /* from before it was launched */
    }
    *x = *x * speed / 100;
    *y = *y * speed / 100;
    return 1;
}

void psx_pad_mouse(int button, int down)
{
    mouse_down[button] = down;
    if (down)
    {
        mouse_left[button] = CLICK_BLANKS;
    }
}

/* notches: away from the player is positive */
void psx_pad_wheel(int notches)
{
    LONG w = wheel;

    if (!playing())
    {
        return;
    }
    w = (w > 0) == (notches > 0) ? w + notches : notches;
    InterlockedExchange(&wheel, w > 3 ? 3 : w < -3 ? -3 : w);
}

static int keyboard_port(void)
{
    static int port = -1;

    if (port < 0)
    {
        port = psx_setting("keyboard", 1) == 2 ? 1 : 0;
    }
    return port;
}

unsigned int psx_shortcuts(int port)
{
    static int turned; /* the wheel's last notch: the game wants a gap before the next */
    unsigned r = 0;
    LONG w;

    if (port != keyboard_port())
    {
        return 0;
    }
    if (!playing())
    {
        JUMP.hit = TURBO.hit = shield_hit = use_hit = wheel = 0;
    }
    playing_at = psx_vblank_count != 0 ? psx_vblank_count : 1;
    if (InterlockedExchange(&JUMP.hit, 0) || JUMP.down)
    {
        r |= PSX_KEY_JUMP;
    }
    if (InterlockedExchange(&TURBO.hit, 0))
    {
        r |= PSX_KEY_TURBO | PSX_KEY_TURBO_START;
    }
    if (TURBO.down)
    {
        r |= PSX_KEY_TURBO;
    }
    if (InterlockedExchange(&shield_hit, 0))
    {
        r |= PSX_KEY_SHIELD;
    }
    if (InterlockedExchange(&use_hit, 0))
    {
        r |= PSX_KEY_USE | PSX_KEY_USE_START;
    }
    if (use_down)
    {
        r |= PSX_KEY_USE;
    }
    w = wheel;
    if (turned || w == 0)
    {
        turned = 0;
    }
    else
    {
        turned = 1;
        r |= w > 0 ? PSX_KEY_WEAPON_UP : PSX_KEY_WEAPON_DOWN;
        InterlockedExchangeAdd(&wheel, w > 0 ? -1 : 1);
    }
    return r;
}

/* The main menu asks this each frame: Escape twice closes the game. Returns
 * whether it waits for the second time. What was pressed before the menu
 * came up does not count. */
int psx_menu_quit(void)
{
    static unsigned asked_at, first_at;
    static int waiting;
    unsigned now = psx_vblank_count;
    LONG n = InterlockedExchange(&escapes, 0);

    if (now - asked_at > 15)
    {
        n = 0;
        waiting = 0;
    }
    asked_at = now;
    if (waiting && now - first_at > 180)
    {
        waiting = 0;
    }
    if (n >= 2 || (n == 1 && waiting))
    {
        psx_quit();
    }
    if (n == 1)
    {
        waiting = 1;
        first_at = now;
    }
    return waiting;
}

/* Lets go of everything, when the window loses the keyboard. */
void psx_pad_release(void)
{
    keys = wasd = 0;
    mouse_down[0] = mouse_down[1] = 0;
    shield_down = use_down = escape_down = 0;
    JUMP.down = JUMP.button = TURBO.down = TURBO.button = 0;
}

void psx_pad_key(int vk, int down)
{
    int i;

    for (i = 0; i < 2; i++)
    {
        DualKey *k = &dual[i];

        if (k->vk != vk)
        {
            continue;
        }
        if (!down)
        {
            k->down = k->button = 0;
        }
        else if (!k->down && !k->button)
        {
            if (playing())
            {
                k->down = k->hit = 1;
            }
            else
            {
                k->button = 1;
            }
        }
    }
    if (vk == VK_ESCAPE)
    {
        if (down && !escape_down)
        {
            InterlockedIncrement(&escapes);
        }
        escape_down = down;
    }
    if (vk == VK_RSHIFT)
    {
        if (down && !shield_down)
        {
            shield_hit = 1;
        }
        shield_down = down;
    }
    if (vk == 'E')
    {
        if (down && !use_down)
        {
            use_hit = 1;
        }
        use_down = down;
    }
    for (i = 0; i < (int)(sizeof(keymap) / sizeof(keymap[0])); i++)
    {
        if (keymap[i].vk == vk)
        {
            volatile unsigned *held = vk == 'W' || vk == 'A' || vk == 'S' || vk == 'D' ? &wasd : &keys;

            if (down)
            {
                *held |= keymap[i].bit;
            }
            else
            {
                *held &= ~keymap[i].bit;
            }
        }
    }
}

/* A stick's position as the DualShock gave it: 0 to 255, 128 at rest. */
static u_char axis(int v, int invert)
{
    if (v > -6000 && v < 6000)
    {
        return 128;
    }
    v = 128 + (invert ? -v : v) / 256;
    return (u_char)(v < 0 ? 0 : v > 255 ? 255 : v);
}

static unsigned xinput_buttons(int index, int *connected, u_char sticks[4])
{
    XINPUT_STATE s;
    unsigned b = 0;
    WORD w;

    *connected = 0;
    if (XInputGetState(index, &s) != ERROR_SUCCESS)
    {
        return 0;
    }
    *connected = 1;
    w = s.Gamepad.wButtons;
    if (w & XINPUT_GAMEPAD_DPAD_UP) b |= PAD_UP;
    if (w & XINPUT_GAMEPAD_DPAD_DOWN) b |= PAD_DOWN;
    if (w & XINPUT_GAMEPAD_DPAD_LEFT) b |= PAD_LEFT;
    if (w & XINPUT_GAMEPAD_DPAD_RIGHT) b |= PAD_RIGHT;
    if (w & XINPUT_GAMEPAD_START) b |= PAD_START;
    if (w & XINPUT_GAMEPAD_BACK) b |= PAD_SELECT;
    if (w & XINPUT_GAMEPAD_LEFT_THUMB) b |= PAD_L3;
    if (w & XINPUT_GAMEPAD_RIGHT_THUMB) b |= PAD_R3;
    if (w & XINPUT_GAMEPAD_LEFT_SHOULDER) b |= PAD_L1;
    if (w & XINPUT_GAMEPAD_RIGHT_SHOULDER) b |= PAD_R1;
    if (w & XINPUT_GAMEPAD_A) b |= PAD_CROSS;
    if (w & XINPUT_GAMEPAD_B) b |= PAD_CIRCLE;
    if (w & XINPUT_GAMEPAD_X) b |= PAD_SQUARE;
    if (w & XINPUT_GAMEPAD_Y) b |= PAD_TRIANGLE;
    if (s.Gamepad.bLeftTrigger > 64) b |= PAD_L2;
    if (s.Gamepad.bRightTrigger > 64) b |= PAD_R2;
    sticks[0] = axis(s.Gamepad.sThumbRX, 0);
    sticks[1] = axis(s.Gamepad.sThumbRY, 1);
    sticks[2] = axis(s.Gamepad.sThumbLX, 0);
    sticks[3] = axis(s.Gamepad.sThumbLY, 1);
    return b;
}

/* Scripted input for testing: ROGUETRIP_INPUT="900+10=START,1500+5=CROSS"
 * holds START on pad 1 from vertical blank 900 for 10 blanks, and so on.
 * Pad 2's are written 2START; a script with any plugs pad 2 in. */
static const struct
{
    const char *name;
    unsigned bit;
} button_names[] = {
    {"SELECT", PAD_SELECT}, {"START", PAD_START},       {"UP", PAD_UP},         {"RIGHT", PAD_RIGHT},
    {"DOWN", PAD_DOWN},     {"LEFT", PAD_LEFT},         {"L2", PAD_L2},         {"R2", PAD_R2},
    {"L1", PAD_L1},         {"R1", PAD_R1},             {"TRIANGLE", PAD_TRIANGLE}, {"CIRCLE", PAD_CIRCLE},
    {"CROSS", PAD_CROSS},   {"SQUARE", PAD_SQUARE},
};

static unsigned scripted_buttons(int port, int *plugged)
{
    static const char *script;
    static int loaded;
    const char *p;
    unsigned bits = 0;

    if (!loaded)
    {
        loaded = 1;
        script = getenv("ROGUETRIP_INPUT");
    }
    for (p = script; p != NULL && *p != 0;)
    {
        char *end;
        unsigned long at = strtoul(p, &end, 10), len = 1;
        size_t n;
        int i, pad;

        if (*end == '+')
        {
            len = strtoul(end + 1, &end, 10);
        }
        if (*end != '=')
        {
            break;
        }
        p = end + 1;
        pad = 0;
        if (*p == '2')
        {
            pad = 1;
            p++;
        }
        if (pad == port)
        {
            *plugged = 1;
        }
        n = strcspn(p, ",");
        for (i = 0; i < (int)(sizeof(button_names) / sizeof(button_names[0])); i++)
        {
            if (pad == port && strlen(button_names[i].name) == n && _strnicmp(p, button_names[i].name, n) == 0 &&
                psx_vblank_count >= at && psx_vblank_count < at + len)
            {
                bits |= button_names[i].bit;
            }
        }
        p += n;
        if (*p == ',')
        {
            p++;
        }
    }
    return bits;
}

/* ---- vibration ------------------------------------------------------------ */

static unsigned char *act_data[2]; /* the game's, read at every blank */
static int act_len[2];
static unsigned char act_align[2][6] = {{0, 1, 255, 255, 255, 255}, {0, 1, 255, 255, 255, 255}};

/* Motor 0 is the DualShock's small one (on or off), motor 1 the large one
 * (its speed): XInput's right and left motors. */
static void vibrate(int port)
{
    static WORD was[2][2];
    XINPUT_VIBRATION v = {0, 0};
    int i;

    for (i = 0; act_data[port] != NULL && i < act_len[port] && i < 6; i++)
    {
        if (act_align[port][i] == 0 && act_data[port][i] != 0)
        {
            v.wRightMotorSpeed = 0x8000;
        }
        if (act_align[port][i] == 1)
        {
            v.wLeftMotorSpeed = (WORD)(act_data[port][i] * 257);
        }
    }
    if (v.wLeftMotorSpeed != was[port][0] || v.wRightMotorSpeed != was[port][1])
    {
        was[port][0] = v.wLeftMotorSpeed;
        was[port][1] = v.wRightMotorSpeed;
        XInputSetState(port, &v);
    }
}

void PadSetAct(int port, unsigned char *data, int len)
{
    port = (port >> 4) & 1;
    act_len[port] = len;
    act_data[port] = data;
}

int PadSetActAlign(int port, unsigned char *data)
{
    memcpy(act_align[(port >> 4) & 1], data, 6);
    return 1;
}

/* ---- the buffers ------------------------------------------------------------ */

/* Hardware thread, each vertical blank. */
void psx_pad_vblank(void)
{
    static int absent[2]; /* asking for a missing controller is slow: not at every blank */
    int keyboard;         /* the port the keyboard is on, from 1 */
    unsigned mouse = 0;
    int port, i;

    if (!pad_started)
    {
        return;
    }
    keyboard = keyboard_port() + 1;
    for (i = 0; i < 2; i++)
    {
        if (mouse_down[i] || mouse_left[i] > 0)
        {
            mouse |= mouse_bit[i];
        }
        if (mouse_left[i] > 0)
        {
            mouse_left[i]--;
        }
    }
    for (port = 0; port < 2; port++)
    {
        u_char *b = pad_buf[port];
        u_char sticks[4];
        unsigned bits = 0;
        int connected = 0, plugged = port == 0 || port == keyboard - 1;

        if (b == NULL)
        {
            continue;
        }
        if (absent[port] == 0 || --absent[port] == 0)
        {
            bits = xinput_buttons(port, &connected, sticks);
            if (!connected)
            {
                absent[port] = 120;
            }
        }
        if (connected)
        {
            vibrate(port);
        }
        b[1] = connected ? 0x73 : 0x41;
        bits |= scripted_buttons(port, &plugged);
        if (port == keyboard - 1)
        {
            bits |= keys | mouse | (psx_pad_steering() ? 0 : wasd) | (JUMP.button ? JUMP.bit : 0) | (TURBO.button ? TURBO.bit : 0);
        }
        if (!connected && !plugged)
        {
            b[0] = 0xFF;
            continue;
        }
        if (connected)
        {
            memcpy(&b[4], sticks, 4);
        }
        b[2] = (u_char)~bits;
        b[3] = (u_char)(~bits >> 8);
        b[0] = 0x00;
    }
}

void PadInitDirect(unsigned char *pad1, unsigned char *pad2)
{
    pad_buf[0] = pad1;
    pad_buf[1] = pad2;
    pad1[0] = pad2[0] = 0xFF;
}

void PadStartCom(void)
{
    pad_started = 1;
}

void PadStopCom(void)
{
    pad_started = 0;
}
