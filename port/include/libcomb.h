/* PC replacement for the PsyQ <libcomb.h>: the link cable (port/src/psx/comb.c). */
#ifndef PSX_LIBCOMB_H
#define PSX_LIBCOMB_H
#include <sys/types.h>
#include "psxapi.h"

PSX_DECLS_BEGIN

PSXAPI void AddCOMB(void);
PSXAPI void DelCOMB(void);
PSXAPI long _comb_control(unsigned long cmd, unsigned long arg, unsigned long param);

PSX_DECLS_END
#endif
