/*
 * libsnd.c: native libsnd over the voice interface (spu.h).
 *
 * VAB banks: the header is parsed when opened and the samples are copied
 * into sound RAM. SsVoKeyOn picks the program's tones for the note,
 * allocates voices and keys them on.
 *
 * Sequences: SEQ (one sequence) and SEP (several) files are MIDI-like
 * event streams with running status. The sequencer advances them in real
 * time at each vertical blank: notes, program changes, volume (CC 7), pan
 * (CC 10), pitch bend, tempo (FF 51 and three bytes, no length; running
 * status carries over to it), and the libsnd marker (NRPN 99 = 40, then
 * CC 98 = data), which calls the game's mark callback.
 *
 * Volumes follow libsnd: bank, program and tone volumes and pans combine
 * with the note's volume into a raw SPU volume (at most 0x1555).
 */
#include <math.h>
#include <string.h>

#include "libsnd.h"
#include "libspu.h"
#include "psx_internal.h"
#include "spu.h"

/* ---- VAB banks ----------------------------------------------------------- */

#define MAX_VABS 16
#define MAX_VAGS 256

typedef struct
{
    int used;
    VabHdr hdr;
    ProgAtr progs[128];
    VagAtr tones[128][16]; /* by program number */
    uint32_t vag_addr[MAX_VAGS];
    uint32_t base;         /* sound RAM address of the body */
    uint32_t body_size;
    uint32_t body_done;    /* bytes transferred so far */
} Vab;

static Vab vabs[MAX_VABS];

static short open_head(unsigned char *addr, short vabid, uint32_t sbaddr, int sticky)
{
    Vab *v;
    uint8_t *p = addr;
    const uint16_t *vag_table;
    int prog, block, i;

    if (vabid < 0)
    {
        for (vabid = 0; vabid < MAX_VABS && vabs[vabid].used; vabid++)
        {
        }
    }
    if (vabid < 0 || vabid >= MAX_VABS)
    {
        return -1;
    }
    v = &vabs[vabid];
    memset(v, 0, sizeof(*v));
    memcpy(&v->hdr, p, sizeof(VabHdr));
    if (v->hdr.ps > 128)
    {
        return -1;
    }
    memcpy(v->progs, p + 0x20, sizeof(v->progs));
    /* the tone blocks belong, in order, to the programs that have tones;
     * like libsnd, record each program's block in its ProgAtr (the game
     * reads it back from the header) */
    block = 0;
    for (prog = 0; prog < 128 && block < v->hdr.ps; prog++)
    {
        if (v->progs[prog].tones == 0)
        {
            continue;
        }
        memcpy(v->tones[prog], p + 0x820 + block * 16 * 32, 16 * 32);
        *(uint32_t *)(p + 0x20 + prog * 16 + 8) = block;
        block++;
    }
    vag_table = (const uint16_t *)(p + 0x820 + v->hdr.ps * 16 * 32);
    v->body_size = 0;
    for (i = 1; i <= v->hdr.vs && i < MAX_VAGS; i++)
    {
        v->vag_addr[i] = v->body_size; /* relative until the base is known */
        v->body_size += (uint32_t)vag_table[i] << 3;
    }
    v->base = sticky ? sbaddr : spu_alloc(v->body_size);
    if (!sticky && v->base == 0 && v->body_size != 0)
    {
        return -1;
    }
    for (i = 1; i <= v->hdr.vs && i < MAX_VAGS; i++)
    {
        v->vag_addr[i] += v->base;
    }
    v->used = 1;
    return vabid;
}

short SsVabOpenHead(unsigned char *addr, short vabid)
{
    return open_head(addr, vabid, 0, 0);
}

short SsVabOpenHeadSticky(unsigned char *addr, short vabid, unsigned long sbaddr)
{
    return open_head(addr, vabid, sbaddr, 1);
}

short SsVabTransBody(unsigned char *addr, short vabid)
{
    Vab *v;

    if (vabid < 0 || vabid >= MAX_VABS || !vabs[vabid].used)
    {
        return -1;
    }
    v = &vabs[vabid];
    spu_upload(v->base, addr, v->body_size);
    v->body_done = v->body_size;
    return vabid;
}

/* Returns -2 while more data is expected, the VAB id once complete. */
short SsVabTransBodyPartly(unsigned char *addr, unsigned long bufsize, short vabid)
{
    Vab *v;
    uint32_t n;

    if (vabid < 0 || vabid >= MAX_VABS || !vabs[vabid].used)
    {
        return -1;
    }
    v = &vabs[vabid];
    n = v->body_size - v->body_done;
    if (n > bufsize)
    {
        n = (uint32_t)bufsize;
    }
    spu_upload(v->base + v->body_done, addr, n);
    v->body_done += n;
    return v->body_done >= v->body_size ? vabid : -2;
}

short SsVabTransCompleted(short immediateFlag)
{
    return 1; /* uploads are synchronous */
}

void SsVabClose(short vabid)
{
    if (vabid >= 0 && vabid < MAX_VABS && vabs[vabid].used)
    {
        spu_free(vabs[vabid].base); /* ignored for sticky banks */
        vabs[vabid].used = 0;
    }
}

/* ---- volumes and pitch ------------------------------------------------------- */

