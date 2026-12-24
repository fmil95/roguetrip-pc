/*
 * binds.c: the controls in roguetrip.ini, for the game and for the launcher.
 *
 *   keys1=up:Up,W;down:Down,S;...      player 1's keyboard and mouse
 *   joystick1=up:D-Pad Up;...          and controller
 *   controller1=1                      which controller that is, 0 for none
 *
 * and the same with 2, and
 *
 *   invert_prowler=0 | 1               up and down swapped, for the keyboard and mouse
 *
 * Without a line, its default; what a line leaves out has
 * no key. A key without a name here is written as # and its code.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <xinput.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "binds.h"

#define LINE 2048
#define STICK 16000 /* how far a stick goes to count as pressed */

static const char *const action_keys[ACTIONS] = {"up", "down", "left", "right", "square", "cross", "circle", "triangle",
                                                 "l1", "r1", "l2", "r2", "start", "select", "jump", "turbo", "shield",
                                                 "previous", "next", "upgrade", "mine"};
/* the game's own words, from its options screen */
static const char *const action_names[ACTIONS] = {
    "Up", "Down", "Left", "Right", "Square (gas)", "Cross (tight turn)", "Circle (brake)", "Triangle (rear fire)",
    "L1 (toggle down)", "R1 (toggle up)", "L2 (fire weapon)", "R2 (fire gun)", "Start (pause)", "Select",
    "Jump", "Turbo", "Energy Shield", "Previous Weapon", "Next Weapon", "Upgrade Weapon", "Mine"};

static const struct
{
    int code;
    const char *name;
} key_names[] = {
    {VK_LBUTTON, "Left Mouse"}, {VK_RBUTTON, "Right Mouse"}, {VK_MBUTTON, "Middle Mouse"},
    {VK_XBUTTON1, "Mouse 4"}, {VK_XBUTTON2, "Mouse 5"}, {KEY_WHEEL_UP, "Wheel Up"}, {KEY_WHEEL_DOWN, "Wheel Down"},
    {VK_UP, "Up"}, {VK_DOWN, "Down"}, {VK_LEFT, "Left"}, {VK_RIGHT, "Right"},
    {VK_SPACE, "Space"}, {VK_RETURN, "Enter"}, {VK_BACK, "Backspace"}, {VK_TAB, "Tab"},
    {VK_LSHIFT, "Left Shift"}, {VK_RSHIFT, "Right Shift"}, {VK_LCONTROL, "Left Ctrl"}, {VK_RCONTROL, "Right Ctrl"},
    {VK_CAPITAL, "Caps Lock"}, {VK_INSERT, "Insert"}, {VK_DELETE, "Delete"}, {VK_HOME, "Home"}, {VK_END, "End"},
    {VK_PRIOR, "Page Up"}, {VK_NEXT, "Page Down"}, {VK_PAUSE, "Pause"}, {VK_SCROLL, "Scroll Lock"}, {VK_NUMLOCK, "Num Lock"},
    {VK_NUMPAD0, "Num 0"}, {VK_NUMPAD1, "Num 1"}, {VK_NUMPAD2, "Num 2"}, {VK_NUMPAD3, "Num 3"}, {VK_NUMPAD4, "Num 4"},
    {VK_NUMPAD5, "Num 5"}, {VK_NUMPAD6, "Num 6"}, {VK_NUMPAD7, "Num 7"}, {VK_NUMPAD8, "Num 8"}, {VK_NUMPAD9, "Num 9"},
    {VK_MULTIPLY, "Num *"}, {VK_ADD, "Num +"}, {VK_SUBTRACT, "Num -"}, {VK_DECIMAL, "Num ."}, {VK_DIVIDE, "Num /"},
    {VK_CLEAR, "Num Clear"},
};
#define KEY_NAMES ((int)(sizeof(key_names) / sizeof(key_names[0])))

static const char *const joy_names[JOY_INPUTS] = {
    "", "A", "B", "X", "Y", "LB", "RB", "LT", "RT", "Back", "Start", "L Stick Press", "R Stick Press",
    "D-Pad Up", "D-Pad Down", "D-Pad Left", "D-Pad Right", "L Stick Up", "L Stick Down", "L Stick Left", "L Stick Right",
    "R Stick Up", "R Stick Down", "R Stick Left", "R Stick Right"};

