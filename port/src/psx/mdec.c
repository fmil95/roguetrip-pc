/*
 * mdec.c: libpress, the movie decoder, written natively.
 *
 * DecDCTvlc2 turns an STR frame's bitstream (version 2: 10-bit DC, MPEG-1
 * AC codes with a 6+10-bit escape) into the run-length codes the MDEC
 * reads. DecDCTin decodes those codes into macroblocks (dequantisation
 * with the standard table, 8x8 IDCT, YCbCr to RGB) in the MDEC's output
 * format, 15- or 24-bit. DecDCTout hands the output out in the pieces the
 * game asks for and signals each one as an interrupt, as the MDEC's DMA
 * did, so the game's callback uploads the frame column by column.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "libpress.h"
#include "psx_internal.h"

/* ---- VLC ------------------------------------------------------------- */

static const struct
{
    const char *code;
    int run, level;
} ac_codes[] = {
    {"11", 0, 1},
    {"011", 1, 1},
    {"0100", 0, 2},
    {"0101", 2, 1},
    {"00101", 0, 3},
    {"00111", 3, 1},
    {"00110", 4, 1},
    {"000110", 1, 2},
    {"000111", 5, 1},
    {"000101", 6, 1},
    {"000100", 7, 1},
    {"0000110", 0, 4},
    {"0000100", 2, 2},
    {"0000111", 8, 1},
    {"0000101", 9, 1},
    {"00100110", 0, 5},
    {"00100001", 0, 6},
    {"00100101", 1, 3},
    {"00100100", 3, 2},
    {"00100111", 10, 1},
    {"00100011", 11, 1},
    {"00100010", 12, 1},
    {"00100000", 13, 1},
    {"0000001010", 0, 7},
    {"0000001100", 1, 4},
    {"0000001011", 2, 3},
    {"0000001111", 4, 2},
    {"0000001001", 5, 2},
    {"0000001110", 14, 1},
    {"0000001101", 15, 1},
    {"0000001000", 16, 1},
    {"000000011101", 0, 8},
    {"000000011000", 0, 9},
    {"000000010011", 0, 10},
    {"000000010000", 0, 11},
    {"000000011011", 1, 5},
    {"000000010100", 2, 4},
    {"000000011100", 3, 3},
    {"000000010010", 4, 3},
    {"000000011110", 6, 2},
    {"000000010101", 7, 2},
    {"000000010001", 8, 2},
    {"000000011111", 17, 1},
    {"000000011010", 18, 1},
    {"000000011001", 19, 1},
    {"000000010111", 20, 1},
    {"000000010110", 21, 1},
    {"0000000011010", 0, 12},
    {"0000000011001", 0, 13},
    {"0000000011000", 0, 14},
    {"0000000010111", 0, 15},
    {"0000000010110", 1, 6},
    {"0000000010101", 1, 7},
    {"0000000010100", 2, 5},
    {"0000000010011", 3, 4},
    {"0000000010010", 5, 3},
    {"0000000010001", 9, 2},
    {"0000000010000", 10, 2},
    {"0000000011111", 22, 1},
    {"0000000011110", 23, 1},
    {"0000000011101", 24, 1},
    {"0000000011100", 25, 1},
    {"0000000011011", 26, 1},
    {"00000000011111", 0, 16},
    {"00000000011110", 0, 17},
    {"00000000011101", 0, 18},
    {"00000000011100", 0, 19},
    {"00000000011011", 0, 20},
    {"00000000011010", 0, 21},
    {"00000000011001", 0, 22},
    {"00000000011000", 0, 23},
    {"00000000010111", 0, 24},
    {"00000000010110", 0, 25},
    {"00000000010101", 0, 26},
    {"00000000010100", 0, 27},
    {"00000000010011", 0, 28},
    {"00000000010010", 0, 29},
    {"00000000010001", 0, 30},
    {"00000000010000", 0, 31},
    {"000000000011000", 0, 32},
    {"000000000010111", 0, 33},
    {"000000000010110", 0, 34},
    {"000000000010101", 0, 35},
    {"000000000010100", 0, 36},
    {"000000000010011", 0, 37},
    {"000000000010010", 0, 38},
    {"000000000010001", 0, 39},
    {"000000000010000", 0, 40},
    {"000000000011111", 1, 8},
    {"000000000011110", 1, 9},
    {"000000000011101", 1, 10},
    {"000000000011100", 1, 11},
    {"000000000011011", 1, 12},
    {"000000000011010", 1, 13},
    {"000000000011001", 1, 14},
    {"0000000000010011", 1, 15},
    {"0000000000010010", 1, 16},
    {"0000000000010001", 1, 17},
    {"0000000000010000", 1, 18},
    {"0000000000010100", 6, 3},
    {"0000000000011010", 11, 2},
    {"0000000000011001", 12, 2},
    {"0000000000011000", 13, 2},
    {"0000000000010111", 14, 2},
    {"0000000000010110", 15, 2},
    {"0000000000010101", 16, 2},
    {"0000000000011111", 27, 1},
    {"0000000000011110", 28, 1},
    {"0000000000011101", 29, 1},
    {"0000000000011100", 30, 1},
    {"0000000000011011", 31, 1},
};