static void pan_scale(int pan, int32_t *l, int32_t *r)
{
    if (pan < 64)
    {
        *r = *r * pan / 63;
    }
    else
    {
        *l = *l * (127 - pan) / 63;
    }
}

/* SPU volume of a tone played at volume `v` (0..127) and pan `pan`, before
 * the sequence volume, as libsnd's _SsVmKeyOnNow works it out: the VAB,
 * program and tone volumes scale 0x3FFF, then the tone, program and note
 * pans (the VAB header's pan is not used). */
static void tone_volume(const Vab *vab, int prog, const VagAtr *t, int v, int pan, int32_t *lp, int32_t *rp)
{
    int32_t mix = v * (vab->hdr.mvol * 0x3FFF) / 16129;
    int32_t l, r;

    mix = mix * vab->progs[prog].mvol * t->vol / 16129;
    l = r = mix;
    pan_scale(t->pan, &l, &r);
    pan_scale(vab->progs[prog].mpan, &l, &r);
    pan_scale(pan, &l, &r);
    *lp = l;
    *rp = r;
}

/* A sequence's notes: the sequence volume, then the square of the result
 * (libsnd's volume curve; sound effects, SsVoKeyOn, play without either). */
static int16_t seq_volume(int32_t base, int seq)
{
    int32_t v = base * seq / 127;

    return (int16_t)(v * v / 0x3FFF);
}

/* SsVoKeyOn's left/right volumes as a volume and a pan, as libsnd does. */
static void lr_to_volpan(int vl, int vr, int *vol, int *pan)
{
    if (vr < vl)
    {
        *vol = vl;
        *pan = (vr << 6) / (vl ? vl : 1);
    }
    else
    {
        *vol = vr;
        *pan = 127 - vl * 63 / (vr ? vr : 1);
    }
}

/* libsnd's pitch table: 0x1000 * 2^((semitone + k/16) / 12), as the game's
 * copy has it (12 semitones, 16 steps each). */
static const uint16_t pitch_table[192] = {
    0x1000, 0x100E, 0x101D, 0x102C, 0x103B, 0x104A, 0x1059, 0x1068, 0x1078, 0x1087, 0x1096, 0x10A5, 0x10B5, 0x10C4, 0x10D4, 0x10E3,
    0x10F3, 0x1103, 0x1113, 0x1122, 0x1132, 0x1142, 0x1152, 0x1162, 0x1172, 0x1182, 0x1193, 0x11A3, 0x11B3, 0x11C4, 0x11D4, 0x11E5,
    0x11F5, 0x1206, 0x1216, 0x1227, 0x1238, 0x1249, 0x125A, 0x126B, 0x127C, 0x128D, 0x129E, 0x12AF, 0x12C1, 0x12D2, 0x12E3, 0x12F5,
    0x1306, 0x1318, 0x132A, 0x133C, 0x134D, 0x135F, 0x1371, 0x1383, 0x1395, 0x13A7, 0x13BA, 0x13CC, 0x13DE, 0x13F1, 0x1403, 0x1416,
    0x1428, 0x143B, 0x144E, 0x1460, 0x1473, 0x1486, 0x1499, 0x14AC, 0x14BF, 0x14D3, 0x14E6, 0x14F9, 0x150D, 0x1520, 0x1534, 0x1547,
    0x155B, 0x156F, 0x1583, 0x1597, 0x15AB, 0x15BF, 0x15D3, 0x15E7, 0x15FB, 0x1610, 0x1624, 0x1638, 0x164D, 0x1662, 0x1676, 0x168B,
    0x16A0, 0x16B5, 0x16CA, 0x16DF, 0x16F4, 0x170A, 0x171F, 0x1734, 0x174A, 0x175F, 0x1775, 0x178B, 0x17A1, 0x17B6, 0x17CC, 0x17E2,
    0x17F9, 0x180F, 0x1825, 0x183B, 0x1852, 0x1868, 0x187F, 0x1896, 0x18AC, 0x18C3, 0x18DA, 0x18F1, 0x1908, 0x191F, 0x1937, 0x194E,
    0x1965, 0x197D, 0x1995, 0x19AC, 0x19C4, 0x19DC, 0x19F4, 0x1A0C, 0x1A24, 0x1A3C, 0x1A55, 0x1A6D, 0x1A85, 0x1A9E, 0x1AB7, 0x1ACF,
    0x1AE8, 0x1B01, 0x1B1A, 0x1B33, 0x1B4C, 0x1B66, 0x1B7F, 0x1B98, 0x1BB2, 0x1BCC, 0x1BE5, 0x1BFF, 0x1C19, 0x1C33, 0x1C4D, 0x1C67,
    0x1C82, 0x1C9C, 0x1CB7, 0x1CD1, 0x1CEC, 0x1D07, 0x1D22, 0x1D3D, 0x1D58, 0x1D73, 0x1D8E, 0x1DA9, 0x1DC5, 0x1DE0, 0x1DFC, 0x1E18,
    0x1E34, 0x1E50, 0x1E6C, 0x1E88, 0x1EA4, 0x1EC1, 0x1EDD, 0x1EFA, 0x1F16, 0x1F33, 0x1F50, 0x1F6D, 0x1F8A, 0x1FA7, 0x1FC5, 0x1FE2,
};

