/* roguetrip.exe: starts the host (psx.dll) with the game's own main(). */
#include "psxpc.h"

extern "C" char __ImageBase; /* the start of this executable, from the linker */

extern "C" int game_main(void);

/* libcd's flag that a sector interrupt came while the MDEC was writing.
 * Sectors are taken as they come here, so it stays 0. */
extern "C" unsigned long StCdIntrFlag = 0;

static void run(void)
{
    game_main();
}

int main(int argc, char **argv)
{
    return psx_main(argc, argv, run, &__ImageBase);
}
