/*
 * PC replacement for the PsyQ <libsnd.h>. libsnd is written natively on
 * top of the voice-level SPU interface in spu.h; the SPU behind that
 * interface is the only emulated audio part, and can be replaced by a
 * native mixer without touching this layer.
 */
#ifndef PSX_LIBSND_H
#define PSX_LIBSND_H

#include <sys/types.h>
#include "psxapi.h"

PSX_DECLS_BEGIN

#define SSPLAY_INFINITY 0
#define SS_NOTICK       0x1000
#define SS_NOTICK0      0
#define SS_TICK60       1
#define SS_TICK240      2
#define SS_TICK120      3
#define SS_TICK50       4
#define SS_TICKVSYNC    5
#define SS_TICKMODE_MAX 6
#define SSPLAY_PAUSE    0
#define SSPLAY_PLAY     1
#define SS_SOFF         0
#define SS_SON          1
#define SS_MIX          0
#define SS_REV          1
#define SS_SERIAL_A     0
#define SS_SERIAL_B     1
#define SS_MUTE_OFF     0
#define SS_MUTE_ON      1
#define SS_IMEDIATE     0
#define SS_IMMEDIATE    0
#define SS_WAIT_COMPLETED 1

#define SS_REV_TYPE_OFF      0
#define SS_REV_TYPE_ROOM     1
#define SS_REV_TYPE_STUDIO_A 2
#define SS_REV_TYPE_STUDIO_B 3
#define SS_REV_TYPE_STUDIO_C 4
#define SS_REV_TYPE_HALL     5
#define SS_REV_TYPE_SPACE    6
#define SS_REV_TYPE_ECHO     7
#define SS_REV_TYPE_DELAY    8
#define SS_REV_TYPE_PIPE     9

typedef void (*SsMarkCallbackProc)(short, short, short);

typedef struct VabHdr
{
    long form;
    long ver;
    long id;
    unsigned long fsize;
    unsigned short reserved0;
    unsigned short ps;
    unsigned short ts;
    unsigned short vs;
    unsigned char mvol;
    unsigned char pan;
    unsigned char attr1;
    unsigned char attr2;
    unsigned long reserved1;
} VabHdr;

typedef struct ProgAtr
{
    unsigned char tones;
    unsigned char mvol;
    unsigned char prior;
    unsigned char mode;
    unsigned char mpan;
    char reserved0;
    short attr;
    unsigned long reserved1;
    unsigned long reserved2;
} ProgAtr;

typedef struct VagAtr
{
    unsigned char prior;
    unsigned char mode;
    unsigned char vol;
    unsigned char pan;
    unsigned char center;
    unsigned char shift;
    unsigned char min;
    unsigned char max;
    unsigned char vibW;
    unsigned char vibT;
    unsigned char porW;
    unsigned char porT;
    unsigned char pbmin;
    unsigned char pbmax;
    unsigned char reserved1;
    unsigned char reserved2;
    unsigned short adsr1;
    unsigned short adsr2;
    short prog;
    short vag;
    short reserved[4];
} VagAtr;

PSXAPI void SsInit(void);
PSXAPI void SsQuit(void);
PSXAPI void SsStart(void);
PSXAPI void SsStart2(void);
PSXAPI void SsEnd(void);
PSXAPI void SsSetTableSize(char *table, short s_max, short t_max);
PSXAPI void SsSetTickMode(long tick_mode);
PSXAPI void SsSetMono(void);
PSXAPI void SsSetStereo(void);
PSXAPI void SsSetMVol(short voll, short volr);
PSXAPI void SsSetSerialAttr(char s_num, char attr, char mode);
PSXAPI void SsSetSerialVol(char s_num, short voll, short volr);
PSXAPI void SsSeqCalledTbyT(void);

PSXAPI short SsVabOpenHead(unsigned char *addr, short vabid);
PSXAPI short SsVabOpenHeadSticky(unsigned char *addr, short vabid, unsigned long sbaddr);
PSXAPI short SsVabTransBody(unsigned char *addr, short vabid);
PSXAPI short SsVabTransBodyPartly(unsigned char *addr, unsigned long bufsize, short vabid);
PSXAPI short SsVabTransCompleted(short immediateFlag);
PSXAPI void SsVabClose(short vabid);

PSXAPI short SsSeqOpen(unsigned long *addr, short vab_id);
PSXAPI void SsSeqClose(short seq_access_num);
PSXAPI void SsSeqPlay(short seq_access_num, char play_mode, short l_count);
PSXAPI void SsSeqPause(short seq_access_num);
PSXAPI void SsSeqReplay(short seq_access_num);
PSXAPI void SsSeqStop(short seq_access_num);
PSXAPI void SsSeqSetVol(short seq_access_num, short voll, short volr);
PSXAPI void SsSeqSetCrescendo(short seq_access_num, short vol, long v_time);
PSXAPI short SsSepOpen(unsigned long *addr, short vab_id, short seq_num);
PSXAPI void SsSepClose(short sep_access_num);
PSXAPI void SsSepPlay(short sep_access_num, short seq_num, char play_mode, short l_count);
PSXAPI void SsSepPause(short sep_access_num, short seq_num);
PSXAPI void SsSepReplay(short sep_access_num, short seq_num);
PSXAPI void SsSepStop(short sep_access_num, short seq_num);
PSXAPI void SsSepSetVol(short sep_access_num, short seq_num, short voll, short volr);
PSXAPI void SsSepSetCrescendo(short sep_access_num, short seq_num, short vol, long v_time);
PSXAPI short SsIsEos(short access_num, short seq_num);
PSXAPI void SsSetMarkCallback(short access_num, short seq_num, SsMarkCallbackProc proc);
PSXAPI void SsChannelMute(short sep_no, short seq_no, long channels);

PSXAPI long SsVoKeyOn(long vab_pro, long pitch, unsigned short volL, unsigned short volR);
PSXAPI long SsVoKeyOff(long vab_pro, long pitch);
PSXAPI void SsUtAllKeyOff(short mode);
PSXAPI short SsUtChangePitch(short voice, short vabId, short prog, short old_note, short old_fine, short new_note,
                             short new_fine);
/* voices picked by the game (its own 24-voice engine) */
PSXAPI short SsUtKeyOnV(short voice, short vabId, short prog, short tone, short note, short fine, short voll,
                        short volr);
PSXAPI short SsUtKeyOffV(short voice);
PSXAPI short SsUtSetVVol(short voice, short voll, short volr);
PSXAPI void SsUtFlush(void);
PSXAPI short SsUtGetProgAtr(short vabId, short progNum, ProgAtr *progatrptr);
PSXAPI short SsUtGetVagAtr(short vabId, short progNum, short toneNum, VagAtr *vagatrptr);
PSXAPI short SsVabTransfer(unsigned char *vh_addr, unsigned char *vb_addr, short vabid, short i_flag);
PSXAPI char SsSetReservedVoice(char voices);
typedef struct SndVolume
{
    unsigned short left, right;
} SndVolume;
PSXAPI void SsGetMVol(SndVolume *m_vol);
PSXAPI short SsUtSetDetVVol(short voice, short detvoll, short detvolr);
PSXAPI void SsUtReverbOn(void);
PSXAPI void SsUtReverbOff(void);
PSXAPI short SsUtSetReverbType(short type);
PSXAPI void SsUtSetReverbDepth(short ldepth, short rdepth);

PSX_DECLS_END

#endif /* PSX_LIBSND_H */