/* libsnd's note2pitch: the note against the tone's centre, plus its fine
 * tune `shift` (a signed byte, in 128ths of a semitone, used in 16ths).
 * The fine tune raises the pitch. Bends and SsVoKeyOn's fine pitch scale
 * the result. */
static uint16_t tone_pitch(const VagAtr *t, int note, int fine, int bend_cents)
{
    int fine_tune = (signed char)t->shift;
    int d = note - t->center + 60, oct, idx;
    uint32_t pitch;

    if (fine_tune < 0)
    {
        fine_tune += 7;
    }
    if (d < 0)
    {
        d = 0;
    }
    oct = d / 12;
    idx = (d - oct * 12) * 16 + (fine_tune >> 3 > 15 ? 15 : fine_tune >> 3);
    if (idx < 0)
    {
        idx += 192;
        oct--;
    }
    pitch = pitch_table[idx];
    pitch = oct >= 5 ? pitch << (oct - 5) : pitch >> (5 - oct);
    if (fine != 0 || bend_cents != 0)
    {
        pitch = (uint32_t)(pitch * pow(2.0, (fine / 128.0 + bend_cents / 100.0) / 12.0));
    }
    return (uint16_t)(pitch > 0x3FFF ? 0x3FFF : pitch);
}

/* ---- voices ------------------------------------------------------------------- */

#define OWNER_NONE  -2
#define OWNER_VOKEY -1 /* SsVoKeyOn; else a sequence: access * 32 + seq */

typedef struct
{
    int owner;
    int channel;
    int vab, prog, tone;
    int note, fine;
    int32_t base_l, base_r; /* before the sequence volume */
} VoiceUse;

static VoiceUse voice_use[SPU_VOICES];
static int voice_age[SPU_VOICES], age_clock;

static int alloc_voice(void)
{
    int i, best = -1;

    for (i = 0; i < SPU_VOICES; i++)
    {
        if (!spu_voice_active(i))
        {
            return i;
        }
    }
    /* steal the oldest releasing voice, else the oldest */
    for (i = 0; i < SPU_VOICES; i++)
    {
        if (spu_voice_releasing(i) && (best < 0 || voice_age[i] < voice_age[best]))
        {
            best = i;
        }
    }
    if (best < 0)
    {
        best = 0;
        for (i = 1; i < SPU_VOICES; i++)
        {
            if (voice_age[i] < voice_age[best])
            {
                best = i;
            }
        }
    }
    spu_voice_key_off(best);
    return best;
}

/* Keys on every tone of the program that covers `note`; returns the voices. */
static long key_on(int owner, int channel, int vabid, int prog, int note, int fine, int vol, int pan, int bend,
                   int seq_l, int seq_r)
{
    Vab *v;
    long mask = 0;
    int t;

    if (vabid < 0 || vabid >= MAX_VABS || !vabs[vabid].used || prog < 0 || prog > 127)
    {
        return 0;
    }
    v = &vabs[vabid];
    for (t = 0; t < v->progs[prog].tones && t < 16; t++)
    {
        const VagAtr *tone = &v->tones[prog][t];
        int32_t l, r;
        int voice;

        if (note < tone->min || note > tone->max || tone->vag <= 0 || tone->vag >= MAX_VAGS)
        {
            continue;
        }
        voice = alloc_voice();
        tone_volume(v, prog, tone, vol, pan, &l, &r);
        voice_use[voice].owner = owner;
        voice_use[voice].channel = channel;
        voice_use[voice].vab = vabid;
        voice_use[voice].prog = prog;
        voice_use[voice].tone = t;
        voice_use[voice].note = note;
        voice_use[voice].fine = fine;
        voice_use[voice].base_l = l;
        voice_use[voice].base_r = r;
        voice_age[voice] = ++age_clock;
        spu_voice_set_start(voice, v->vag_addr[tone->vag]);
        spu_voice_set_pitch(voice, tone_pitch(tone, note, fine, bend));
        spu_voice_set_adsr(voice, tone->adsr1, tone->adsr2);
        spu_voice_set_reverb(voice, (tone->mode & 4) != 0);
        if (owner == OWNER_VOKEY)
        {
            spu_voice_set_volume(voice, (int16_t)l, (int16_t)r);
        }
        else
        {
            spu_voice_set_volume(voice, seq_volume(l, seq_l), seq_volume(r, seq_r));
        }
        spu_voice_key_on(voice);
        mask |= 1L << voice;
    }
    return mask;
}

/* vab_pro: VAB id << 8 | program; pitch: note << 8 | fine. Returns the
 * voices used, as a bit mask. */
long SsVoKeyOn(long vab_pro, long pitch, unsigned short volL, unsigned short volR)
{
    int vol, pan;

    lr_to_volpan(volL, volR, &vol, &pan);
    return key_on(OWNER_VOKEY, 0, (vab_pro >> 8) & 0xFF, vab_pro & 0x7F, (pitch >> 8) & 0x7F, pitch & 0xFF, vol, pan,
                  0, 127, 127);
}