static const unsigned short default_keys[ACTIONS][SLOTS] = {
    {VK_UP, 'W'}, {VK_DOWN, 'S'}, {VK_LEFT, 'A'}, {VK_RIGHT, 'D'},
    {'J'}, {'K', VK_RCONTROL}, {'L', VK_LCONTROL}, {'I', VK_BACK},
    {'Q'}, {'E'}, {'Z', VK_RBUTTON}, {'C', VK_LBUTTON}, {VK_RETURN}, {VK_TAB},
    {VK_SPACE}, {VK_LSHIFT}, {VK_RSHIFT}, {KEY_WHEEL_DOWN}, {KEY_WHEEL_UP}, {'F'}, {'M'}};

static const unsigned short default_joy[ACTIONS][SLOTS] = {
    {JOY_UP}, {JOY_DOWN}, {JOY_LEFT}, {JOY_RIGHT}, {JOY_X}, {JOY_A}, {JOY_B}, {JOY_Y},
    {JOY_LB}, {JOY_RB}, {JOY_LT}, {JOY_RT}, {JOY_START}, {JOY_BACK}};

const char *binds_action(int action)
{
    return action_names[action];
}

/* The name in the file; for show, a key without one is what the player's keyboard has on it. */
static void input_name(int device, int input, int show, char *out, int size)
{
    int i;

    out[0] = 0;
    if (input == 0)
    {
        return;
    }
    if (device == DEV_JOY)
    {
        snprintf(out, size, "%s", input < JOY_INPUTS ? joy_names[input] : "");
        return;
    }
    for (i = 0; i < KEY_NAMES; i++)
    {
        if (key_names[i].code == input)
        {
            snprintf(out, size, "%s", key_names[i].name);
            return;
        }
    }
    if ((input >= 'A' && input <= 'Z') || (input >= '0' && input <= '9'))
    {
        snprintf(out, size, "%c", input);
    }
    else if (input >= VK_F1 && input <= VK_F24)
    {
        snprintf(out, size, "F%d", input - VK_F1 + 1);
    }
    else
    {
        WCHAR c = show ? (WCHAR)(MapVirtualKeyW(input, MAPVK_VK_TO_CHAR) & 0x7FFF) : 0;

        if (c <= ' ' || WideCharToMultiByte(CP_ACP, 0, &c, 1, out, size - 1, NULL, NULL) != 1)
        {
            snprintf(out, size, show ? "Key %d" : "#%d", input);
        }
        else
        {
            out[1] = 0;
        }
    }
}

void binds_name(int device, int input, char *out, int size)
{
    input_name(device, input, 1, out, size);
}

static int input_code(int device, const char *name)
{
    int i, n = device == DEV_JOY ? JOY_INPUTS : KEY_INPUTS;
    char s[32];

    if (name[0] == '#')
    {
        i = atoi(name + 1);
        return i > 0 && i < n ? i : 0;
    }
    for (i = 1; i < n; i++)
    {
        input_name(device, i, 0, s, sizeof(s));
        if (_stricmp(s, name) == 0)
        {
            return i;
        }
    }
    return 0;
}

/* The keyboard and mouse are player 1's, and each player has a controller. */
void binds_default(Binds *b, int device)
{
    memset(b->in[device], 0, sizeof(b->in[device]));
    if (device == DEV_KEYS)
    {
        memcpy(b->in[device][0], default_keys, sizeof(default_keys));
        b->invert_prowler = 0;
        return;
    }
    memcpy(b->in[device][0], default_joy, sizeof(default_joy));
    memcpy(b->in[device][1], default_joy, sizeof(default_joy));
    b->controller[0] = 1;
    b->controller[1] = 2;
}

static void parse(unsigned short in[ACTIONS][SLOTS], int device, char *text)
{
    char *part, *next;

    memset(in, 0, sizeof(in[0]) * ACTIONS);
    for (part = text; part != NULL; part = next)
    {
        char *names;
        int a, slot = 0;

        next = strchr(part, ';');
        if (next != NULL)
        {
            *next++ = 0;
        }
        names = strchr(part, ':');
        if (names == NULL)
        {
            continue;
        }
        *names++ = 0;
        for (a = 0; a < ACTIONS && _stricmp(action_keys[a], part) != 0; a++)
        {
        }
        while (a < ACTIONS && names != NULL && slot < SLOTS)
        {
            char *comma = strchr(names, ',');

            if (comma != NULL)
            {
                *comma++ = 0;
            }
            in[a][slot] = (unsigned short)input_code(device, names);
            slot += in[a][slot] != 0;
            names = comma;
        }
    }
}

