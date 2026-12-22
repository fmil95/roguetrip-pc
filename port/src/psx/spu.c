/*
 * spu.c: the emulated SPU behind spu.h.
 *
 * 24 voices play 4-bit ADPCM from a 512 KB sound RAM at 44100 Hz, with the
 * hardware's block flags (loop start/end/repeat), 12-bit pitch counters,
 * the ADSR envelope generator and per-voice volumes. CD audio (decoded XA
 * from cd.c) arrives through spu_cd_input and is mixed like the console's
 * CD input. The reverb unit runs the hardware's algorithm at 22050 Hz on
 * the voices with reverb on. Samples are interpolated with the SPU's
 * 4-point gaussian filter, its table rebuilt from its shape (see
 * gauss_init). Not emulated: noise, pitch modulation.
 *
 * The game and hardware threads change voices while the audio thread
 * renders, so everything here is under one lock.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <math.h>
#include <string.h>

#include "psx_internal.h"
#include "spu.h"

/* ---- state ----------------------------------------------------------- */

enum
{
    ENV_OFF,
    ENV_ATTACK,
    ENV_DECAY,
    ENV_SUSTAIN,
    ENV_RELEASE
};

typedef struct
{
    /* registers */
    uint32_t start;
    uint32_t repeat;
    uint16_t pitch;
    int16_t vol_l, vol_r;
    uint16_t adsr1, adsr2;
    int reverb;

    /* playback */
    uint32_t addr;       /* current block */
    uint32_t counter;    /* 12.12 position inside the decoded block */
    int16_t block[28];
    int16_t prev[2];     /* last two decoded samples, for the filter */
    int16_t hist[3];     /* last three samples of the previous block, for interpolation */
    int block_flags;

    /* envelope */
    int phase;
    int32_t level;
    int32_t env_counter;
} Voice;

static CRITICAL_SECTION lock;
static int lock_ready;
static uint8_t ram[SPU_RAM_SIZE];
static Voice voices[SPU_VOICES];
static int16_t master_l = 0x3FFF, master_r = 0x3FFF;

/* reverb: registers, work area (apart from sound RAM, which here holds only
 * samples; on the console it sits at the end of it), state */
enum
{
    dAPF1, dAPF2, vIIR, vCOMB1, vCOMB2, vCOMB3, vCOMB4, vWALL, vAPF1, vAPF2,
    mLSAME, mRSAME, mLCOMB1, mRCOMB1, mLCOMB2, mRCOMB2, dLSAME, dRSAME,
    mLDIFF, mRDIFF, mLCOMB3, mRCOMB3, mLCOMB4, mRCOMB4, dLDIFF, dRDIFF,
    mLAPF1, mRAPF1, mLAPF2, mRAPF2, vLIN, vRIN
};
static uint16_t rev[32];
static int16_t rev_ram[SPU_RAM_SIZE / 2];
static uint32_t rev_base = SPU_RAM_SIZE, rev_addr = SPU_RAM_SIZE; /* bytes */
static int rev_on;
static int16_t rev_depth_l, rev_depth_r;
static int32_t rev_in_l, rev_in_r;     /* input summed over the two samples of a step */
static int16_t rev_out_l, rev_out_r;   /* last output, and the one before */
static int16_t rev_prev_l, rev_prev_r;
static int rev_odd;

/* CD audio input: a ring of stereo frames at the source rate */
#define CD_RING 32768
static int16_t cd_ring[CD_RING][2];
static uint32_t cd_read, cd_write; /* positions in frames */
static uint32_t cd_frac;           /* 16.16 resampling phase */
static uint32_t cd_rate = 37800;
static int16_t cd_vol_l, cd_vol_r = 0;
static int cd_mute;

static void gauss_init(void);

static void lock_init(void)
{
    if (!lock_ready)
    {
        gauss_init();
        InitializeCriticalSection(&lock);
        lock_ready = 1;
    }
}

#define LOCK() EnterCriticalSection(&lock)
#define UNLOCK() LeaveCriticalSection(&lock)

/* ---- allocator --------------------------------------------------------- */

/* blocks after the first 0x1010 bytes (the hardware's capture buffers and
 * a silent loop), sorted by address */
#define ALLOC_MAX 128
static struct
{
    uint32_t addr, size;
} blocks[ALLOC_MAX];
static int nblocks;