long SsVoKeyOff(long vab_pro, long pitch)
{
    int vabid = (vab_pro >> 8) & 0xFF, prog = vab_pro & 0x7F;
    int note = (pitch >> 8) & 0x7F;
    int i;

    for (i = 0; i < SPU_VOICES; i++)
    {
        VoiceUse *u = &voice_use[i];
        if (u->owner == OWNER_VOKEY && u->vab == vabid && u->prog == prog && u->note == note)
        {
            spu_voice_key_off(i);
            u->owner = OWNER_NONE;
        }
    }
    return 0;
}

void SsUtAllKeyOff(short mode)
{
    int i;

    for (i = 0; i < SPU_VOICES; i++)
    {
        spu_voice_key_off(i);
        voice_use[i].owner = OWNER_NONE;
    }
}

short SsUtChangePitch(short voice, short vabId, short prog, short old_note, short old_fine, short new_note,
                      short new_fine)
{
    const VagAtr *tone;

    if (voice < 0 || voice >= SPU_VOICES || vabId < 0 || vabId >= MAX_VABS || !vabs[vabId].used)
    {
        return -1;
    }
    tone = &vabs[vabId].tones[prog & 0x7F][voice_use[voice].tone];
    /* The voice keeps the note it was keyed on with: SsVoKeyOff is asked for
     * that one (and the game passes it as old_note on every change). */
    spu_voice_set_pitch(voice, tone_pitch(tone, new_note, new_fine, 0));
    return 0;
}

/* Raw SPU volumes, as the game computes them. */
short SsUtSetDetVVol(short voice, short detvoll, short detvolr)
{
    if (voice < 0 || voice >= SPU_VOICES)
    {
        return -1;
    }
    spu_voice_set_volume(voice, detvoll, detvolr);
    return 0;
}

/* ---- voices picked by the game ------------------------------------------------------ */

static uint16_t voice_adsr1[SPU_VOICES], voice_adsr2[SPU_VOICES];

short SsUtKeyOnV(short voice, short vabId, short prog, short tone, short note, short fine, short voll, short volr)
{
    const Vab *v;
    const VagAtr *t;
    int vol, pan;
    int32_t l, r;

    if (voice < 0 || voice >= SPU_VOICES || vabId < 0 || vabId >= MAX_VABS || !vabs[vabId].used || prog < 0 ||
        prog > 127 || tone < 0 || tone > 15)
    {
        return -1;
    }
    v = &vabs[vabId];
    t = &v->tones[prog][tone];
    if (t->vag <= 0 || t->vag >= MAX_VAGS)
    {
        return -1;
    }
    lr_to_volpan(voll, volr, &vol, &pan);
    tone_volume(v, prog, t, vol, pan, &l, &r);
    voice_use[voice].owner = OWNER_NONE;
    voice_use[voice].tone = tone;
    voice_adsr1[voice] = t->adsr1;
    voice_adsr2[voice] = t->adsr2;
    spu_voice_set_start(voice, v->vag_addr[t->vag]);
    spu_voice_set_pitch(voice, tone_pitch(t, note, fine, 0));
    spu_voice_set_adsr(voice, t->adsr1, t->adsr2);
    spu_voice_set_reverb(voice, (t->mode & 4) != 0);
    spu_voice_set_volume(voice, (int16_t)l, (int16_t)r);
    spu_voice_key_on(voice);
    return voice;
}

short SsUtKeyOffV(short voice)
{
    if (voice < 0 || voice >= SPU_VOICES)
    {
        return -1;
    }
    spu_voice_key_off(voice);
    return 0;
}

/* 0..127 to the SPU's 0..0x3FFF, as libsnd does (times 129) */
short SsUtSetVVol(short voice, short voll, short volr)
{
    if (voice < 0 || voice >= SPU_VOICES)
    {
        return -1;
    }
    spu_voice_set_volume(voice, (int16_t)(voll * 129), (int16_t)(volr * 129));
    return 0;
}

/* key-ons and -offs take effect at once here */
void SsUtFlush(void)
{
}

short SsUtGetProgAtr(short vabId, short progNum, ProgAtr *p)
{
    if (vabId < 0 || vabId >= MAX_VABS || !vabs[vabId].used || progNum < 0 || progNum > 127)
    {
        return -1;
    }
    *p = vabs[vabId].progs[progNum];
    return 0;
}

short SsUtGetVagAtr(short vabId, short progNum, short toneNum, VagAtr *p)
{
    if (vabId < 0 || vabId >= MAX_VABS || !vabs[vabId].used || progNum < 0 || progNum > 127 || toneNum < 0 ||
        toneNum > 15)
    {
        return -1;
    }
    *p = vabs[vabId].tones[progNum][toneNum];
    return 0;
}

short SsVabTransfer(unsigned char *vh_addr, unsigned char *vb_addr, short vabid, short i_flag)
{
    short id = SsVabOpenHead(vh_addr, vabid);

    return id < 0 ? id : SsVabTransBody(vb_addr, id);
}

/* the voices libsnd may pick itself: only SsVoKeyOn and sequences do */
char SsSetReservedVoice(char voices)
{
    return voices;
}

/* ---- libspu ------------------------------------------------------------------------------ */