/* E upgraded weapons at first, and was R1 too: files from then get the new key. */
static void move_upgrade_key(unsigned short in[ACTIONS][SLOTS])
{
    int a, s, on_r1 = 0, free = 1;

    for (a = 0; a < ACTIONS; a++)
    {
        for (s = 0; s < SLOTS; s++)
        {
            on_r1 |= a == ACT_R1 && in[a][s] == 'E';
            free &= in[a][s] != 'F';
        }
    }
    for (s = 0; s < SLOTS && on_r1; s++)
    {
        if (in[ACT_UPGRADE][s] == 'E')
        {
            in[ACT_UPGRADE][s] = free ? 'F' : 0;
        }
    }
}

/* Files from before there was a key for mines get it, unless it does something else already. */
static void add_mine_key(unsigned short in[2][ACTIONS][SLOTS])
{
    int p, a, s, has[2] = {0, 0};

    for (p = 0; p < 2; p++)
    {
        for (a = 0; a < ACTIONS; a++)
        {
            for (s = 0; s < SLOTS; s++)
            {
                has[p] |= in[p][a][s] != 0;
                if (in[p][a][s] == 'M')
                {
                    return;
                }
            }
        }
    }
    if (has[0] || has[1])
    {
        in[has[0] ? 0 : 1][ACT_MINE][0] = 'M';
    }
}

static const char *const line_keys[2] = {"keys", "joystick"};

void binds_load(Binds *b, const char *ini_path)
{
    char line[LINE];
    int d, p, keys_read = 0, mine_read = 0, keyboard = 1;
    FILE *f = fopen(ini_path, "r");

    binds_default(b, DEV_KEYS);
    binds_default(b, DEV_JOY);
    if (f == NULL)
    {
        return;
    }
    while (fgets(line, sizeof(line), f) != NULL)
    {
        char *value = strchr(line, '=');

        if (value == NULL)
        {
            continue;
        }
        *value++ = 0;
        value[strcspn(value, "\r\n")] = 0;
        if (strcmp(line, "keyboard") == 0)
        {
            keyboard = atoi(value);
        }
        if (strcmp(line, "invert_prowler") == 0)
        {
            b->invert_prowler = atoi(value) != 0;
        }
        for (p = 0; p < 2; p++)
        {
            char key[16];

            for (d = 0; d < 2; d++)
            {
                snprintf(key, sizeof(key), "%s%d", line_keys[d], p + 1);
                if (strcmp(line, key) == 0)
                {
                    mine_read |= d == DEV_KEYS && strstr(value, "mine:") != NULL;
                    parse(b->in[d][p], d, value);
                    keys_read |= d == DEV_KEYS;
                }
            }
            snprintf(key, sizeof(key), "controller%d", p + 1);
            if (strcmp(line, key) == 0)
            {
                int c = atoi(value);

                b->controller[p] = c >= 0 && c <= 4 ? c : 0;
            }
        }
    }
    fclose(f);
    if (keyboard == 2 && !keys_read)
    { /* from before there were keys1 and keys2 */
        memcpy(b->in[DEV_KEYS][1], b->in[DEV_KEYS][0], sizeof(b->in[0][0]));
        memset(b->in[DEV_KEYS][0], 0, sizeof(b->in[0][0]));
    }
    move_upgrade_key(b->in[DEV_KEYS][0]);
    move_upgrade_key(b->in[DEV_KEYS][1]);
    if (keys_read && !mine_read)
    {
        add_mine_key(b->in[DEV_KEYS]);
    }
}

static int is_ours(const char *line)
{
    static const char *const keys[] = {"keyboard=", "keys1=", "keys2=", "joystick1=", "joystick2=",
                                       "controller1=", "controller2=", "invert_prowler="};
    int i;

    for (i = 0; i < (int)(sizeof(keys) / sizeof(keys[0])); i++)
    {
        if (strncmp(line, keys[i], strlen(keys[i])) == 0)
        {
            return 1;
        }
    }
    return 0;
}

