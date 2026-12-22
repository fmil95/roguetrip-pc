/*
 * comb.c: the link cable between two consoles (libcomb).
 *
 * No cable is ever plugged in for now: the game asks for the state of the
 * line before anything else, and goes back to its menu when there is none.
 * A network link would answer _comb_control's commands and give "sio:"
 * (libapi.h's open, read, write) its two streams.
 */
#include "libcomb.h"

#define COMB_NOT_READY 0x80 /* status: the other end's DTR is off */

void AddCOMB(void)
{
}

void DelCOMB(void)
{
}

long _comb_control(unsigned long cmd, unsigned long arg, unsigned long param)
{
    if (cmd == 0 && arg == 0)
    {
        return COMB_NOT_READY;
    }
    return 0;
}