void SpuSetVoiceAttr(SpuVoiceAttr *a)
{
    int i, d;
    double pitch;

    if ((a->mask & (SPU_VOICE_NOTE | SPU_VOICE_SAMPLE_NOTE)) != (SPU_VOICE_NOTE | SPU_VOICE_SAMPLE_NOTE))
    {
        return;
    }
    /* notes are semitone << 8 | 128ths of one */
    d = ((a->note >> 8) - (a->sample_note >> 8)) * 128 + (a->note & 0x7F) - (a->sample_note & 0x7F);
    pitch = 4096.0 * pow(2.0, d / 1536.0);
    for (i = 0; i < SPU_VOICES; i++)
    {
        if (a->voice & (1u << i))
        {
            spu_voice_set_pitch(i, (uint16_t)(pitch > 0x3FFF ? 0x3FFF : pitch));
        }
    }
}

void SpuSetVoiceRR(int voice, u_short rr)
{
    if (voice >= 0 && voice < SPU_VOICES)
    {
        voice_adsr2[voice] = (uint16_t)((voice_adsr2[voice] & ~0x1F) | (rr & 0x1F));
        spu_voice_set_adsr(voice, voice_adsr1[voice], voice_adsr2[voice]);
    }
}

void SpuGetVoiceRR(int voice, u_short *rr)
{
    *rr = voice >= 0 && voice < SPU_VOICES ? voice_adsr2[voice] & 0x1F : 0;
}

long SpuGetKeyStatus(u_long voice_bit)
{
    int i;

    for (i = 0; i < SPU_VOICES; i++)
    {
        if (voice_bit & (1u << i))
        {
            if (!spu_voice_active(i))
            {
                return SPU_OFF;
            }
            return spu_voice_releasing(i) ? SPU_OFF_ENV_ON : SPU_ON;
        }
    }
    return -1;
}

long SpuSetReverb(long on_off)
{
    spu_set_reverb_enable(on_off == SPU_ON);
    return on_off;
}

int SpuSetNoiseClock(int n_clock)
{
    return n_clock; /* no voice of the game's plays noise */
}

/* ---- system --------------------------------------------------------------------- */

static int reverb_type;
static int16_t reverb_l, reverb_r;
static int tick_rate = 60;
static int cd_mix = 1;
static int16_t cd_l = 127, cd_r = 127;

static void update_cd_volume(void)
{
    spu_set_cd_mute(!cd_mix);
    spu_set_cd_volume((int16_t)(cd_l * 0x7FFF / 127), (int16_t)(cd_r * 0x7FFF / 127));
}

void SsInit(void)
{
    int i;

    spu_init();
    memset(vabs, 0, sizeof(vabs));
    for (i = 0; i < SPU_VOICES; i++)
    {
        voice_use[i].owner = OWNER_NONE;
    }
    update_cd_volume();
}

void SsQuit(void)
{
    SsUtAllKeyOff(0);
}

void SsStart(void)
{
}

void SsStart2(void)
{
}

void SsEnd(void)
{
}

void SsSetTableSize(char *table, short s_max, short t_max)
{
}

void SsSetTickMode(long tick_mode)
{
    static const int rates[] = {60, 60, 240, 120, 50, 60};
    tick_rate = rates[(tick_mode & 0xFFF) < 6 ? (tick_mode & 0xFFF) : 0];
}

void SsSetMono(void)
{
}

void SsSetStereo(void)
{
}

static SndVolume master;

void SsGetMVol(SndVolume *m_vol)
{
    *m_vol = master;
}

void SsSetMVol(short voll, short volr)
{
    master.left = voll;
    master.right = volr;
    spu_set_master_volume((int16_t)(voll * 0x3FFF / 127), (int16_t)(volr * 0x3FFF / 127));
}

/* Serial input A is the CD. attr SS_MIX: mixed in or not. */
void SsSetSerialAttr(char s_num, char attr, char mode)
{
    if (s_num == SS_SERIAL_A && attr == SS_MIX)
    {
        cd_mix = mode == SS_SON;
        update_cd_volume();
    }
}

void SsSetSerialVol(char s_num, short voll, short volr)
{
    if (s_num == SS_SERIAL_A)
    {
        cd_l = voll;
        cd_r = volr;
        update_cd_volume();
    }
}

void SsSeqCalledTbyT(void)
{
}

void SsUtReverbOn(void)
{
    spu_set_reverb_enable(1);
}

void SsUtReverbOff(void)
{
    spu_set_reverb_enable(0);
}

short SsUtSetReverbType(short type)
{
    if (type < 0 || type > 9)
    {
        return -1;
    }
    if (type != reverb_type)
    {
        psx_log("snd: reverb mode %d\n", type);
    }
    reverb_type = type;
    spu_set_reverb_mode(type);
    return type;
}

/* depth 0..127; libsnd scales it to the SPU's 0..0x7FFF at once */
void SsUtSetReverbDepth(short ldepth, short rdepth)
{
    reverb_l = (int16_t)(ldepth * 0x7FFF / 127);
    reverb_r = (int16_t)(rdepth * 0x7FFF / 127);
    if (ldepth != 0 || rdepth != 0)
    {
        psx_log("snd: reverb depth %d/%d\n", ldepth, rdepth);
    }
    spu_set_reverb_depth(reverb_l, reverb_r);
}

/* ---- sequencer ------------------------------------------------------------------- */

#define MAX_ACCESS 16
#define MAX_TRACKS 32

