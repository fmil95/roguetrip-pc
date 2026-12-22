/*
 * PC replacement for the PsyQ <libspu.h> (only what the game calls),
 * implemented over the voice interface of spu.h.
 */
#ifndef PSX_LIBSPU_H
#define PSX_LIBSPU_H
#include <sys/types.h>
#include "psxapi.h"

PSX_DECLS_BEGIN

#define SPU_OFF        0
#define SPU_ON         1
#define SPU_ON_ENV_OFF 2 /* keyed on, not sounding (yet) */
#define SPU_OFF_ENV_ON 3 /* keyed off, dying away */

#define SPU_VOICE_NOTE        (1 << 5)
#define SPU_VOICE_SAMPLE_NOTE (1 << 6)

typedef struct
{
    short left, right;
} SpuVolume;

typedef struct
{
    u_long voice; /* a bit for each voice */
    u_long mask;  /* the attributes to set */
    SpuVolume volume, volmode, volumex;
    u_short pitch, note, sample_note;
    short envx;
    u_long addr, loop_addr;
    long a_mode, s_mode, r_mode;
    u_short ar, dr, sr, rr, sl;
    u_short adsr1, adsr2;
} SpuVoiceAttr;

PSXAPI void SpuInit(void);
PSXAPI void SpuQuit(void);
PSXAPI long SpuClearReverbWorkArea(long mode);
/* only the note and the sample's note can be set */
PSXAPI void SpuSetVoiceAttr(SpuVoiceAttr *arg);
PSXAPI void SpuSetVoiceRR(int voice, u_short rr);
PSXAPI void SpuGetVoiceRR(int voice, u_short *rr);
PSXAPI long SpuGetKeyStatus(u_long voice_bit);
PSXAPI long SpuSetReverb(long on_off);
PSXAPI int SpuSetNoiseClock(int n_clock);

PSX_DECLS_END
#endif
