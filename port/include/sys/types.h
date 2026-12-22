/*
 * PC replacement for the PsyQ <sys/types.h>: the BSD-style unsigned types.
 * The port is 32-bit, so long and pointers are 32 bits wide, as on the PS1.
 */
#ifndef PSX_SYS_TYPES_H
#define PSX_SYS_TYPES_H

#include <stddef.h>

typedef unsigned char u_char;
typedef unsigned short u_short;
typedef unsigned int u_int;
typedef unsigned long u_long;
typedef unsigned short ushort;
typedef unsigned int uint;

#endif /* PSX_SYS_TYPES_H */