typedef struct
{
    const uint8_t *data;  /* first event */
    const uint8_t *pos;
    int resolution;       /* ticks per quarter note */
    uint32_t tempo0, tempo; /* microseconds per quarter note */
    double wait;          /* ticks until the next event */
    int running;
    int playing, paused, ended;
    int loops;            /* plays left; 0 = forever */
    int program[16], volume[16], pan[16], bend[16];
    int nrpn;
    long muted;
    int vol_l, vol_r;     /* 0..127 */
    double cresc_step, cresc_left, cresc_vol;
    SsMarkCallbackProc mark;
    unsigned starts;      /* counts SsSepPlay calls */
    int draining;         /* stopped: reading on to the end of the tick, markers only */
} Track;

typedef struct
{
    int used;
    int vab;
    int ntracks;
    Track tracks[MAX_TRACKS];
} Access;

static Access access_table[MAX_ACCESS];

static Track *track(short n, short s)
{
    if (n < 0 || n >= MAX_ACCESS || !access_table[n].used || s < 0 || s >= access_table[n].ntracks)
    {
        return NULL;
    }
    return &access_table[n].tracks[s];
}

static uint32_t vlq(const uint8_t **p)
{
    uint32_t v = 0;
    uint8_t c;

    do
    {
        c = *(*p)++;
        v = (v << 7) | (c & 0x7F);
    } while (c & 0x80);
    return v;
}

static void track_init(Track *t, const uint8_t *data, int resolution, uint32_t tempo)
{
    memset(t, 0, sizeof(*t));
    t->data = data;
    t->resolution = resolution ? resolution : 480;
    t->tempo0 = tempo ? tempo : 500000;
    t->vol_l = t->vol_r = 127;
}

static void track_rewind(Track *t)
{
    int c;

    t->pos = t->data;
    t->tempo = t->tempo0;
    t->running = 0;
    t->nrpn = -1;
    for (c = 0; c < 16; c++)
    {
        t->program[c] = c;
        t->volume[c] = 127;
        t->pan[c] = 64;
        t->bend[c] = 0;
    }
    t->wait = vlq(&t->pos);
}

static void track_voices_off(int owner, int channel)
{
    int i;

    for (i = 0; i < SPU_VOICES; i++)
    {
        if (voice_use[i].owner == owner && (channel < 0 || voice_use[i].channel == channel))
        {
            spu_voice_key_off(i);
            voice_use[i].owner = OWNER_NONE;
        }
    }
}

static void track_apply_volume(int owner, const Track *t)
{
    int i;

    for (i = 0; i < SPU_VOICES; i++)
    {
        if (voice_use[i].owner == owner && !spu_voice_releasing(i))
        {
            spu_voice_set_volume(i, seq_volume(voice_use[i].base_l, t->vol_l),
                                 seq_volume(voice_use[i].base_r, t->vol_r));
        }
    }
}

static int bend_cents(const Track *t, int vab, int channel, int tone_prog, int tone_index)
{
    const VagAtr *tone = &vabs[vab].tones[tone_prog][tone_index];
    int b = t->bend[channel];

    return b * 100 * (b >= 0 ? tone->pbmax : tone->pbmin) / 8192;
}

/* Runs one event; returns 0 at the end of the track. */
static int track_event(short n, short s, Track *t, int owner, int vab)
{
    uint8_t status = *t->pos;
    int c, a, b, i;

    if (status & 0x80)
    {
        t->pos++;
        /* the meta status (tempo changes) runs on too */
        if (status < 0xF0 || status == 0xFF)
        {
            t->running = status;
        }
    }
    else
    {
        status = (uint8_t)t->running;
    }
    c = status & 0x0F;
    switch (status & 0xF0)
    {
        case 0x80:
        case 0x90:
            a = *t->pos++;
            b = *t->pos++;
            if ((status & 0xF0) == 0x90 && b != 0)
            {
                if (!(t->muted & (1L << c)) && !t->draining)
                {
                    key_on(owner, c, vab, t->program[c], a, 0, b * t->volume[c] / 127, t->pan[c], 0, t->vol_l,
                           t->vol_r);
                    /* the bend in effect applies to the new note too */
                    if (t->bend[c] != 0)
                    {
                        for (i = 0; i < SPU_VOICES; i++)
                        {
                            VoiceUse *u = &voice_use[i];
                            if (u->owner == owner && u->channel == c && u->note == a)
                            {
                                spu_voice_set_pitch(
                                    i, tone_pitch(&vabs[vab].tones[u->prog][u->tone], a, 0,
                                                  bend_cents(t, vab, c, u->prog, u->tone)));
                            }
                        }
                    }
                }
            }
            else
            {
                for (i = 0; i < SPU_VOICES; i++)
                {
                    if (voice_use[i].owner == owner && voice_use[i].channel == c && voice_use[i].note == a)
                    {
                        spu_voice_key_off(i);
                        voice_use[i].owner = OWNER_NONE;
                    }
                }
            }
            break;
        case 0xA0:
            t->pos += 2;
            break;
        case 0xB0:
            a = *t->pos++;
            b = *t->pos++;
            switch (a)
            {
                case 7:
                    t->volume[c] = b;
                    break;
                case 10:
                    t->pan[c] = b;
                    break;
                case 99: /* NRPN MSB */
                    t->nrpn = b;
                    break;
                case 98: /* NRPN LSB: with 40, the marker */
                    if (t->nrpn == 40 && t->mark != NULL)
                    {
                        t->nrpn = -1;
                        t->mark(n, s, (short)b);
                    }
                    break;
            }
            break;
        case 0xC0:
            t->program[c] = *t->pos++;
            break;
        case 0xD0:
            t->pos++;
            break;
        case 0xE0:
            a = *t->pos++;
            b = *t->pos++;
            t->bend[c] = ((b << 7) | a) - 0x2000;
            for (i = 0; i < SPU_VOICES; i++)
            {
                VoiceUse *u = &voice_use[i];
                if (u->owner == owner && u->channel == c)
                {
                    spu_voice_set_pitch(i, tone_pitch(&vabs[vab].tones[u->prog][u->tone], u->note, u->fine,
                                                      bend_cents(t, vab, c, u->prog, u->tone)));
                }
            }
            break;
        case 0xF0:
            if (status == 0xFF)
            {
                /* libsnd's meta events have no length byte: FF 2F ends the
                   track, FF 51 is followed by the tempo's three bytes */
                int type = *t->pos++;
                if (type == 0x2F)
                {
                    return 0;
                }
                if (type == 0x51)
                {
                    t->tempo = (t->pos[0] << 16) | (t->pos[1] << 8) | t->pos[2];
                    t->pos += 3;
                }
                else
                {
                    t->pos += 1 + *t->pos; /* not seen in the game's music */
                }
            }
            else
            {
                /* sysex: skip to its end */
                while (*t->pos++ != 0xF7)
                {
                }
            }
            break;
    }
    return 1;
}

