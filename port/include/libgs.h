/* PC replacement for the PsyQ <libgs.h> (only what the game calls). */
#ifndef PSX_LIBGS_H
#define PSX_LIBGS_H
#include <sys/types.h>
#include "psxapi.h"

PSX_DECLS_BEGIN

typedef struct
{
    u_long pmode;
    short px, py;
    u_short pw, ph;
    u_long *pixel;
    short cx, cy;
    u_short cw, ch;
    u_long *clut;
} GsIMAGE;

/* `im` points after the TIM's id word */
PSXAPI void GsGetTimInfo(u_long *im, GsIMAGE *tim);

PSX_DECLS_END
#endif
