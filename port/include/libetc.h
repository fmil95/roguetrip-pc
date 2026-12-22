/*
 * PC replacement for the PsyQ <libetc.h>: vertical sync, interrupt
 * callbacks and video mode. The host drives the 60 Hz frame clock.
 */
#ifndef PSX_LIBETC_H
#define PSX_LIBETC_H

#include <sys/types.h>
#include "psxapi.h"

PSX_DECLS_BEGIN

#define MODE_NTSC 0
#define MODE_PAL  1

PSXAPI int VSync(int mode);
PSXAPI int VSyncCallback(void (*f)(PSX_ANYARGS));
PSXAPI int VSyncCallbacks(int ch, void (*f)(PSX_ANYARGS));
PSXAPI int ResetCallback(void);
PSXAPI int StopCallback(void);
PSXAPI int RestartCallback(void);
PSXAPI int CheckCallback(void);
PSXAPI long SetVideoMode(long mode);
PSXAPI long GetVideoMode(void);

PSX_DECLS_END

#endif /* PSX_LIBETC_H */