static void track_advance(short n, short s, double seconds)
{
    Access *acc = &access_table[n];
    Track *t = &acc->tracks[s];
    int owner = n * MAX_TRACKS + s;
    int guard = 0;
    unsigned starts = t->starts;

    if (t->cresc_left > 0)
    {
        double step = seconds < t->cresc_left ? seconds : t->cresc_left;
        t->cresc_vol += t->cresc_step * step;
        t->cresc_left -= step;
        t->vol_l = t->vol_r = (int)(t->cresc_vol < 0 ? 0 : t->cresc_vol > 127 ? 127 : t->cresc_vol);
        track_apply_volume(owner, t);
    }
    if (!t->playing || t->paused || t->ended)
    {
        return;
    }
    t->wait -= seconds * t->resolution * 1000000.0 / t->tempo;
    while (t->wait <= 0 && t->playing && !t->paused && !t->ended && guard++ < 10000)
    {
        if (!track_event(n, s, t, owner, acc->vab))
        {
            /* end of the track */
            if (t->loops == 0 || --t->loops > 0)
            {
                double carry = t->wait;
                track_rewind(t);
                t->wait += carry;
            }
            else
            {
                t->ended = 1;
                t->playing = 0;
            }
            continue;
        }
        if (!t->playing && !t->paused && t->starts == starts)
        {
            /* The mark callback stopped it. libsnd reads on to the end of the
               tick, so the markers there still reach the game: the music's
               "if calm, also start the ambience; start the main loop" puts
               the stop first. */
            int left = 1000;

            t->draining = 1;
            while (left-- > 0 && t->starts == starts)
            {
                const uint8_t *q = t->pos;

                if (vlq(&q) != 0)
                {
                    break;
                }
                t->pos = q;
                if (!track_event(n, s, t, owner, acc->vab))
                {
                    break;
                }
            }
            t->draining = 0;
            break;
        }
        if (!t->playing || t->paused || t->ended || t->starts != starts)
        {
            break; /* the mark callback paused or restarted it */
        }
        t->wait += vlq(&t->pos);
    }
}

/* Hardware thread, each vertical blank. */
void psx_snd_vblank(void)
{
    short n, s;

    for (n = 0; n < MAX_ACCESS; n++)
    {
        if (access_table[n].used)
        {
            for (s = 0; s < access_table[n].ntracks; s++)
            {
                track_advance(n, s, 1001.0 / 60000.0);
            }
        }
    }
}

static short open_access(int vab)
{
    short i;

    for (i = 0; i < MAX_ACCESS; i++)
    {
        if (!access_table[i].used)
        {
            memset(&access_table[i], 0, sizeof(access_table[i]));
            access_table[i].used = 1;
            access_table[i].vab = vab;
            return i;
        }
    }
    return -1;
}

static uint32_t be(const uint8_t *p, int n)
{
    uint32_t v = 0;

    while (n-- > 0)
    {
        v = (v << 8) | *p++;
    }
    return v;
}

/* SEQ: "pQES", version (4), resolution (2), tempo (3), rhythm (2), events */
short SsSeqOpen(unsigned long *addr, short vab_id)
{
    const uint8_t *p = (const uint8_t *)addr;
    short n = open_access(vab_id);

    if (n < 0)
    {
        return -1;
    }
    access_table[n].ntracks = 1;
    track_init(&access_table[n].tracks[0], p + 15, be(p + 8, 2), be(p + 10, 3));
    return n;
}

