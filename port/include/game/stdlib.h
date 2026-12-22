/* The C library as the game's PsyQ headers declare it. The game declares
 * some of it itself with other return types (see decomp src/main/sdk.h), so
 * its names are kept apart from the C runtime's: psx.dll has them as
 * psx_<name> (port/src/psx/libc.c). */
#ifndef GAME_STDLIB_H
#define GAME_STDLIB_H
#include <stddef.h>
#include "psxapi.h"
PSX_DECLS_BEGIN
#undef RAND_MAX
#define RAND_MAX 32767
int rand(void);
void srand(unsigned int seed);
PSX_DECLS_END
#endif