/* indexed by the next 17 bits: code length (sign excluded), run, level */
typedef struct
{
    uint8_t len, run;
    uint16_t level;
} VlcEntry;

static VlcEntry *vlc_table;

static void build_vlc(void)
{
    int i;

    if (vlc_table != NULL)
    {
        return;
    }
    vlc_table = calloc(1 << 17, sizeof(VlcEntry));
    for (i = 0; i < (int)(sizeof(ac_codes) / sizeof(ac_codes[0])); i++)
    {
        int len = (int)strlen(ac_codes[i].code), j;
        uint32_t prefix = 0, n;
        for (j = 0; j < len; j++)
        {
            prefix = (prefix << 1) | (ac_codes[i].code[j] - '0');
        }
        for (n = 0; n < (1u << (17 - len)); n++)
        {
            VlcEntry *e = &vlc_table[(prefix << (17 - len)) | n];
            e->len = (uint8_t)len;
            e->run = (uint8_t)ac_codes[i].run;
            e->level = (uint16_t)ac_codes[i].level;
        }
    }
}

typedef struct
{
    const uint16_t *words;
    uint32_t nwords;
    uint32_t pos; /* in bits */
} Bits;

/* Bits are read MSB first from little-endian 16-bit words. */
static uint32_t peek(const Bits *b, int n)
{
    uint32_t w = b->pos >> 4, v;
    uint32_t w0 = w < b->nwords ? b->words[w] : 0;
    uint32_t w1 = w + 1 < b->nwords ? b->words[w + 1] : 0;
    uint32_t w2 = w + 2 < b->nwords ? b->words[w + 2] : 0;
    uint64_t all = ((uint64_t)w0 << 32) | (w1 << 16) | w2;

    v = (uint32_t)(all >> (48 - (b->pos & 15) - n));
    return v & ((1u << n) - 1);
}

static uint32_t take(Bits *b, int n)
{
    uint32_t v = peek(b, n);
    b->pos += n;
    return v;
}

/* Macroblock count and data size of a frame from the stream layer (cd.c);
 * 0 if `bs` is not one of its frames. */
int psx_st_frame_info(const void *bs, int *blocks, uint32_t *bytes);