int binds_save(const Binds *b, const char *ini_path)
{
    static char text[64 * 1024];
    char line[LINE];
    size_t len = 0;
    int d, p, a, s, ok;
    FILE *f = fopen(ini_path, "r");

    text[0] = 0;
    if (f != NULL)
    {
        while (fgets(line, sizeof(line), f) != NULL)
        {
            size_t n = strlen(line);

            if (is_ours(line))
            {
                continue;
            }
            if (len + n + 2 > sizeof(text))
            {
                fclose(f);
                return 0; /* never cut the file short */
            }
            memcpy(text + len, line, n + 1);
            len += n;
        }
        fclose(f);
        if (len > 0 && text[len - 1] != '\n')
        {
            strcpy(text + len, "\n");
        }
    }
    f = fopen(ini_path, "w");
    if (f == NULL)
    {
        return 0;
    }
    fputs(text, f);
    for (d = 0; d < 2; d++)
    {
        for (p = 0; p < 2; p++)
        {
            const char *between = "";

            fprintf(f, "%s%d=", line_keys[d], p + 1);
            for (a = 0; a < ACTIONS; a++)
            {
                int n = 0;

                for (s = 0; s < SLOTS; s++)
                {
                    char name[32];

                    if (b->in[d][p][a][s] != 0)
                    {
                        input_name(d, b->in[d][p][a][s], 0, name, sizeof(name));
                        fprintf(f, n == 0 ? "%s%s:%s" : "%s%s%s", n == 0 ? between : ",", n == 0 ? action_keys[a] : "", name);
                        between = ";";
                        n++;
                    }
                }
                if (n == 0 && a == ACT_MINE && d == DEV_KEYS)
                { /* so that it is known to be empty, and not from before there was one */
                    fprintf(f, "%smine:", between);
                    between = ";";
                }
            }
            fprintf(f, "\n");
        }
    }
    fprintf(f, "controller1=%d\ncontroller2=%d\ninvert_prowler=%d\n", b->controller[0], b->controller[1], b->invert_prowler);
    ok = !ferror(f);
    return fclose(f) == 0 && ok;
}

unsigned binds_joystick(const XINPUT_STATE *s)
{
    static const struct
    {
        WORD bit;
        int input;
    } buttons[] = {
        {XINPUT_GAMEPAD_A, JOY_A}, {XINPUT_GAMEPAD_B, JOY_B}, {XINPUT_GAMEPAD_X, JOY_X}, {XINPUT_GAMEPAD_Y, JOY_Y},
        {XINPUT_GAMEPAD_LEFT_SHOULDER, JOY_LB}, {XINPUT_GAMEPAD_RIGHT_SHOULDER, JOY_RB},
        {XINPUT_GAMEPAD_BACK, JOY_BACK}, {XINPUT_GAMEPAD_START, JOY_START},
        {XINPUT_GAMEPAD_LEFT_THUMB, JOY_LS}, {XINPUT_GAMEPAD_RIGHT_THUMB, JOY_RS},
        {XINPUT_GAMEPAD_DPAD_UP, JOY_UP}, {XINPUT_GAMEPAD_DPAD_DOWN, JOY_DOWN},
        {XINPUT_GAMEPAD_DPAD_LEFT, JOY_LEFT}, {XINPUT_GAMEPAD_DPAD_RIGHT, JOY_RIGHT}};
    const XINPUT_GAMEPAD *g = &s->Gamepad;
    unsigned r = 0;
    int i;

    for (i = 0; i < (int)(sizeof(buttons) / sizeof(buttons[0])); i++)
    {
        if (g->wButtons & buttons[i].bit)
        {
            r |= 1u << buttons[i].input;
        }
    }
    if (g->bLeftTrigger > 64) r |= 1u << JOY_LT;
    if (g->bRightTrigger > 64) r |= 1u << JOY_RT;
    if (g->sThumbLY > STICK) r |= 1u << JOY_LS_UP;
    if (g->sThumbLY < -STICK) r |= 1u << JOY_LS_DOWN;
    if (g->sThumbLX < -STICK) r |= 1u << JOY_LS_LEFT;
    if (g->sThumbLX > STICK) r |= 1u << JOY_LS_RIGHT;
    if (g->sThumbRY > STICK) r |= 1u << JOY_RS_UP;
    if (g->sThumbRY < -STICK) r |= 1u << JOY_RS_DOWN;
    if (g->sThumbRX < -STICK) r |= 1u << JOY_RS_LEFT;
    if (g->sThumbRX > STICK) r |= 1u << JOY_RS_RIGHT;
    return r;
}