void spu_init(void)
{
    lock_init();
    LOCK();
    memset(ram, 0, sizeof(ram));
    memset(voices, 0, sizeof(voices));
    nblocks = 0;
    UNLOCK();
}

void spu_upload(uint32_t addr, const void *data, uint32_t size)
{
    lock_init();
    if (addr >= SPU_RAM_SIZE)
    {
        return;
    }
    if (size > SPU_RAM_SIZE - addr)
    {
        size = SPU_RAM_SIZE - addr;
    }
    LOCK();
    memcpy(ram + addr, data, size);
    UNLOCK();
}

uint32_t spu_alloc(uint32_t size)
{
    uint32_t addr = 0x1010;
    int i;

    size = (size + 15) & ~15u;
    for (i = 0; i <= nblocks; i++)
    {
        uint32_t end = i < nblocks ? blocks[i].addr : SPU_RAM_SIZE;
        if (end - addr >= size)
        {
            if (nblocks == ALLOC_MAX)
            {
                return 0;
            }
            memmove(&blocks[i + 1], &blocks[i], (nblocks - i) * sizeof(blocks[0]));
            blocks[i].addr = addr;
            blocks[i].size = size;
            nblocks++;
            return addr;
        }
        if (i < nblocks)
        {
            addr = blocks[i].addr + blocks[i].size;
        }
    }
    return 0;
}

void spu_free(uint32_t addr)
{
    int i;

    for (i = 0; i < nblocks; i++)
    {
        if (blocks[i].addr == addr)
        {
            memmove(&blocks[i], &blocks[i + 1], (nblocks - i - 1) * sizeof(blocks[0]));
            nblocks--;
            return;
        }
    }
}

/* ---- ADPCM --------------------------------------------------------------- */

static const int filter_k0[5] = {0, 60, 115, 98, 122};
static const int filter_k1[5] = {0, 0, -52, -55, -60};

static void decode_block(Voice *v)
{
    const uint8_t *b = &ram[v->addr & (SPU_RAM_SIZE - 1) & ~15u];
    int shift = b[0] & 0x0F, filter = (b[0] >> 4) & 0x07;
    int k0, k1, i;

    if (shift > 12)
    {
        shift = 9;
    }
    if (filter > 4)
    {
        filter = 4;
    }
    k0 = filter_k0[filter];
    k1 = filter_k1[filter];
    v->block_flags = b[1];
    if (v->block_flags & 4)
    {
        v->repeat = v->addr; /* loop start */
    }
    for (i = 0; i < 28; i++)
    {
        int nib = (b[2 + i / 2] >> ((i & 1) * 4)) & 0x0F;
        int32_t s = (int16_t)(nib << 12) >> shift;
        s += (v->prev[0] * k0 + v->prev[1] * k1 + 32) >> 6;
        if (s > 32767) s = 32767;
        if (s < -32768) s = -32768;
        v->prev[1] = v->prev[0];
        v->prev[0] = (int16_t)s;
        v->block[i] = (int16_t)s;
    }
}

/* Moves to the next block once the current one is played. */
static void next_block(Voice *v)
{
    if (v->block_flags & 1)
    {
        /* loop end: jump to the repeat address; without the repeat flag the
         * voice is silenced */
        v->addr = v->repeat;
        if (!(v->block_flags & 2))
        {
            v->phase = ENV_OFF;
            v->level = 0;
        }
    }
    else
    {
        v->addr = (v->addr + 16) & (SPU_RAM_SIZE - 1);
    }
    decode_block(v);
}

static int16_t clamp16(int32_t s)
{
    return (int16_t)(s > 32767 ? 32767 : s < -32768 ? -32768 : s);
}

/* ---- envelope -------------------------------------------------------------- */

/* One envelope step of the hardware: rate = shift and step, exponential and
 * decreasing modes as in the SPU. The decay and release registers hold the
 * shift itself (their step is fixed at -8), not shift * 4. */
