/* PC replacement for the PsyQ <libpress.h>: the MDEC movie decoder,
 * implemented natively (port/src/psx/mdec.c). */
#ifndef PSX_LIBPRESS_H
#define PSX_LIBPRESS_H
#include <sys/types.h>
#include "psxapi.h"

PSX_DECLS_BEGIN
typedef u_short DECDCTTAB[34816];
typedef struct
{
    u_char iq_y[64];
    u_char iq_c[64];
    short dct[64];
} DECDCTENV;
PSXAPI void DecDCTReset(int mode);
PSXAPI DECDCTENV *DecDCTGetEnv(DECDCTENV *env);
PSXAPI DECDCTENV *DecDCTPutEnv(DECDCTENV *env);
PSXAPI int DecDCTBufSize(u_long *bs);
PSXAPI void DecDCTvlcBuild(u_short *table);
PSXAPI int DecDCTvlc2(u_long *bs, u_long *buf, DECDCTTAB table);
PSXAPI void DecDCTin(u_long *buf, int mode);
PSXAPI void DecDCTout(u_long *buf, int size);
PSXAPI int DecDCTinSync(int mode);
PSXAPI int DecDCToutSync(int mode);
PSXAPI int DecDCTvlc(u_long *bs, u_long *buf);
PSXAPI int DecDCTinCallback(void (*func)(PSX_ANYARGS));
PSXAPI int DecDCToutCallback(void (*func)(PSX_ANYARGS));
PSX_DECLS_END

#endif
