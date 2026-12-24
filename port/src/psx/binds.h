/*
 * binds.h: which keys, mouse buttons and controller buttons do what, for each
 * player. The launcher writes them to roguetrip.ini and the game reads them.
 */
#ifndef BINDS_H
#define BINDS_H

/* what can be done: the PS1 controller's buttons, and what the PC adds */
enum
{
    ACT_UP,
    ACT_DOWN,
    ACT_LEFT,
    ACT_RIGHT,
    ACT_SQUARE,
    ACT_CROSS,
    ACT_CIRCLE,
    ACT_TRIANGLE,
    ACT_L1,
    ACT_R1,
    ACT_L2,
    ACT_R2,
    ACT_START,
    ACT_SELECT,
    ACT_BUTTONS, /* how many are buttons */
    ACT_JUMP = ACT_BUTTONS,
    ACT_TURBO,
    ACT_SHIELD,
    ACT_PREVIOUS,
    ACT_NEXT,
    ACT_UPGRADE,
    ACT_MINE,
    ACTIONS
};

/* Keys and mouse buttons are Windows' virtual key codes, and the wheel's two
 * directions. 0 is none, for controllers too. */
#define KEY_WHEEL_UP   256
#define KEY_WHEEL_DOWN 257
#define KEY_INPUTS     258

enum
{
    JOY_A = 1,
    JOY_B,
    JOY_X,
    JOY_Y,
    JOY_LB,
    JOY_RB,
    JOY_LT,
    JOY_RT,
    JOY_BACK,
    JOY_START,
    JOY_LS,
    JOY_RS,
    JOY_UP,
    JOY_DOWN,
    JOY_LEFT,
    JOY_RIGHT,
    JOY_LS_UP,
    JOY_LS_DOWN,
    JOY_LS_LEFT,
    JOY_LS_RIGHT,
    JOY_RS_UP,
    JOY_RS_DOWN,
    JOY_RS_LEFT,
    JOY_RS_RIGHT,
    JOY_INPUTS
};

#define DEV_KEYS 0 /* keyboard and mouse */
#define DEV_JOY  1
#define SLOTS    2 /* inputs for one action */

typedef struct Binds
{
    unsigned short in[2][2][ACTIONS][SLOTS]; /* by device and player */
    int controller[2]; /* each player's, from 1 to 4, or 0 for none */
    int invert_prowler; /* the keyboard and the mouse fly the Prowler with up and down swapped */
} Binds;

void binds_default(Binds *b, int device);
void binds_load(Binds *b, const char *ini_path);
/* Puts them in roguetrip.ini and keeps its other lines. 0 if it could not. */
int binds_save(const Binds *b, const char *ini_path);
const char *binds_action(int action);
/* What to show for an input: "Left Shift", "Wheel Up" */
void binds_name(int device, int input, char *out, int size);

struct _XINPUT_STATE;
/* the controller inputs that are pressed: bit n for input n */
unsigned binds_joystick(const struct _XINPUT_STATE *s);

#endif
