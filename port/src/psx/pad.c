/*
 * pad.c: controllers (libpad). The driver filled the buffers given to
 * PadInitDirect at each vertical blank; here keyboard, mouse and XInput state is
 * written there in the same format: status, id, active-low button bits,
 * then the sticks (right x, y, left x, y). An XInput controller is a
 * DualShock in analog mode, the keyboard alone a digital pad.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <xinput.h>
#include <stdlib.h>
#include <string.h>

#include "binds.h"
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

/* ---- keys, mouse buttons and controller buttons -------------------------------- */

/* Every input has a number: keys and the mouse as in binds.h, then each
 * controller's. binds[] says what they do (binds.c reads it from
 * roguetrip.ini). Outside a level, Jump is Cross and Turbo is Square; what an
 * input was when it was pressed stays so until it is let go. */
#define PADS         4
#define PAD_INPUT(c) (KEY_INPUTS + (c) * JOY_INPUTS)
#define INPUTS       PAD_INPUT(PADS)
#define QUICK_BLANKS 5 /* a quick click lasts long enough for the game to see it */

static struct
{
    unsigned short input;
    unsigned char player, action;
} binds[2 * 2 * ACTIONS * SLOTS];
static volatile int num_binds;
static Binds setup;
static volatile LONG held[INPUTS];
static volatile LONG quick[INPUTS];   /* blanks it still counts as held */
static volatile LONG playing_in[INPUTS]; /* was it pressed in a level? */
static volatile LONG hit[2][ACTIONS]; /* pressed since the game asked (psx_shortcuts) */
static volatile LONG wheel[2];        /* changes of weapon to do, next is positive */
static volatile LONG escapes;         /* psx_menu_quit */
static int has_keys[2];               /* a player with any key or mouse button */
static int mouse_port;                /* whose the mouse is */
static int escape_port;
static volatile unsigned playing_at;  /* when the game last asked, or 0 */

static const unsigned button_bits[ACT_BUTTONS] = {
    PAD_UP, PAD_DOWN, PAD_LEFT, PAD_RIGHT, PAD_SQUARE, PAD_CROSS, PAD_CIRCLE,
    PAD_TRIANGLE, PAD_L1, PAD_R1, PAD_L2, PAD_R2, PAD_START, PAD_SELECT};

static int is_mouse(int input)
{
    return (input >= VK_LBUTTON && input <= VK_XBUTTON2 && input != VK_CANCEL) || input == KEY_WHEEL_UP ||
           input == KEY_WHEEL_DOWN;
}

static void load_binds(void)
{
    int d, p, a, s, n = 0, has_mouse[2] = {0, 0};

    if (num_binds != 0)
    {
        return;
    }
    binds_load(&setup, psx_ini_path());
    for (d = 0; d < 2; d++)
    {
        for (p = 0; p < 2; p++)
        {
            for (a = 0; a < ACTIONS; a++)
            {
                for (s = 0; s < SLOTS; s++)
                {
                    int in = setup.in[d][p][a][s];

                    if (in == 0 || (d == DEV_JOY && setup.controller[p] == 0))
                    {
                        continue;
                    }
                    if (d == DEV_KEYS)
                    {
                        has_keys[p] = 1;
                        has_mouse[p] |= is_mouse(in);
                    }
                    binds[n].input = (unsigned short)(d == DEV_KEYS ? in : PAD_INPUT(setup.controller[p] - 1) + in);
                    binds[n].player = (unsigned char)p;
                    binds[n].action = (unsigned char)a;
                    n++;
                }
            }
        }
    }
    escape_port = !has_keys[0] && has_keys[1];
    mouse_port = has_mouse[0] ? 0 : has_mouse[1] ? 1 : escape_port;
    num_binds = n;
}

static int playing(void)
{
    return playing_at != 0 && psx_vblank_count - playing_at < 15;
}

static void press(int input)
{
    int i;

    if (held[input])
    {
        return;
    }
    playing_in[input] = playing();
    held[input] = 1;
    for (i = 0; i < num_binds; i++)
    {
        int p = binds[i].player, a = binds[i].action;

        if (binds[i].input != input || a < ACT_BUTTONS || !playing_in[input])
        {
            continue;
        }
        if (a == ACT_NEXT || a == ACT_PREVIOUS)
        {
            LONG by = a == ACT_NEXT ? 1 : -1, w = wheel[p];

            w = w * by > 0 ? w + by : by;
            InterlockedExchange(&wheel[p], w > 3 ? 3 : w < -3 ? -3 : w);
        }
        else
        {
            hit[p][a] = 1;
        }
    }
}