/* SEP: "pQES", version (2), then per sequence: id (2), resolution (2),
 * tempo (3), rhythm (2), size (4), events */
short SsSepOpen(unsigned long *addr, short vab_id, short seq_num)
{
    const uint8_t *p = (const uint8_t *)addr + 6;
    short n = open_access(vab_id);
    int s;

    if (n < 0)
    {
        return -1;
    }
    if (seq_num > MAX_TRACKS)
    {
        seq_num = MAX_TRACKS;
    }
    access_table[n].ntracks = seq_num;
    psx_log("snd: SEP %d opened, %d sequences, vab %d\n", n, seq_num, vab_id);
    for (s = 0; s < seq_num; s++)
    {
        uint32_t size = be(p + 9, 4);
        track_init(&access_table[n].tracks[s], p + 13, be(p + 2, 2), be(p + 4, 3));
        p += 13 + size;
    }
    return n;
}

void SsSepClose(short n)
{
    int s;

    if (n < 0 || n >= MAX_ACCESS || !access_table[n].used)
    {
        return;
    }
    for (s = 0; s < access_table[n].ntracks; s++)
    {
        track_voices_off(n * MAX_TRACKS + s, -1);
    }
    access_table[n].used = 0;
}

void SsSeqClose(short n)
{
    SsSepClose(n);
}

void SsSepPlay(short n, short s, char play_mode, short l_count)
{
    Track *t = track(n, s);

    if (t == NULL)
    {
        return;
    }
    psx_log("snd: play %d/%d loops %d at vblank %u, volume %d/%d\n", n, s, l_count, (unsigned)psx_vblank_count, t->vol_l, t->vol_r);
    track_voices_off(n * MAX_TRACKS + s, -1);
    track_rewind(t);
    t->starts++;
    t->loops = l_count;
    t->ended = 0;
    t->playing = 1;
    t->paused = play_mode == SSPLAY_PAUSE;
}

void SsSepPause(short n, short s)
{
    Track *t = track(n, s);

    if (t != NULL && t->playing)
    {
        t->paused = 1;
        track_voices_off(n * MAX_TRACKS + s, -1);
    }
}

void SsSepReplay(short n, short s)
{
    Track *t = track(n, s);

    if (t != NULL)
    {
        t->paused = 0;
    }
}

void SsSepStop(short n, short s)
{
    Track *t = track(n, s);

    if (t != NULL)
    {
        t->playing = 0;
        t->paused = 0;
        track_voices_off(n * MAX_TRACKS + s, -1);
    }
}

void SsSepSetVol(short n, short s, short voll, short volr)
{
    Track *t = track(n, s);

    if (t != NULL)
    {
        t->vol_l = voll & 0x7F;
        t->vol_r = volr & 0x7F;
        t->cresc_left = 0;
        track_apply_volume(n * MAX_TRACKS + s, t);
    }
}

/* Changes the volume by `vol` over `v_time` sequencer ticks. */
void SsSepSetCrescendo(short n, short s, short vol, long v_time)
{
    Track *t = track(n, s);

    if (t == NULL)
    {
        return;
    }
    t->cresc_vol = (t->vol_l + t->vol_r) / 2.0;
    if (v_time <= 0)
    {
        t->cresc_vol += vol;
        t->cresc_left = 1e-9;
        t->cresc_step = 0;
        return;
    }
    t->cresc_left = (double)v_time / tick_rate;
    t->cresc_step = vol / t->cresc_left;
}

short SsIsEos(short n, short s)
{
    Track *t = track(n, s);

    return t != NULL && t->playing && !t->ended;
}

void SsSetMarkCallback(short n, short s, SsMarkCallbackProc proc)
{
    Track *t = track(n, s);

    if (t != NULL)
    {
        t->mark = proc;
    }
}

void SsChannelMute(short n, short s, long channels)
{
    Track *t = track(n, s);
    int c;

    if (t == NULL)
    {
        return;
    }
    t->muted = channels;
    for (c = 0; c < 16; c++)
    {
        if (channels & (1L << c))
        {
            track_voices_off(n * MAX_TRACKS + s, c);
        }
    }
}

void SsSeqPlay(short n, char play_mode, short l_count)
{
    SsSepPlay(n, 0, play_mode, l_count);
}

void SsSeqPause(short n)
{
    SsSepPause(n, 0);
}

void SsSeqReplay(short n)
{
    SsSepReplay(n, 0);
}

void SsSeqStop(short n)
{
    SsSepStop(n, 0);
}

void SsSeqSetVol(short n, short voll, short volr)
{
    SsSepSetVol(n, 0, voll, volr);
}

void SsSeqSetCrescendo(short n, short vol, long v_time)
{
    SsSepSetCrescendo(n, 0, vol, v_time);
}

/* The game switches executables: on the PS1 each one carries its own libsnd,
 * so the next starts with no sequences or banks open. Here the library stays,
 * and the sequences left open point into the overlay being unloaded. */
void psx_snd_reset(void)
{
    int i;

    SsUtAllKeyOff(0);
    memset(access_table, 0, sizeof(access_table));
    memset(vabs, 0, sizeof(vabs));
    for (i = 0; i < SPU_VOICES; i++)
    {
        voice_use[i].owner = OWNER_NONE;
    }
}
