/* PC replacement for the PsyQ <libpad.h> (port/src/psx/pad.c). */
#ifndef PSX_LIBPAD_H
#define PSX_LIBPAD_H
#include <sys/types.h>
#include "psxapi.h"

PSX_DECLS_BEGIN

PSXAPI void PadInitDirect(unsigned char *pad1, unsigned char *pad2);
PSXAPI void PadStartCom(void);
PSXAPI void PadStopCom(void);
/* The vibration motors: `data` stays the game's, read at every blank. */
PSXAPI void PadSetAct(int port, unsigned char *data, int len);
PSXAPI int PadSetActAlign(int port, unsigned char *data);

PSX_DECLS_END
#endif