static void env_step(Voice *v, int shift, int step, int exponential, int decrease)
{
    int32_t cycles = 1 << (shift > 11 ? shift - 11 : 0);
    int32_t delta = step << (shift < 11 ? 11 - shift : 0);

    if (exponential && !decrease && v->level > 0x6000)
    {
        cycles *= 4;
    }
    if (exponential && decrease)
    {
        delta = delta * v->level >> 15;
    }
    if (--v->env_counter > 0)
    {
        return;
    }
    v->env_counter = cycles;
    v->level += delta;
    if (v->level > 0x7FFF) v->level = 0x7FFF;
    if (v->level < 0) v->level = 0;
}

static void env_tick(Voice *v)
{
    uint16_t a1 = v->adsr1, a2 = v->adsr2;

    switch (v->phase)
    {
        case ENV_ATTACK:
            env_step(v, (a1 >> 10) & 0x1F, 7 - ((a1 >> 8) & 3), (a1 >> 15) & 1, 0);
            if (v->level >= 0x7FFF)
            {
                v->phase = ENV_DECAY;
                v->env_counter = 0;
            }
            break;
        case ENV_DECAY:
        {
            int32_t sustain = ((a1 & 0x0F) + 1) * 0x800;
            env_step(v, (a1 >> 4) & 0x0F, -8, 1, 1);
            if (v->level <= sustain)
            {
                v->phase = ENV_SUSTAIN;
                v->env_counter = 0;
            }
            break;
        }
        case ENV_SUSTAIN:
        {
            int decrease = (a2 >> 14) & 1;
            int step = (a2 >> 6) & 3;
            env_step(v, (a2 >> 8) & 0x1F, decrease ? -8 + step : 7 - step, (a2 >> 15) & 1, decrease);
            break;
        }
        case ENV_RELEASE:
            env_step(v, a2 & 0x1F, -8, (a2 >> 5) & 1, 1);
            if (v->level == 0)
            {
                v->phase = ENV_OFF;
            }
            break;
    }
}

/* ---- reverb ------------------------------------------------------------------- */

/* libspu's reverb modes (SPU_REV_MODE_OFF, ROOM, STUDIO_A/B/C, HALL, SPACE,
 * ECHO, DELAY, PIPE) as the game's libspu has them: the 32 reverb registers
 * (dAPF1, dAPF2, vIIR, vCOMB1..4, vWALL, vAPF1, vAPF2, mLSAME, mRSAME,
 * mLCOMB1, mRCOMB1, mLCOMB2, mRCOMB2, dLSAME, dRSAME, mLDIFF, mRDIFF,
 * mLCOMB3, mRCOMB3, mLCOMB4, mRCOMB4, dLDIFF, dRDIFF, mLAPF1, mRAPF1,
 * mLAPF2, mRAPF2, vLIN, vRIN) and the work area's start (mBASE, in 8-byte
 * units). */