/* Output: word 0 = number of codes, then the 16-bit codes. */
int DecDCTvlc2(u_long *bs, u_long *buf, DECDCTTAB table)
{
    const uint16_t *h = (const uint16_t *)bs;
    uint16_t *out = (uint16_t *)(buf + 1);
    uint32_t max = (0x12C00 - 4) / 2; /* the game's buffers are 0x12C00 bytes */
    uint32_t n = 0, limit = (uint32_t)h[0] * 2;
    int qscale = h[2], blocks = 0, done = 0;
    uint32_t bytes = 0x8000;
    Bits b;

    build_vlc();
    psx_st_frame_info(bs, &blocks, &bytes);
    b.words = h + 4;
    b.nwords = bytes > 8 ? (bytes - 8) / 2 : 0;
    b.pos = 0;
    if (h[1] != 0x3800 || (h[3] != 2 && h[3] != 1))
    {
        buf[0] = 0;
        return 0;
    }
    while (n + 64 < max && (blocks > 0 ? done < blocks * 6 : n < limit))
    {
        uint32_t dc = take(&b, 10);
        out[n++] = (uint16_t)((qscale << 10) | dc);
        for (;;)
        {
            uint32_t p = peek(&b, 17);
            if ((p >> 15) == 2)
            {
                b.pos += 2;
                out[n++] = 0xFE00;
                break;
            }
            if ((p >> 11) == 1)
            {
                b.pos += 6;
                {
                    uint32_t run = take(&b, 6), level = take(&b, 10);
                    out[n++] = (uint16_t)((run << 10) | level);
                }
            }
            else
            {
                const VlcEntry *e = &vlc_table[p];
                int level;
                if (e->len == 0)
                {
                    /* corrupt data: end the block and the frame here */
                    out[n++] = 0xFE00;
                    buf[0] = n;
                    return 0;
                }
                b.pos += e->len;
                level = take(&b, 1) ? -(int)e->level : e->level;
                out[n++] = (uint16_t)((e->run << 10) | (level & 0x3FF));
            }
            if (n + 2 >= max)
            {
                out[n++] = 0xFE00;
                break;
            }
        }
        done++;
    }
    buf[0] = n;
    return 0;
}

void DecDCTvlcBuild(u_short *table)
{
    build_vlc();
}

/* ---- MDEC --------------------------------------------------------------- */