static void release(int input)
{
    held[input] = 0;
}

/* is it held, for what the PC adds (own), or as a button? */
static int holds(int player, int action, int own)
{
    int i;

    for (i = 0; i < num_binds; i++)
    {
        int in = binds[i].input;

        if (binds[i].player == player && binds[i].action == action && (held[in] || (!own && quick[in] > 0)) &&
            !playing_in[in] == !own)
        {
            return 1;
        }
    }
    return 0;
}

/* The Prowler, a missile the player flies, is steered with the mouse. */
static volatile LONG moved_x, moved_y;
static volatile unsigned steering_at; /* when the game last asked, or 0 */
static volatile unsigned flying_at[2]; /* and for each player, whoever has the mouse */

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
    if (port == 0 || port == 1)
    {
        flying_at[port] = psx_vblank_count != 0 ? psx_vblank_count : 1;
    }
    if (port != mouse_port)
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
    if (setup.invert_prowler)
    {
        *y = -*y;
    }
    return 1;
}

/* button: Windows' code for it, VK_LBUTTON and so on */
void psx_pad_mouse(int button, int down)
{
    if (down)
    {
        press(button);
        quick[button] = QUICK_BLANKS;
    }
    else
    {
        release(button);
    }
}

/* notches: away from the player is positive */
void psx_pad_wheel(int notches)
{
    int input = notches > 0 ? KEY_WHEEL_UP : KEY_WHEEL_DOWN;

    for (notches = abs(notches); notches > 0; notches--)
    {
        press(input);
        release(input);
        quick[input] = QUICK_BLANKS;
    }
}