static const uint16_t reverb_modes[10][32] = {
    {0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
     0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000},
    {0x007D, 0x005B, 0x6D80, 0x54B8, 0xBED0, 0x0000, 0x0000, 0xBA80, 0x5800, 0x5300, 0x04D6, 0x0333, 0x03F0, 0x0227, 0x0374, 0x01EF,
     0x0334, 0x01B5, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x01B4, 0x0136, 0x00B8, 0x005C, 0x8000, 0x8000},
    {0x0033, 0x0025, 0x70F0, 0x4FA8, 0xBCE0, 0x4410, 0xC0F0, 0x9C00, 0x5280, 0x4EC0, 0x03E4, 0x031B, 0x03A4, 0x02AF, 0x0372, 0x0266,
     0x031C, 0x025D, 0x025C, 0x018E, 0x022F, 0x0135, 0x01D2, 0x00B7, 0x018F, 0x00B5, 0x00B4, 0x0080, 0x004C, 0x0026, 0x8000, 0x8000},
    {0x00B1, 0x007F, 0x70F0, 0x4FA8, 0xBCE0, 0x4510, 0xBEF0, 0xB4C0, 0x5280, 0x4EC0, 0x0904, 0x076B, 0x0824, 0x065F, 0x07A2, 0x0616,
     0x076C, 0x05ED, 0x05EC, 0x042E, 0x050F, 0x0305, 0x0462, 0x02B7, 0x042F, 0x0265, 0x0264, 0x01B2, 0x0100, 0x0080, 0x8000, 0x8000},
    {0x00E3, 0x00A9, 0x6F60, 0x4FA8, 0xBCE0, 0x4510, 0xBEF0, 0xA680, 0x5680, 0x52C0, 0x0DFB, 0x0B58, 0x0D09, 0x0A3C, 0x0BD9, 0x0973,
     0x0B59, 0x08DA, 0x08D9, 0x05E9, 0x07EC, 0x04B0, 0x06EF, 0x03D2, 0x05EA, 0x031D, 0x031C, 0x0238, 0x0154, 0x00AA, 0x8000, 0x8000},
    {0x01A5, 0x0139, 0x6000, 0x5000, 0x4C00, 0xB800, 0xBC00, 0xC000, 0x6000, 0x5C00, 0x15BA, 0x11BB, 0x14C2, 0x10BD, 0x11BC, 0x0DC1,
     0x11C0, 0x0DC3, 0x0DC0, 0x09C1, 0x0BC4, 0x07C1, 0x0A00, 0x06CD, 0x09C2, 0x05C1, 0x05C0, 0x041A, 0x0274, 0x013A, 0x8000, 0x8000},
    {0x033D, 0x0231, 0x7E00, 0x5000, 0xB400, 0xB000, 0x4C00, 0xB000, 0x6000, 0x5400, 0x1ED6, 0x1A31, 0x1D14, 0x183B, 0x1BC2, 0x16B2,
     0x1A32, 0x15EF, 0x15EE, 0x1055, 0x1334, 0x0F2D, 0x11F6, 0x0C5D, 0x1056, 0x0AE1, 0x0AE0, 0x07A2, 0x0464, 0x0232, 0x8000, 0x8000},
    {0x0001, 0x0001, 0x7FFF, 0x7FFF, 0x0000, 0x0000, 0x0000, 0x8100, 0x0000, 0x0000, 0x1FFF, 0x0FFF, 0x1005, 0x0005, 0x0000, 0x0000,
     0x1005, 0x0005, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x1004, 0x1002, 0x0004, 0x0002, 0x8000, 0x8000},
    {0x0001, 0x0001, 0x7FFF, 0x7FFF, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x1FFF, 0x0FFF, 0x1005, 0x0005, 0x0000, 0x0000,
     0x1005, 0x0005, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x1004, 0x1002, 0x0004, 0x0002, 0x8000, 0x8000},
    {0x0017, 0x0013, 0x70F0, 0x4FA8, 0xBCE0, 0x4510, 0xBEF0, 0x8500, 0x5F80, 0x54C0, 0x0371, 0x02AF, 0x02E5, 0x01DF, 0x02B0, 0x01D7,
     0x0358, 0x026A, 0x01D6, 0x011E, 0x012D, 0x00B1, 0x011F, 0x0059, 0x01A0, 0x00E3, 0x0058, 0x0040, 0x0028, 0x0014, 0x8000, 0x8000},
};
static const uint16_t reverb_bases[10] = {0xFFFE, 0xFB28, 0xFC18, 0xF6F8, 0xF204, 0xEA44, 0xE128, 0xCFF8, 0xCFF8, 0xF880};

/* The work area word `offset` bytes after the current address, wrapping
 * inside the work area. */
static int16_t *rev_at(uint32_t offset)
{
    uint32_t a = rev_addr + offset;

    if (a >= SPU_RAM_SIZE)
    {
        a = a - SPU_RAM_SIZE + rev_base;
    }
    return &rev_ram[(a & (SPU_RAM_SIZE - 1)) >> 1];
}

#define R(r) (rev[r] * 8u)
#define V(r) ((int32_t)(int16_t)rev[r])
#define MUL(a, b) (((int32_t)(a) * (b)) >> 15)