static const uint8_t zigzag[64] = {
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
    41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
    30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

/* libpress's quantisation table (MPEG-1's intra matrix with a DC of 2),
 * in natural order */
static const uint8_t quant[64] = {
    2,  16, 19, 22, 26, 27, 29, 34, 16, 16, 22, 24, 27, 29, 34, 37, 19, 22, 26, 27, 29, 34,
    34, 38, 22, 22, 26, 27, 29, 34, 37, 40, 22, 26, 27, 29, 32, 35, 40, 48, 26, 27, 29, 32,
    35, 40, 48, 58, 26, 27, 29, 34, 38, 46, 56, 69, 27, 29, 35, 38, 46, 56, 69, 83,
};

static float idct_cos[8][8];

static void idct(const int32_t *in, int16_t *out)
{
    float tmp[64];
    int x, y, u;

    for (y = 0; y < 8; y++)
    {
        for (u = 0; u < 8; u++)
        {
            float s = 0;
            int v;
            for (v = 0; v < 8; v++)
            {
                s += idct_cos[y][v] * in[v * 8 + u];
            }
            tmp[y * 8 + u] = s;
        }
    }
    for (y = 0; y < 8; y++)
    {
        for (x = 0; x < 8; x++)
        {
            float s = 0;
            int r;
            for (u = 0; u < 8; u++)
            {
                s += idct_cos[x][u] * tmp[y * 8 + u];
            }
            r = (int)lrintf(s);
            out[y * 8 + x] = (int16_t)(r < -128 ? -128 : r > 127 ? 127 : r);
        }
    }
}

static uint8_t *out_data;  /* decoded macroblocks, in MDEC output order */
static size_t out_size, out_cap, out_pos;

static void emit(const void *p, size_t n)
{
    if (out_size + n > out_cap)
    {
        out_cap = (out_size + n) * 2;
        out_data = realloc(out_data, out_cap);
    }
    memcpy(out_data + out_size, p, n);
    out_size += n;
}

static uint8_t clamp8(float v)
{
    return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

/* mode bit 0: 24-bit output, else 15-bit; bit 1: set bit 15 (15-bit) */
void DecDCTin(u_long *buf, int mode)
{
    const uint16_t *c = (const uint16_t *)(buf + 1);
    uint32_t n = buf[0], i = 0;
    int rgb24 = mode & 1;
    uint16_t stp = (mode & 2) ? 0x8000 : 0;

    if (idct_cos[0][0] == 0)
    {
        int x, u;
        for (x = 0; x < 8; x++)
        {
            for (u = 0; u < 8; u++)
            {
                idct_cos[x][u] = (float)((u == 0 ? sqrt(0.5) : 1.0) * cos((2 * x + 1) * u * 3.14159265358979 / 16) / 2);
            }
        }
    }
    out_size = 0;
    out_pos = 0;
    while (i < n)
    {
        int16_t blk[6][64];
        int b;

        for (b = 0; b < 6 && i < n; b++)
        {
            int32_t coef[64];
            int q = c[i] >> 10, k = 0;
            int dc = c[i] & 0x3FF;
            memset(coef, 0, sizeof(coef));
            coef[0] = (dc & 0x200 ? dc - 0x400 : dc) * quant[0];
            i++;
            while (i < n && c[i] != 0xFE00)
            {
                int lev = c[i] & 0x3FF;
                k += (c[i] >> 10) + 1;
                if (k < 64)
                {
                    int pos = zigzag[k];
                    coef[pos] = ((lev & 0x200 ? lev - 0x400 : lev) * quant[pos] * q + 4) >> 3;
                }
                i++;
            }
            i++; /* end of block */
            idct(coef, blk[b]);
        }
        if (b < 6)
        {
            break;
        }
        /* blocks: Cr, Cb, Y top-left, top-right, bottom-left, bottom-right */
        {
            uint8_t mb[16 * 16 * 3];
            int x, y;
            for (y = 0; y < 16; y++)
            {
                for (x = 0; x < 16; x++)
                {
                    float Y = blk[2 + (y / 8) * 2 + x / 8][(y % 8) * 8 + x % 8] + 128.0f;
                    float cr = blk[0][(y / 2) * 8 + x / 2], cb = blk[1][(y / 2) * 8 + x / 2];
                    uint8_t *p = &mb[(y * 16 + x) * 3];
                    p[0] = clamp8(Y + 1.402f * cr);
                    p[1] = clamp8(Y - 0.3437f * cb - 0.7143f * cr);
                    p[2] = clamp8(Y + 1.772f * cb);
                }
            }
            if (rgb24)
            {
                emit(mb, sizeof(mb));
            }
            else
            {
                uint16_t px[256];
                for (x = 0; x < 256; x++)
                {
                    px[x] = (uint16_t)((mb[x * 3] >> 3) | ((mb[x * 3 + 1] >> 3) << 5) | ((mb[x * 3 + 2] >> 3) << 10) | stp);
                }
                emit(px, sizeof(px));
            }
        }
    }
}

/* ---- output and its interrupt ---------------------------------------------- */

static void (*out_cb)(void);
static void (*in_cb)(void);
static volatile int out_pending;

void psx_mdec_reset(void)
{
    out_cb = NULL;
    in_cb = NULL;
    out_pending = 0;
}

int psx_mdec_irq_pending(void)
{
    return out_pending;
}

void psx_mdec_irq(void)
{
    if (out_pending)
    {
        out_pending = 0;
        if (out_cb != NULL)
        {
            out_cb();
        }
    }
}

/* Copies the next `size` words of decoded output to `buf`. */
void DecDCTout(u_long *buf, int size)
{
    size_t bytes = (size_t)size * 4;
    size_t have = out_pos < out_size ? out_size - out_pos : 0;

    if (bytes > have)
    {
        memcpy(buf, out_data + out_pos, have);
        memset((uint8_t *)buf + have, 0, bytes - have);
    }
    else
    {
        memcpy(buf, out_data + out_pos, bytes);
    }
    out_pos += bytes;
    out_pending = 1;
    psx_irq_raise();
}

void DecDCTReset(int mode)
{
    out_pending = 0;
    out_size = out_pos = 0;
}

DECDCTENV *DecDCTGetEnv(DECDCTENV *env)
{
    return env;
}

DECDCTENV *DecDCTPutEnv(DECDCTENV *env)
{
    return env;
}

int DecDCTBufSize(u_long *bs)
{
    return ((const uint16_t *)bs)[0] + 1;
}

int DecDCTinSync(int mode)
{
    return 0;
}

static int out_idle(void *unused)
{
    return !out_pending;
}

int DecDCToutSync(int mode)
{
    if (mode == 0)
    {
        psx_park_until(out_idle, NULL);
    }
    return out_pending;
}

int DecDCTinCallback(void (*func)())
{
    in_cb = (void (*)(void))func;
    return 0;
}

int DecDCToutCallback(void (*func)())
{
    out_cb = (void (*)(void))func;
    return 0;
}

int DecDCTvlc(u_long *bs, u_long *buf)
{
    return DecDCTvlc2(bs, buf, NULL);
}