/* What is no button of the PS1's goes to the game directly, once a frame of a level. */
unsigned int psx_shortcuts(int port)
{
    static int turned[2]; /* the last change of weapon: the game wants a gap before the next */
    unsigned r = 0;
    LONG w;

    if (port < 0 || port > 1)
    {
        return 0;
    }
    if (!playing())
    {
        memset((void *)hit, 0, sizeof(hit));
        wheel[0] = wheel[1] = 0;
    }
    playing_at = psx_vblank_count != 0 ? psx_vblank_count : 1;
    if (InterlockedExchange(&hit[port][ACT_JUMP], 0) || holds(port, ACT_JUMP, 1))
    {
        r |= PSX_KEY_JUMP;
    }
    if (InterlockedExchange(&hit[port][ACT_TURBO], 0))
    {
        r |= PSX_KEY_TURBO | PSX_KEY_TURBO_START;
    }
    if (holds(port, ACT_TURBO, 1))
    {
        r |= PSX_KEY_TURBO;
    }
    if (InterlockedExchange(&hit[port][ACT_SHIELD], 0))
    {
        r |= PSX_KEY_SHIELD;
    }
    if (InterlockedExchange(&hit[port][ACT_MINE], 0))
    {
        r |= PSX_KEY_MINE;
    }
    if (InterlockedExchange(&hit[port][ACT_UPGRADE], 0))
    {
        r |= PSX_KEY_USE | PSX_KEY_USE_START;
    }
    if (holds(port, ACT_UPGRADE, 1))
    {
        r |= PSX_KEY_USE;
    }
    w = wheel[port];
    if (turned[port] || w == 0)
    {
        turned[port] = 0;
    }
    else
    {
        turned[port] = 1;
        r |= w > 0 ? PSX_KEY_WEAPON_UP : PSX_KEY_WEAPON_DOWN;
        InterlockedExchangeAdd(&wheel[port], w > 0 ? -1 : 1);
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

/* Lets go of every key, when the window loses the keyboard. */
void psx_pad_release(void)
{
    int i;

    for (i = 0; i < KEY_INPUTS; i++)
    {
        release(i);
    }
}

/* platform.c passes left and right Shift and Ctrl apart */
void psx_pad_key(int vk, int down)
{
    if (vk <= 0 || vk > 255)
    {
        return;
    }
    if (!down)
    {
        release(vk);
        return;
    }
    if (vk == VK_ESCAPE && !held[vk])
    {
        InterlockedIncrement(&escapes);
    }
    press(vk);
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

static u_char sticks[PADS][4]; /* as in the buffers */
static int connected[PADS];

/* What the players' controllers do since the last blank. */
static void read_controllers(void)
{
    static int absent[PADS]; /* asking for a missing controller is slow: not at every blank */
    int c, i;

    for (c = 0; c < PADS; c++)
    {
        XINPUT_STATE s;
        unsigned now = 0;

        if ((setup.controller[0] != c + 1 && setup.controller[1] != c + 1) || (absent[c] > 0 && --absent[c] > 0))
        {
            continue;
        }
        connected[c] = XInputGetState(c, &s) == ERROR_SUCCESS;
        if (connected[c])
        {
            now = binds_joystick(&s);
            sticks[c][0] = axis(s.Gamepad.sThumbRX, 0);
            sticks[c][1] = axis(s.Gamepad.sThumbRY, 1);
            sticks[c][2] = axis(s.Gamepad.sThumbLX, 0);
            sticks[c][3] = axis(s.Gamepad.sThumbLY, 1);
        }
        else
        {
            absent[c] = 120;
        }
        for (i = 1; i < JOY_INPUTS; i++)
        {
            if (now >> i & 1)
            {
                press(PAD_INPUT(c) + i);
            }
            else
            {
                release(PAD_INPUT(c) + i);
            }
        }
    }
}

/* A player's sticks. A direction that was given something to do does only that. */
static void read_sticks(int player, int c, u_char out[4])
{
    int i;

    memcpy(out, sticks[c], 4);
    for (i = 0; i < num_binds; i++)
    {
        int in = binds[i].input - PAD_INPUT(c);

        if (binds[i].player != player || in < JOY_LS_UP || in >= JOY_INPUTS)
        {
            continue;
        }
        switch (in)
        {
            case JOY_RS_LEFT: case JOY_RS_RIGHT: out[0] = 128; break;
            case JOY_RS_UP: case JOY_RS_DOWN: out[1] = 128; break;
            case JOY_LS_LEFT: case JOY_LS_RIGHT: out[2] = 128; break;
            default: out[3] = 128; break;
        }
    }
}

/* The PS1 buttons that a player's inputs are. */
static unsigned bound_buttons(int player)
{
    unsigned bits = 0;
    int i, invert = setup.invert_prowler && flying_at[player] != 0 && psx_vblank_count - flying_at[player] < 15;

    for (i = 0; i < num_binds; i++)
    {
        int in = binds[i].input, a = binds[i].action;

        if (binds[i].player != player || a >= ACT_BUTTONS || !(held[in] || quick[in] > 0))
        {
            continue;
        }
        /* the mouse flies the Prowler: only the arrow keys do too */
        if (a <= ACT_RIGHT && in < KEY_INPUTS && !(in >= VK_LEFT && in <= VK_DOWN) && player == mouse_port &&
            psx_pad_steering())
        {
            continue;
        }
        if (invert && in < KEY_INPUTS && (a == ACT_UP || a == ACT_DOWN))
        {
            a = a == ACT_UP ? ACT_DOWN : ACT_UP;
        }
        bits |= button_bits[a];
    }
    if (holds(player, ACT_JUMP, 0))
    {
        bits |= PAD_CROSS;
    }
    if (holds(player, ACT_TURBO, 0))
    {
        bits |= PAD_SQUARE;
    }
    if (player == escape_port && held[VK_ESCAPE])
    {
        bits |= PAD_TRIANGLE;
    }
    return bits;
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
static void vibrate(int port, int controller)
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
        XInputSetState(controller, &v);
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
    int port, i;

    if (!pad_started)
    {
        return;
    }
    read_controllers();
    for (port = 0; port < 2; port++)
    {
        u_char *b = pad_buf[port];
        int c = setup.controller[port] - 1;
        int there = c >= 0 && connected[c], plugged = port == 0 || has_keys[port];
        unsigned bits;

        if (b == NULL)
        {
            continue;
        }
        if (there)
        {
            vibrate(port, c);
        }
        b[1] = there ? 0x73 : 0x41;
        bits = bound_buttons(port) | scripted_buttons(port, &plugged);
        if (!there && !plugged)
        {
            b[0] = 0xFF;
            continue;
        }
        if (there)
        {
            read_sticks(port, c, &b[4]);
        }
        b[2] = (u_char)~bits;
        b[3] = (u_char)(~bits >> 8);
        b[0] = 0x00;
    }
    for (i = 0; i < INPUTS; i++)
    {
        if (quick[i] > 0)
        {
            quick[i]--;
        }
    }
}

void PadInitDirect(unsigned char *pad1, unsigned char *pad2)
{
    load_binds();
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