/* One reverb step (22050 Hz) on the summed input; psx-spx's algorithm. */
static void reverb_step(int32_t in_l, int32_t in_r)
{
    int32_t lin = MUL(clamp16(in_l), V(vLIN)), rin = MUL(clamp16(in_r), V(vRIN));
    int32_t l, r, t, d;

    if (rev_base >= SPU_RAM_SIZE)
    {
        return;
    }
    /* same side and cross reflections */
    *rev_at(R(mLSAME)) = clamp16(MUL(lin + MUL(*rev_at(R(dLSAME)), V(vWALL)) - *rev_at(R(mLSAME) - 2), V(vIIR)) +
                                 *rev_at(R(mLSAME) - 2));
    *rev_at(R(mRSAME)) = clamp16(MUL(rin + MUL(*rev_at(R(dRSAME)), V(vWALL)) - *rev_at(R(mRSAME) - 2), V(vIIR)) +
                                 *rev_at(R(mRSAME) - 2));
    *rev_at(R(mLDIFF)) = clamp16(MUL(lin + MUL(*rev_at(R(dRDIFF)), V(vWALL)) - *rev_at(R(mLDIFF) - 2), V(vIIR)) +
                                 *rev_at(R(mLDIFF) - 2));
    *rev_at(R(mRDIFF)) = clamp16(MUL(rin + MUL(*rev_at(R(dLDIFF)), V(vWALL)) - *rev_at(R(mRDIFF) - 2), V(vIIR)) +
                                 *rev_at(R(mRDIFF) - 2));
    /* early echo */
    l = MUL(*rev_at(R(mLCOMB1)), V(vCOMB1)) + MUL(*rev_at(R(mLCOMB2)), V(vCOMB2)) +
        MUL(*rev_at(R(mLCOMB3)), V(vCOMB3)) + MUL(*rev_at(R(mLCOMB4)), V(vCOMB4));
    r = MUL(*rev_at(R(mRCOMB1)), V(vCOMB1)) + MUL(*rev_at(R(mRCOMB2)), V(vCOMB2)) +
        MUL(*rev_at(R(mRCOMB3)), V(vCOMB3)) + MUL(*rev_at(R(mRCOMB4)), V(vCOMB4));
    /* the two all-pass filters */
    d = *rev_at(R(mLAPF1) - R(dAPF1));
    t = clamp16(l - MUL(d, V(vAPF1)));
    *rev_at(R(mLAPF1)) = (int16_t)t;
    l = MUL(t, V(vAPF1)) + d;
    d = *rev_at(R(mRAPF1) - R(dAPF1));
    t = clamp16(r - MUL(d, V(vAPF1)));
    *rev_at(R(mRAPF1)) = (int16_t)t;
    r = MUL(t, V(vAPF1)) + d;
    d = *rev_at(R(mLAPF2) - R(dAPF2));
    t = clamp16(l - MUL(d, V(vAPF2)));
    *rev_at(R(mLAPF2)) = (int16_t)t;
    l = MUL(t, V(vAPF2)) + d;
    d = *rev_at(R(mRAPF2) - R(dAPF2));
    t = clamp16(r - MUL(d, V(vAPF2)));
    *rev_at(R(mRAPF2)) = (int16_t)t;
    r = MUL(t, V(vAPF2)) + d;

    rev_prev_l = rev_out_l;
    rev_prev_r = rev_out_r;
    rev_out_l = clamp16(l);
    rev_out_r = clamp16(r);
    rev_addr += 2;
    if (rev_addr >= SPU_RAM_SIZE)
    {
        rev_addr = rev_base;
    }
}

/* ---- rendering ----------------------------------------------------------------- */

/* The SPU's gaussian interpolation table. Its 512 entries are hardware
 * data; this rebuilds them from the curve they sample: a gaussian with a
 * standard deviation of 0.5658 samples, each set of four weights summing to
 * 0x7F80 as the hardware's do (7F7Fh..7F81h); the width makes the centre
 * weight the hardware's, 0x59B3. The other weights are close, not exact:
 * the filter sounds as the hardware's, give or take a little. */
static int16_t gauss[512];

static void gauss_init(void)
{
    int i, k;

    for (i = 0; i < 256; i++)
    {
        double x = i / 256.0, w[4], sum = 0;
        int v[4], total = 0;

        /* distances of the oldest, older, old and new samples */
        static const double base[4] = {-1, 0, 1, 2};
        for (k = 0; k < 4; k++)
        {
            double d = base[k] - x;
            w[k] = exp(-d * d / (2 * 0.5658 * 0.5658));
            sum += w[k];
        }
        for (k = 0; k < 4; k++)
        {
            v[k] = (int)(w[k] / sum * 0x7F80 + 0.5);
            total += v[k];
        }
        v[1] += 0x7F80 - total;
        gauss[0x0FF - i] = (int16_t)v[0];
        gauss[0x1FF - i] = (int16_t)v[1];
        gauss[0x100 + i] = (int16_t)v[2];
        gauss[0x000 + i] = (int16_t)v[3];
    }
}

/* Sample `k` of the voice's block, negative ones from the previous block. */
static int32_t sample_at(const Voice *v, int k)
{
    return k >= 0 ? v->block[k] : v->hist[3 + k];
}

/* Renders `frames` stereo frames at 44100 Hz (audio thread). */
void spu_render(int16_t *out, int frames)
{
    int f, i;

    lock_init();
    LOCK();
    for (f = 0; f < frames; f++)
    {
        int32_t l = 0, r = 0, rl = 0, rr = 0;

        for (i = 0; i < SPU_VOICES; i++)
        {
            Voice *v = &voices[i];
            int idx, g;
            int32_t s;

            if (v->phase == ENV_OFF)
            {
                continue;
            }
            /* the four newest samples, interpolated between the middle two
             * by bits 4..11 of the pitch counter, as the SPU does */
            idx = v->counter >> 12;
            g = (v->counter >> 4) & 0xFF;
            s = (gauss[0x0FF - g] * sample_at(v, idx - 3)) >> 15;
            s += (gauss[0x1FF - g] * sample_at(v, idx - 2)) >> 15;
            s += (gauss[0x100 + g] * sample_at(v, idx - 1)) >> 15;
            s += (gauss[0x000 + g] * sample_at(v, idx)) >> 15;
            env_tick(v);
            s = s * v->level >> 15;
            {
                int32_t vl = s * v->vol_l >> 14, vr = s * v->vol_r >> 14;

                l += vl;
                r += vr;
                if (v->reverb)
                {
                    rl += vl;
                    rr += vr;
                }
            }

            v->counter += v->pitch > 0x3FFF ? 0x3FFF : v->pitch;
            while ((v->counter >> 12) >= 28)
            {
                v->counter -= 28 << 12;
                v->hist[0] = v->block[25];
                v->hist[1] = v->block[26];
                v->hist[2] = v->block[27];
                next_block(v);
            }
        }

        /* reverb: a step every other sample, on the two samples' input; its
         * output between steps is interpolated */
        if (rev_on)
        {
            rev_in_l += rl;
            rev_in_r += rr;
            if (rev_odd)
            {
                reverb_step(rev_in_l >> 1, rev_in_r >> 1);
                rev_in_l = rev_in_r = 0;
                l += MUL(rev_out_l, rev_depth_l);
                r += MUL(rev_out_r, rev_depth_r);
            }
            else
            {
                l += MUL((rev_prev_l + rev_out_l) >> 1, rev_depth_l);
                r += MUL((rev_prev_r + rev_out_r) >> 1, rev_depth_r);
            }
            rev_odd ^= 1;
        }

        /* CD input */
        if (cd_read != cd_write)
        {
            uint32_t p = cd_read % CD_RING, q = (cd_read + 1) % CD_RING;
            int32_t fr = cd_frac >> 4; /* 12-bit */
            int32_t cl = cd_ring[p][0], cr = cd_ring[p][1];
            if (cd_read + 1 != cd_write)
            {
                cl += ((cd_ring[q][0] - cl) * fr) >> 12;
                cr += ((cd_ring[q][1] - cr) * fr) >> 12;
            }
            if (!cd_mute)
            {
                l += cl * cd_vol_l >> 15;
                r += cr * cd_vol_r >> 15;
            }
            cd_frac += (cd_rate << 16) / 44100;
            cd_read += cd_frac >> 16;
            cd_frac &= 0xFFFF;
            if ((int32_t)(cd_write - cd_read) < 0)
            {
                cd_read = cd_write;
            }
        }

        out[f * 2 + 0] = clamp16(l * master_l >> 14);
        out[f * 2 + 1] = clamp16(r * master_r >> 14);
    }
    UNLOCK();
}

/* ---- voice registers ---------------------------------------------------------- */

#define VOICE(v) if ((v) < 0 || (v) >= SPU_VOICES) return; lock_init(); LOCK();

void spu_voice_set_start(int v, uint32_t addr)
{
    VOICE(v)
    voices[v].start = addr & ~15u;
    UNLOCK();
}

void spu_voice_set_pitch(int v, uint16_t pitch)
{
    VOICE(v)
    voices[v].pitch = pitch;
    UNLOCK();
}

void spu_voice_set_volume(int v, int16_t l, int16_t r)
{
    VOICE(v)
    voices[v].vol_l = l;
    voices[v].vol_r = r;
    UNLOCK();
}

void spu_voice_set_adsr(int v, uint16_t a1, uint16_t a2)
{
    VOICE(v)
    voices[v].adsr1 = a1;
    voices[v].adsr2 = a2;
    UNLOCK();
}

void spu_voice_set_reverb(int v, int on)
{
    VOICE(v)
    voices[v].reverb = on;
    UNLOCK();
}

void spu_voice_key_on(int v)
{
    Voice *p;

    VOICE(v)
    p = &voices[v];
    p->addr = p->start;
    p->repeat = p->start;
    p->counter = 0;
    p->prev[0] = p->prev[1] = 0;
    memset(p->hist, 0, sizeof(p->hist));
    p->level = 0;
    p->env_counter = 0;
    p->phase = ENV_ATTACK;
    decode_block(p);
    UNLOCK();
}

void spu_voice_key_off(int v)
{
    VOICE(v)
    if (voices[v].phase != ENV_OFF)
    {
        voices[v].phase = ENV_RELEASE;
        voices[v].env_counter = 0;
    }
    UNLOCK();
}

int spu_voice_active(int v)
{
    return v >= 0 && v < SPU_VOICES && voices[v].phase != ENV_OFF;
}

int spu_voice_releasing(int v)
{
    return v >= 0 && v < SPU_VOICES && (voices[v].phase == ENV_RELEASE || voices[v].phase == ENV_OFF);
}

void spu_set_master_volume(int16_t l, int16_t r)
{
    master_l = l;
    master_r = r;
}

void spu_set_reverb_mode(int mode)
{
    lock_init();
    LOCK();
    if (mode < 0 || mode > 9)
    {
        mode = 0;
    }
    memcpy(rev, reverb_modes[mode], sizeof(rev));
    rev_base = reverb_bases[mode] * 8u;
    if (mode == 0 || rev_base >= SPU_RAM_SIZE)
    {
        rev_base = SPU_RAM_SIZE; /* off */
    }
    rev_addr = rev_base;
    memset(rev_ram, 0, sizeof(rev_ram));
    rev_in_l = rev_in_r = 0;
    rev_out_l = rev_out_r = rev_prev_l = rev_prev_r = 0;
    UNLOCK();
}

void spu_set_reverb_enable(int on)
{
    lock_init();
    LOCK();
    rev_on = on;
    UNLOCK();
}

void spu_set_reverb_depth(int16_t l, int16_t r)
{
    lock_init();
    LOCK();
    rev_depth_l = l;
    rev_depth_r = r;
    UNLOCK();
}

/* ---- CD input ----------------------------------------------------------------- */

void spu_cd_input(const int16_t *frames, int count, int rate)
{
    int i;

    lock_init();
    LOCK();
    cd_rate = (uint32_t)rate;
    /* drop the oldest audio if the ring overflows (the game paused the
     * audio thread, for example) */
    if (cd_write - cd_read + (uint32_t)count > CD_RING)
    {
        cd_read = cd_write + count - CD_RING;
    }
    for (i = 0; i < count; i++)
    {
        cd_ring[cd_write % CD_RING][0] = frames[i * 2];
        cd_ring[cd_write % CD_RING][1] = frames[i * 2 + 1];
        cd_write++;
    }
    UNLOCK();
}

void spu_cd_flush(void)
{
    lock_init();
    LOCK();
    cd_read = cd_write;
    UNLOCK();
}

void spu_set_cd_volume(int16_t l, int16_t r)
{
    cd_vol_l = l;
    cd_vol_r = r;
}

void spu_set_cd_mute(int mute)
{
    cd_mute = mute;
}

/* ---- libspu ------------------------------------------------------------------- */

#include "libspu.h"

void SpuInit(void)
{
    spu_init();
}

void SpuQuit(void)
{
}

long SpuClearReverbWorkArea(long mode)
{
    lock_init();
    LOCK();
    memset(rev_ram, 0, sizeof(rev_ram));
    UNLOCK();
    return 0;
}
