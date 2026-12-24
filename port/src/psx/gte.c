/*
 * gte.c: the geometry transformation engine as native fixed-point C.
 *
 * Same registers, same arithmetic (shifts, saturation, the reciprocal-table
 * perspective division) as the coprocessor, so projected coordinates and Z
 * values match the PS1 exactly. This is maths, not emulation of the
 * coprocessor interface: the gte_* macros of inline_c.h call these
 * functions directly.
 */
#include <intrin.h>
#include <math.h>
#include <string.h>

#include "inline_c.h"
#include "psx_internal.h"

typedef struct
{
    /* data registers */
    int16_t v[3][3]; /* V0..V2: x, y, z */
    uint8_t rgbc[4];
    uint16_t otz;
    int32_t ir[4];   /* IR0..IR3 */
    int32_t sxy[3][2];
    uint16_t sz[4];  /* SZ0..SZ3 */
    uint8_t rgb[3][4];
    int32_t mac[4];  /* MAC0..MAC3 */
    /* control registers */
    int16_t rt[3][3];
    int32_t tr[3];
    int16_t llm[3][3];
    int32_t bk[3];
    int16_t lcm[3][3];
    int32_t fc[3];
    int32_t ofx, ofy;
    uint16_t h;
    int16_t dqa;
    int32_t dqb;
    int16_t zsf3, zsf4;
    uint32_t flag;
    PsxExact exact[3]; /* SXY0..2 before rounding (exact.c) */
    int scale;         /* psx_exact_scale */
    int tr_rest[3];    /* what the translation lost to rounding, in 4096ths (psx_exact_ldtr) */
} Gte;

static Gte g;

/* ---- saturation ------------------------------------------------------------ */

static int64_t mac_check(int n, int64_t v)
{
    /* MAC1..3 are 44-bit accumulators */
    if (v > 0x7FFFFFFFFFFLL)
    {
        g.flag |= 1u << (31 - n);
    }
    else if (v < -0x80000000000LL)
    {
        g.flag |= 1u << (28 - n);
    }
    return (v << 20) >> 20;
}

static __forceinline int32_t lim_ir(int n, int64_t v, int lm)
{
    int32_t lo = lm ? 0 : -0x8000;

    if (v < lo)
    {
        g.flag |= 1u << (25 - n);
        return lo;
    }
    if (v > 0x7FFF)
    {
        g.flag |= 1u << (25 - n);
        return 0x7FFF;
    }
    return (int32_t)v;
}

/* the same for what is 32 bits already */
static __forceinline int32_t lim_ir32(int n, int32_t v, int lm)
{
    int32_t lo = lm ? 0 : -0x8000;

    if (v < lo)
    {
        g.flag |= 1u << (25 - n);
        return lo;
    }
    if (v > 0x7FFF)
    {
        g.flag |= 1u << (25 - n);
        return 0x7FFF;
    }
    return (int32_t)v;
}

static uint8_t lim_color(int n, int32_t v)
{
    if (v < 0)
    {
        g.flag |= 1u << (22 - n);
        return 0;
    }
    if (v > 0xFF)
    {
        g.flag |= 1u << (22 - n);
        return 0xFF;
    }
    return (uint8_t)v;
}

static __forceinline uint16_t lim_sz(int64_t v)
{
    if (v < 0)
    {
        g.flag |= 1u << 18;
        return 0;
    }
    if (v > 0xFFFF)
    {
        g.flag |= 1u << 18;
        return 0xFFFF;
    }
    return (uint16_t)v;
}

static __forceinline uint16_t lim_sz32(int32_t v)
{
    if (v < 0)
    {
        g.flag |= 1u << 18;
        return 0;
    }
    if (v > 0xFFFF)
    {
        g.flag |= 1u << 18;
        return 0xFFFF;
    }
    return (uint16_t)v;
}

static __forceinline int32_t lim_sxy(int n, int32_t v)
{
    if (v < -0x400)
    {
        g.flag |= 1u << (14 - n);
        return -0x400;
    }
    if (v > 0x3FF)
    {
        g.flag |= 1u << (14 - n);
        return 0x3FF;
    }
    return (int32_t)v;
}

static int32_t lim_ir0(int64_t v)
{
    if (v < 0)
    {
        g.flag |= 1u << 12;
        return 0;
    }
    if (v > 0x1000)
    {
        g.flag |= 1u << 12;
        return 0x1000;
    }
    return (int32_t)v;
}

static __forceinline void mac0_check(int64_t v)
{
    if (v > 0x7FFFFFFFLL)
    {
        g.flag |= 1u << 16;
    }
    else if (v < -0x80000000LL)
    {
        g.flag |= 1u << 15;
    }
}

/* ---- perspective division (unsigned Newton-Raphson with the ROM table) ---- */

static uint8_t unr_table[0x101];

static void init_unr(void)
{
    int i;

    for (i = 0; i < 0x101; i++)
    {
        int v = (0x40000 / (i + 0x100) + 1) / 2 - 0x101;
        unr_table[i] = (uint8_t)(v < 0 ? 0 : v);
    }
}

static uint32_t divide(uint32_t h, uint32_t sz)
{
    uint32_t n, d, u;
    unsigned long top;
    uint64_t r;

    if (h >= sz * 2)
    {
        g.flag |= 1u << 17;
        return 0x1FFFF;
    }
    _BitScanReverse(&top, sz); /* not 0: h is less than twice it */
    n = h << (15 - top);
    d = sz << (15 - top);
    u = unr_table[(d - 0x7FC0) >> 7] + 0x101;
    d = (0x2000080 - d * u) >> 8;
    d = (0x0000080 + d * u) >> 8;
    r = ((uint64_t)n * d + 0x8000) >> 16;
    return r > 0x1FFFF ? 0x1FFFF : (uint32_t)r;
}

static uint32_t sxy_word(int i)
{
    return ((uint32_t)(uint16_t)g.sxy[i][1] << 16) | (uint16_t)g.sxy[i][0];
}

/* ---- FIFOs ---------------------------------------------------------------------- */

static void push_sz(uint16_t z)
{
    g.sz[0] = g.sz[1];
    g.sz[1] = g.sz[2];
    g.sz[2] = g.sz[3];
    g.sz[3] = z;
}

static __forceinline void push_sxy(int32_t x, int32_t y)
{
    g.sxy[0][0] = g.sxy[1][0];
    g.sxy[0][1] = g.sxy[1][1];
    g.sxy[1][0] = g.sxy[2][0];
    g.sxy[1][1] = g.sxy[2][1];
    g.sxy[2][0] = x;
    g.sxy[2][1] = y;
    g.exact[0] = g.exact[1];
    g.exact[1] = g.exact[2];
    g.exact[2].ok = 0;
}

static void push_color(void)
{
    memcpy(g.rgb[0], g.rgb[1], 4);
    memcpy(g.rgb[1], g.rgb[2], 4);
    g.rgb[2][0] = lim_color(1, g.mac[1] >> 4);
    g.rgb[2][1] = lim_color(2, g.mac[2] >> 4);
    g.rgb[2][2] = lim_color(3, g.mac[3] >> 4);
    g.rgb[2][3] = g.rgbc[3];
}

/* to the whole number next to v that is further from 0 */
static __forceinline int32_t away(double v)
{
    int32_t n = (int32_t)v;

    return n + (n < v && v > 0) - (n > v && v < 0);
}

/* ---- operations ----------------------------------------------------------------- */

/* two 16-bit values: their product fits in 32 bits, which is much faster in a 32-bit program */
#define MUL(a, b) (int64_t)((int32_t)(a) * (int32_t)(b))

static __forceinline void set_mac_ir(int64_t m1, int64_t m2, int64_t m3, int sh, int lm)
{
    g.mac[1] = (int32_t)(mac_check(1, m1) >> sh);
    g.mac[2] = (int32_t)(mac_check(2, m2) >> sh);
    g.mac[3] = (int32_t)(mac_check(3, m3) >> sh);
    g.ir[1] = lim_ir32(1, g.mac[1], lm);
    g.ir[2] = lim_ir32(2, g.mac[2], lm);
    g.ir[3] = lim_ir32(3, g.mac[3], lm);
}

/* MAC1..3 after a shift by 12: tr + (a + b + c) / 4096, of three products. In 32 bits,
 * as sums in 64 take several times as long in a 32-bit program; the sum leaves the
 * accumulator's 44 bits exactly when this one leaves its 32. */
static __forceinline int32_t mac_shifted(int n, int32_t tr, int32_t a, int32_t b, int32_t c)
{
    int32_t part = (a >> 12) + (b >> 12) + (c >> 12) + (((a & 4095) + (b & 4095) + (c & 4095)) >> 12);
    int32_t v = (int32_t)((uint32_t)tr + (uint32_t)part);

    if (((tr ^ v) & (part ^ v)) < 0)
    {
        g.flag |= 1u << ((tr >= 0 ? 31 : 28) - n);
    }
    return v;
}

static __forceinline void rtp(int i, int sf, int last)
{
    int32_t x = g.v[i][0], y = g.v[i][1], z = g.v[i][2];
    int32_t p[3][3];
    uint32_t div;
    int64_t sxv, syv;
    int r;

    for (r = 0; r < 3; r++)
    {
        p[r][0] = g.rt[r][0] * x;
        p[r][1] = g.rt[r][1] * y;
        p[r][2] = g.rt[r][2] * z;
    }
    if (sf)
    {
        g.mac[1] = mac_shifted(1, g.tr[0], p[0][0], p[0][1], p[0][2]);
        g.mac[2] = mac_shifted(2, g.tr[1], p[1][0], p[1][1], p[1][2]);
        g.mac[3] = mac_shifted(3, g.tr[2], p[2][0], p[2][1], p[2][2]);
        g.ir[1] = lim_ir32(1, g.mac[1], 0);
        g.ir[2] = lim_ir32(2, g.mac[2], 0);
        g.ir[3] = lim_ir32(3, g.mac[3], 0);
        push_sz(lim_sz32(g.mac[3]));
    }
    else
    {
        int64_t m3 = ((int64_t)g.tr[2] << 12) + p[2][0] + p[2][1] + p[2][2];

        set_mac_ir(((int64_t)g.tr[0] << 12) + p[0][0] + p[0][1] + p[0][2],
                   ((int64_t)g.tr[1] << 12) + p[1][0] + p[1][1] + p[1][2], m3, 0, 0);
        push_sz(lim_sz(mac_check(3, m3) >> 12));
    }
    div = divide(g.h, g.sz[3]);
    sxv = (int64_t)g.ofx + g.ir[1] * (int64_t)(int32_t)div;
    syv = (int64_t)g.ofy + g.ir[2] * (int64_t)(int32_t)div;
    mac0_check(sxv);
    mac0_check(syv);
    push_sxy(lim_sxy(1, (int32_t)(sxv >> 16)), lim_sxy(2, (int32_t)(syv >> 16)));
    if (psx_exact_on)
    {
        /* the same projection without rounding, or the limits on its parts.
         * Behind the camera too: with its depth the renderer cuts a polygon
         * where it should, and not at coordinates the GTE limited. All these
         * sums are whole numbers that a double holds. */
        PsxExact *e = &g.exact[2];
        double m[3], k;

        for (r = 0; r < 3; r++)
        {
            m[r] = g.tr[r] * 4096.0 + p[r][0] + p[r][1] + p[r][2] + g.tr_rest[r];
        }
        if (m[2] > -64 && m[2] < 64)
        {
            m[2] = m[2] < 0 ? -64 : 64;
        }
        k = (double)g.h / m[2];
        e->x = (float)(g.ofx / 65536.0 + m[0] * k);
        e->y = (float)(g.ofy / 65536.0 + m[1] * k);
        e->z = (float)(m[2] / 4096.0);
        e->word = sxy_word(2);
        e->scale = g.scale;
        e->ok = 1;
    }
    if (last)
    {
        int64_t m0 = (int64_t)g.dqb + (int64_t)g.dqa * div;
        mac0_check(m0);
        g.mac[0] = (int32_t)m0;
        g.ir[0] = lim_ir0(m0 >> 12);
    }
}

static void mvmva(int sf, int mx, int vi, int cv, int lm)
{
    int sh = sf ? 12 : 0;
    int16_t (*m)[3];
    int16_t garbage[3][3];
    int32_t vx, vy, vz;
    int64_t t[3] = {0, 0, 0};

    switch (mx)
    {
        case 0: m = g.rt; break;
        case 1: m = g.llm; break;
        case 2: m = g.lcm; break;
        default:
            memset(garbage, 0, sizeof(garbage));
            m = garbage;
            break;
    }
    if (vi == 3)
    {
        vx = g.ir[1];
        vy = g.ir[2];
        vz = g.ir[3];
    }
    else
    {
        vx = g.v[vi][0];
        vy = g.v[vi][1];
        vz = g.v[vi][2];
    }
    switch (cv)
    {
        case 0:
            t[0] = (int64_t)g.tr[0] << 12; t[1] = (int64_t)g.tr[1] << 12; t[2] = (int64_t)g.tr[2] << 12;
            break;
        case 1:
            t[0] = (int64_t)g.bk[0] << 12; t[1] = (int64_t)g.bk[1] << 12; t[2] = (int64_t)g.bk[2] << 12;
            break;
        case 2:
            /* the far-colour vector is broken in hardware: only the last
             * column takes part */
            t[0] = (int64_t)g.fc[0] << 12; t[1] = (int64_t)g.fc[1] << 12; t[2] = (int64_t)g.fc[2] << 12;
            set_mac_ir(MUL(m[0][1], vy) + MUL(m[0][2], vz), MUL(m[1][1], vy) + MUL(m[1][2], vz), MUL(m[2][1], vy) + MUL(m[2][2], vz),
                       sh, lm);
            return;
        default:
            break;
    }
    set_mac_ir(t[0] + MUL(m[0][0], vx) + MUL(m[0][1], vy) + MUL(m[0][2], vz),
               t[1] + MUL(m[1][0], vx) + MUL(m[1][1], vy) + MUL(m[1][2], vz),
               t[2] + MUL(m[2][0], vx) + MUL(m[2][1], vy) + MUL(m[2][2], vz), sh, lm);
}

/* Light the normal V[vi] into IR1..3 (local light, then light colour). */
static void light(int vi, int sf, int lm)
{
    mvmva(sf, 1, vi, 3, lm);
    mvmva(sf, 2, 3, 1, lm);
}

/* MAC = colour * IR, then optionally depth-cue towards the far colour. */
static void color_ir(const uint8_t *c, int sf, int lm, int depth)
{
    int sh = sf ? 12 : 0;
    int64_t m1 = ((int64_t)c[0] * g.ir[1]) << 4;
    int64_t m2 = ((int64_t)c[1] * g.ir[2]) << 4;
    int64_t m3 = ((int64_t)c[2] * g.ir[3]) << 4;

    if (depth)
    {
        int32_t i1 = lim_ir(1, (((int64_t)g.fc[0] << 12) - m1) >> sh, 0);
        int32_t i2 = lim_ir(2, (((int64_t)g.fc[1] << 12) - m2) >> sh, 0);
        int32_t i3 = lim_ir(3, (((int64_t)g.fc[2] << 12) - m3) >> sh, 0);
        m1 += (int64_t)i1 * g.ir[0];
        m2 += (int64_t)i2 * g.ir[0];
        m3 += (int64_t)i3 * g.ir[0];
    }
    set_mac_ir(m1, m2, m3, sh, lm);
    push_color();
}

/* Depth-cue an already shifted colour MAC (<< 16 of 8-bit). */
static void depth_cue(int64_t m1, int64_t m2, int64_t m3, int sf, int lm)
{
    int sh = sf ? 12 : 0;
    int32_t i1 = lim_ir(1, (((int64_t)g.fc[0] << 12) - m1) >> sh, 0);
    int32_t i2 = lim_ir(2, (((int64_t)g.fc[1] << 12) - m2) >> sh, 0);
    int32_t i3 = lim_ir(3, (((int64_t)g.fc[2] << 12) - m3) >> sh, 0);

    set_mac_ir(m1 + (int64_t)i1 * g.ir[0], m2 + (int64_t)i2 * g.ir[0], m3 + (int64_t)i3 * g.ir[0], sh, lm);
    push_color();
}

void psx_gte_op(unsigned long cmd)
{
    int sf = (cmd >> 19) & 1;
    int lm = (cmd >> 10) & 1;
    int sh = sf ? 12 : 0;
    int i;

    g.flag = 0;
    switch (cmd & 0x3F)
    {
        case 0x01: /* RTPS */
            rtp(0, sf, 1);
            break;
        case 0x30: /* RTPT */
            rtp(0, sf, 0);
            rtp(1, sf, 0);
            rtp(2, sf, 1);
            break;
        case 0x06: /* NCLIP */
        {
            int64_t m0 = (int64_t)g.sxy[0][0] * g.sxy[1][1] + (int64_t)g.sxy[1][0] * g.sxy[2][1] +
                         (int64_t)g.sxy[2][0] * g.sxy[0][1] - (int64_t)g.sxy[0][0] * g.sxy[2][1] -
                         (int64_t)g.sxy[1][0] * g.sxy[0][1] - (int64_t)g.sxy[2][0] * g.sxy[1][1];
            mac0_check(m0);
            g.mac[0] = (int32_t)m0;
            if (psx_exact_draw && g.exact[0].ok && g.exact[1].ok && g.exact[2].ok)
            {
                /* which way it faces, from where it really is */
                const PsxExact *a = &g.exact[0], *b = &g.exact[1], *c = &g.exact[2];
                double area = ((double)b->x - a->x) * ((double)c->y - a->y) - ((double)b->y - a->y) * ((double)c->x - a->x);

                if ((a->z < 0) ^ (b->z < 0) ^ (c->z < 0))
                {
                    area = -area; /* a corner behind the camera is mirrored */
                }
                g.mac[0] = area > 2e9 ? 2000000000 : area < -2e9 ? -2000000000 : away(area);
            }
            break;
        }
        case 0x0C: /* OP */
            set_mac_ir((int64_t)g.rt[1][1] * g.ir[3] - (int64_t)g.rt[2][2] * g.ir[2],
                       (int64_t)g.rt[2][2] * g.ir[1] - (int64_t)g.rt[0][0] * g.ir[3],
                       (int64_t)g.rt[0][0] * g.ir[2] - (int64_t)g.rt[1][1] * g.ir[1], sh, lm);
            break;
        case 0x10: /* DPCS */
            depth_cue((int64_t)g.rgbc[0] << 16, (int64_t)g.rgbc[1] << 16, (int64_t)g.rgbc[2] << 16, sf, lm);
            break;
        case 0x2A: /* DPCT */
            for (i = 0; i < 3; i++)
            {
                depth_cue((int64_t)g.rgb[0][0] << 16, (int64_t)g.rgb[0][1] << 16, (int64_t)g.rgb[0][2] << 16, sf,
                          lm);
            }
            break;
        case 0x11: /* INTPL */
            depth_cue((int64_t)g.ir[1] << 12, (int64_t)g.ir[2] << 12, (int64_t)g.ir[3] << 12, sf, lm);
            break;
        case 0x12: /* MVMVA */
            mvmva(sf, (cmd >> 17) & 3, (cmd >> 15) & 3, (cmd >> 13) & 3, lm);
            break;
        case 0x13: /* NCDS */
            light(0, sf, lm);
            color_ir(g.rgbc, sf, lm, 1);
            break;
        case 0x16: /* NCDT */
            for (i = 0; i < 3; i++)
            {
                light(i, sf, lm);
                color_ir(g.rgbc, sf, lm, 1);
            }
            break;
        case 0x1B: /* NCCS */
            light(0, sf, lm);
            color_ir(g.rgbc, sf, lm, 0);
            break;
        case 0x3F: /* NCCT */
            for (i = 0; i < 3; i++)
            {
                light(i, sf, lm);
                color_ir(g.rgbc, sf, lm, 0);
            }
            break;
        case 0x1E: /* NCS */
            light(0, sf, lm);
            push_color();
            break;
        case 0x20: /* NCT */
            for (i = 0; i < 3; i++)
            {
                light(i, sf, lm);
                push_color();
            }
            break;
        case 0x1C: /* CC */
            mvmva(sf, 2, 3, 1, lm);
            color_ir(g.rgbc, sf, lm, 0);
            break;
        case 0x14: /* CDP */
            mvmva(sf, 2, 3, 1, lm);
            color_ir(g.rgbc, sf, lm, 1);
            break;
        case 0x29: /* DCPL */
            color_ir(g.rgbc, sf, lm, 1);
            break;
        case 0x28: /* SQR */
            set_mac_ir((int64_t)g.ir[1] * g.ir[1], (int64_t)g.ir[2] * g.ir[2], (int64_t)g.ir[3] * g.ir[3], sh, lm);
            break;
        case 0x2D: /* AVSZ3 */
        {
            int64_t m0 = (int64_t)g.zsf3 * (g.sz[1] + g.sz[2] + g.sz[3]);
            mac0_check(m0);
            g.mac[0] = (int32_t)m0;
            g.otz = lim_sz(m0 >> 12);
            break;
        }
        case 0x2E: /* AVSZ4 */
        {
            int64_t m0 = (int64_t)g.zsf4 * (g.sz[0] + g.sz[1] + g.sz[2] + g.sz[3]);
            mac0_check(m0);
            g.mac[0] = (int32_t)m0;
            g.otz = lim_sz(m0 >> 12);
            break;
        }
        case 0x3D: /* GPF */
            set_mac_ir((int64_t)g.ir[1] * g.ir[0], (int64_t)g.ir[2] * g.ir[0], (int64_t)g.ir[3] * g.ir[0], sh, lm);
            push_color();
            break;
        case 0x3E: /* GPL */
            set_mac_ir(((int64_t)g.mac[1] << sh) + (int64_t)g.ir[1] * g.ir[0],
                       ((int64_t)g.mac[2] << sh) + (int64_t)g.ir[2] * g.ir[0],
                       ((int64_t)g.mac[3] << sh) + (int64_t)g.ir[3] * g.ir[0], sh, lm);
            push_color();
            break;
        default:
            psx_log("GTE: unsupported command %08lx\n", cmd);
            break;
    }
    if (g.flag & 0x7F87E000)
    {
        g.flag |= 0x80000000;
    }
}

/* ---- loads ------------------------------------------------------------------------ */

static void load_v(int i, const void *p)
{
    const int16_t *s = (const int16_t *)p;
    g.v[i][0] = s[0];
    g.v[i][1] = s[1];
    g.v[i][2] = s[2];
}

void psx_gte_ldv0(const void *v) { load_v(0, v); }
void psx_gte_ldv1(const void *v) { load_v(1, v); }
void psx_gte_ldv2(const void *v) { load_v(2, v); }

void psx_gte_ldv3(const void *v0, const void *v1, const void *v2)
{
    load_v(0, v0);
    load_v(1, v1);
    load_v(2, v2);
}

void psx_gte_ldv3c(const void *v)
{
    const int16_t *s = (const int16_t *)v;
    load_v(0, s);
    load_v(1, s + 4);
    load_v(2, s + 8);
}

void psx_gte_ldv01(const void *v0, const void *v1)
{
    load_v(0, v0);
    load_v(1, v1);
}

void psx_gte_ldv01c(const void *v)
{
    const int16_t *s = (const int16_t *)v;
    load_v(0, s);
    load_v(1, s + 4);
}

/* A VECTOR (32-bit components) into V0, truncated to 16 bits. */
void psx_gte_llv0(const void *v)
{
    const int32_t *l = (const int32_t *)v;
    g.v[0][0] = (int16_t)l[0];
    g.v[0][1] = (int16_t)l[1];
    g.v[0][2] = (int16_t)l[2];
}

/* A column of a matrix into IR1..3. */
void psx_gte_ldclmv(const void *m)
{
    const int16_t *s = (const int16_t *)m;
    g.ir[1] = s[0];
    g.ir[2] = s[3];
    g.ir[3] = s[6];
}

void psx_gte_ldsv(const void *v)
{
    const int16_t *s = (const int16_t *)v;
    g.ir[1] = s[0];
    g.ir[2] = s[1];
    g.ir[3] = s[2];
}

void psx_gte_ldlvl(const void *v)
{
    const int32_t *l = (const int32_t *)v;
    g.ir[1] = (int16_t)l[0];
    g.ir[2] = (int16_t)l[1];
    g.ir[3] = (int16_t)l[2];
}

void psx_gte_ldrgb(const void *c)
{
    memcpy(g.rgbc, c, 4);
}

void psx_gte_ldrgb3(const void *c0, const void *c1, const void *c2)
{
    memcpy(g.rgb[0], c0, 4);
    memcpy(g.rgb[1], c1, 4);
    memcpy(g.rgb[2], c2, 4);
}

void psx_gte_lddp(long p)
{
    g.ir[0] = (int16_t)p;
}

void psx_gte_ldsxy3(long a, long b, long c)
{
    g.sxy[0][0] = (int16_t)a;
    g.sxy[0][1] = (int16_t)(a >> 16);
    g.sxy[1][0] = (int16_t)b;
    g.sxy[1][1] = (int16_t)(b >> 16);
    g.sxy[2][0] = (int16_t)c;
    g.sxy[2][1] = (int16_t)(c >> 16);
    g.exact[0].ok = g.exact[1].ok = g.exact[2].ok = 0;
}

void psx_gte_ldsz3(long a, long b, long c)
{
    g.sz[1] = (uint16_t)a;
    g.sz[2] = (uint16_t)b;
    g.sz[3] = (uint16_t)c;
}

void psx_gte_ldsz4(long a, long b, long c, long d)
{
    g.sz[0] = (uint16_t)a;
    g.sz[1] = (uint16_t)b;
    g.sz[2] = (uint16_t)c;
    g.sz[3] = (uint16_t)d;
}

/* Outer product operands: IR1..3 and the diagonal of the rotation matrix. */
void psx_gte_ldopv1(const void *v)
{
    const int32_t *l = (const int32_t *)v;
    g.rt[0][0] = (int16_t)l[0];
    g.rt[1][1] = (int16_t)l[1];
    g.rt[2][2] = (int16_t)l[2];
}

void psx_gte_ldopv2(const void *v)
{
    const int32_t *l = (const int32_t *)v;
    g.ir[1] = (int16_t)l[0];
    g.ir[2] = (int16_t)l[1];
    g.ir[3] = (int16_t)l[2];
}

void psx_gte_ldtr(long x, long y, long z)
{
    g.tr_rest[0] = g.tr_rest[1] = g.tr_rest[2] = 0;
    g.tr[0] = x;
    g.tr[1] = y;
    g.tr[2] = z;
}

static void load_matrix(int16_t m[3][3], const void *src)
{
    memcpy(m, ((const MATRIX *)src)->m, sizeof(int16_t) * 9);
}

void psx_gte_SetRotMatrix(const void *m) { load_matrix(g.rt, m); }
void psx_gte_SetLightMatrix(const void *m) { load_matrix(g.llm, m); }
void psx_gte_SetColorMatrix(const void *m) { load_matrix(g.lcm, m); }

void psx_gte_SetTransMatrix(const void *m)
{
    const MATRIX *x = (const MATRIX *)m;
    g.tr_rest[0] = g.tr_rest[1] = g.tr_rest[2] = 0;
    g.tr[0] = x->t[0];
    g.tr[1] = x->t[1];
    g.tr[2] = x->t[2];
}

void psx_gte_SetTransVector(const void *v)
{
    const int32_t *l = (const int32_t *)v;
    g.tr_rest[0] = g.tr_rest[1] = g.tr_rest[2] = 0;
    g.tr[0] = l[0];
    g.tr[1] = l[1];
    g.tr[2] = l[2];
}

void psx_gte_SetBackColor(long r, long gr, long b)
{
    g.bk[0] = r << 4;
    g.bk[1] = gr << 4;
    g.bk[2] = b << 4;
}

void psx_gte_SetFarColor(long r, long gr, long b)
{
    g.fc[0] = r << 4;
    g.fc[1] = gr << 4;
    g.fc[2] = b << 4;
}

void psx_gte_SetGeomOffset(long x, long y)
{
    g.ofx = x << 16;
    g.ofy = y << 16;
}

void psx_gte_SetGeomScreen(long h)
{
    g.h = (uint16_t)h;
}

void psx_gte_SetDQA(long a)
{
    g.dqa = (int16_t)a;
}

void psx_gte_SetDQB(long b)
{
    g.dqb = (int32_t)b;
}

/* ---- stores --------------------------------------------------------------------------- */

/* SXYi stored at p */
static void put_sxy(void *p, int i)
{
    *(uint32_t *)p = sxy_word(i);
    psx_exact_store(p, sxy_word(i), &g.exact[i]);
}

void psx_gte_stsxy(void *p) { put_sxy(p, 2); }
void psx_gte_stsxy0(void *p) { put_sxy(p, 0); }
void psx_gte_stsxy1(void *p) { put_sxy(p, 1); }
void psx_gte_stsxy2(void *p) { put_sxy(p, 2); }

void psx_gte_stsxy01(void *a, void *b)
{
    put_sxy(a, 0);
    put_sxy(b, 1);
}

void psx_gte_stsxy3(void *a, void *b, void *c)
{
    put_sxy(a, 0);
    put_sxy(b, 1);
    put_sxy(c, 2);
}

void psx_gte_stsxy3c(void *p)
{
    uint32_t *l = (uint32_t *)p;
    put_sxy(&l[0], 0);
    put_sxy(&l[1], 1);
    put_sxy(&l[2], 2);
}

/* SXY0..2 into a primitive: the first at byte `first`, then every `stride`. */
void psx_gte_stsxy3_stride(void *prim, int first, int stride)
{
    uint8_t *b = (uint8_t *)prim + first;
    put_sxy(b, 0);
    put_sxy(b + stride, 1);
    put_sxy(b + 2 * stride, 2);
}

void psx_gte_stsz(void *p) { *(int32_t *)p = g.sz[3]; }

void psx_gte_stsz3(void *a, void *b, void *c)
{
    *(int32_t *)a = g.sz[1];
    *(int32_t *)b = g.sz[2];
    *(int32_t *)c = g.sz[3];
}

void psx_gte_stsz4(void *a, void *b, void *c, void *d)
{
    *(int32_t *)a = g.sz[0];
    *(int32_t *)b = g.sz[1];
    *(int32_t *)c = g.sz[2];
    *(int32_t *)d = g.sz[3];
}

void psx_gte_stsz3c(void *p)
{
    int32_t *l = (int32_t *)p;
    l[0] = g.sz[1];
    l[1] = g.sz[2];
    l[2] = g.sz[3];
}

void psx_gte_stsz4c(void *p)
{
    int32_t *l = (int32_t *)p;
    l[0] = g.sz[0];
    l[1] = g.sz[1];
    l[2] = g.sz[2];
    l[3] = g.sz[3];
}

void psx_gte_stotz(void *p) { *(int32_t *)p = g.otz; }
void psx_gte_stopz(void *p) { *(int32_t *)p = g.mac[0]; }
void psx_gte_stdp(void *p) { *(int32_t *)p = g.ir[0]; }
void psx_gte_stflg(void *p) { *(uint32_t *)p = g.flag; }

void psx_gte_stsv(void *v)
{
    int16_t *s = (int16_t *)v;
    s[0] = (int16_t)g.ir[1];
    s[1] = (int16_t)g.ir[2];
    s[2] = (int16_t)g.ir[3];
}

void psx_gte_stlvnl(void *v)
{
    int32_t *l = (int32_t *)v;
    l[0] = g.mac[1];
    l[1] = g.mac[2];
    l[2] = g.mac[3];
}

void psx_gte_stlvl(void *v)
{
    int32_t *l = (int32_t *)v;
    l[0] = g.ir[1];
    l[1] = g.ir[2];
    l[2] = g.ir[3];
}

void psx_gte_stclmv(void *m)
{
    int16_t *s = (int16_t *)m;
    s[0] = (int16_t)g.ir[1];
    s[3] = (int16_t)g.ir[2];
    s[6] = (int16_t)g.ir[3];
}

void psx_gte_strgb(void *c) { memcpy(c, g.rgb[2], 4); }

void psx_gte_strgb3(void *a, void *b, void *c)
{
    memcpy(a, g.rgb[0], 4);
    memcpy(b, g.rgb[1], 4);
    memcpy(c, g.rgb[2], 4);
}

void psx_gte_stir(void *a, void *b, void *c)
{
    *(int32_t *)a = g.ir[1];
    *(int32_t *)b = g.ir[2];
    *(int32_t *)c = g.ir[3];
}

void psx_exact_mfc2(int r, PsxExact *e)
{
    *e = g.exact[r - 12];
}

void psx_exact_mtc2(int r, const PsxExact *e)
{
    if (psx_exact_on && e->ok && e->word == sxy_word(r - 12))
    {
        g.exact[r - 12] = *e;
    }
}

void psx_exact_ldtr(const void *m, const void *v)
{
    const MATRIX *x = (const MATRIX *)m;
    const int32_t *l = (const int32_t *)v;
    int64_t rest[3];
    int i;

    for (i = 0; i < 3; i++)
    {
        rest[i] = (int64_t)x->m[i][0] * l[0] + (int64_t)x->m[i][1] * l[1] + (int64_t)x->m[i][2] * l[2] -
                  (int64_t)g.tr[i] * 4096;
        if (rest[i] < -3 * 4096 || rest[i] > 3 * 4096)
        {
            return; /* it was something else */
        }
    }
    for (i = 0; i < 3; i++)
    {
        g.tr_rest[i] = (int)rest[i];
    }
}

/* the projection of what is PSX_EXACT_FIXED */
static double fixed_h, fixed_x, fixed_y;

void psx_exact_scale(int scale)
{
    g.scale = scale;
    if (scale & PSX_EXACT_FIXED)
    {
        fixed_h = g.h;
        fixed_x = g.ofx / 65536.0;
        fixed_y = g.ofy / 65536.0;
    }
}

/* How far the camera is from the plane that three corners lie in, in units of their depth; 0 if they are in a line. */
double psx_exact_plane(const PsxExact *a, const PsxExact *b, const PsxExact *c)
{
    const PsxExact *e[3];
    double p[3][3], u[3], v[3], n[3], len;
    int i;

    e[0] = a;
    e[1] = b;
    e[2] = c;
    if (fixed_h == 0)
    {
        return 0;
    }
    for (i = 0; i < 3; i++)
    {
        p[i][0] = (e[i]->x - fixed_x) * e[i]->z / fixed_h;
        p[i][1] = (e[i]->y - fixed_y) * e[i]->z / fixed_h;
        p[i][2] = e[i]->z;
    }
    for (i = 0; i < 3; i++)
    {
        u[i] = p[1][i] - p[0][i];
        v[i] = p[2][i] - p[0][i];
    }
    n[0] = u[1] * v[2] - u[2] * v[1];
    n[1] = u[2] * v[0] - u[0] * v[2];
    n[2] = u[0] * v[1] - u[1] * v[0];
    len = sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    return len < 1 ? 0 : fabs(n[0] * p[0][0] + n[1] * p[0][1] + n[2] * p[0][2]) / len;
}

void psx_exact_addtr(float x, float y, float z)
{
    g.tr_rest[0] += (int)x;
    g.tr_rest[1] += (int)y;
    g.tr_rest[2] += (int)z;
}

void psx_exact_ldsxy3(const void *a, const void *b, const void *c)
{
    const uint32_t *w[3];
    int i;

    w[0] = a;
    w[1] = b;
    w[2] = c;
    psx_gte_ldsxy3(*w[0], *w[1], *w[2]);
    for (i = 0; i < 3; i++)
    {
        psx_exact_load(w[i], *w[i], &g.exact[i]);
    }
}

/* gtedraw.s splits a near polygon at an edge's middle, rounded to whole units:
 * off the edge its unsplit neighbour draws, leaving pinholes between them. */
void psx_exact_middle(const void *a, const void *b)
{
    PsxExact p, q, *e = &g.exact[2];

    if (e->ok && psx_exact_load(a, *(const uint32_t *)a, &p) && psx_exact_load(b, *(const uint32_t *)b, &q))
    {
        double z = (double)p.z + q.z;

        e->x = (float)(((double)p.x * p.z + (double)q.x * q.z) / z);
        e->y = (float)(((double)p.y * p.z + (double)q.y * q.z) / z);
        e->z = (float)(z / 2);
    }
}

/* ---- state for libgte.c ---------------------------------------------------------------- */

void psx_gte_init(void)
{
    memset(&g, 0, sizeof(g));
    g.scale = PSX_EXACT_WORLD;
    init_unr();
    g.zsf3 = 0x155;
    g.zsf4 = 0x100;
    g.h = 1000;
    g.dqa = -0x1062;
    g.dqb = 0x1400000;
}

void psx_gte_get_rot(MATRIX *m)
{
    memcpy(m->m, g.rt, sizeof(g.rt));
    m->t[0] = g.tr[0];
    m->t[1] = g.tr[1];
    m->t[2] = g.tr[2];
}

void psx_gte_set_rot_trans(const MATRIX *m)
{
    memcpy(g.rt, m->m, sizeof(g.rt));
    g.tr_rest[0] = g.tr_rest[1] = g.tr_rest[2] = 0;
    g.tr[0] = m->t[0];
    g.tr[1] = m->t[1];
    g.tr[2] = m->t[2];
}

/* ---- registers by number (mfc2/mtc2, cfc2/ctc2) ---------------------------------------- */
/* For code that moves GTE registers directly, as hand-written MIPS does: the
 * hardware's rules per register (sign extension, the SXYP push, IRGB/ORGB,
 * LZCS/LZCR, H read back sign-extended, the FLAG summary bit). */

static int32_t lzcs, lzcr = 32;
static uint32_t res1;

static uint32_t pack16(int32_t lo, int32_t hi)
{
    return ((uint32_t)(uint16_t)hi << 16) | (uint16_t)lo;
}

static int32_t orgb_part(int32_t ir)
{
    ir >>= 7;
    return ir < 0 ? 0 : ir > 0x1F ? 0x1F : ir;
}

unsigned long psx_gte_mfc2(int r)
{
    switch (r)
    {
        case 0: case 2: case 4:
            return pack16(g.v[r / 2][0], g.v[r / 2][1]);
        case 1: case 3: case 5:
            return (uint32_t)(int32_t)g.v[r / 2][2];
        case 6:
            return (uint32_t)g.rgbc[0] | g.rgbc[1] << 8 | g.rgbc[2] << 16 | (uint32_t)g.rgbc[3] << 24;
        case 7:
            return g.otz;
        case 8: case 9: case 10: case 11:
            return (uint32_t)(int32_t)(int16_t)g.ir[r - 8];
        case 12: case 13: case 14:
            return sxy_word(r - 12);
        case 15:
            return sxy_word(2);
        case 16: case 17: case 18: case 19:
            return g.sz[r - 16];
        case 20: case 21: case 22:
            return (uint32_t)g.rgb[r - 20][0] | g.rgb[r - 20][1] << 8 | g.rgb[r - 20][2] << 16 |
                   (uint32_t)g.rgb[r - 20][3] << 24;
        case 23:
            return res1;
        case 24: case 25: case 26: case 27:
            return (uint32_t)g.mac[r - 24];
        case 28: case 29:
            return (uint32_t)(orgb_part(g.ir[1]) | orgb_part(g.ir[2]) << 5 | orgb_part(g.ir[3]) << 10);
        case 30:
            return (uint32_t)lzcs;
        default:
            return (uint32_t)lzcr;
    }
}

void psx_gte_mtc2(int r, unsigned long v)
{
    switch (r)
    {
        case 0: case 2: case 4:
            g.v[r / 2][0] = (int16_t)v;
            g.v[r / 2][1] = (int16_t)(v >> 16);
            break;
        case 1: case 3: case 5:
            g.v[r / 2][2] = (int16_t)v;
            break;
        case 6:
            g.rgbc[0] = (uint8_t)v;
            g.rgbc[1] = (uint8_t)(v >> 8);
            g.rgbc[2] = (uint8_t)(v >> 16);
            g.rgbc[3] = (uint8_t)(v >> 24);
            break;
        case 7:
            g.otz = (uint16_t)v;
            break;
        case 8: case 9: case 10: case 11:
            g.ir[r - 8] = (int16_t)v;
            break;
        case 12: case 13: case 14:
            g.sxy[r - 12][0] = (int16_t)v;
            g.sxy[r - 12][1] = (int16_t)(v >> 16);
            g.exact[r - 12].ok = 0;
            break;
        case 15:
            push_sxy((int16_t)v, (int16_t)(v >> 16));
            break;
        case 16: case 17: case 18: case 19:
            g.sz[r - 16] = (uint16_t)v;
            break;
        case 20: case 21: case 22:
            g.rgb[r - 20][0] = (uint8_t)v;
            g.rgb[r - 20][1] = (uint8_t)(v >> 8);
            g.rgb[r - 20][2] = (uint8_t)(v >> 16);
            g.rgb[r - 20][3] = (uint8_t)(v >> 24);
            break;
        case 23:
            res1 = v;
            break;
        case 24: case 25: case 26: case 27:
            g.mac[r - 24] = (int32_t)v;
            break;
        case 28:
            g.ir[1] = (v & 0x1F) << 7;
            g.ir[2] = ((v >> 5) & 0x1F) << 7;
            g.ir[3] = ((v >> 10) & 0x1F) << 7;
            break;
        case 29:
            break;
        case 30:
        {
            uint32_t x = (int32_t)v < 0 ? ~v : v;
            lzcs = (int32_t)v;
            lzcr = 0;
            while (lzcr < 32 && !(x & (0x80000000u >> lzcr)))
            {
                lzcr++;
            }
            break;
        }
        default:
            break;
    }
}

static uint32_t matrix_word(int16_t m[3][3], int i)
{
    const int16_t *e = &m[0][0];
    return i == 4 ? (uint32_t)(int32_t)e[8] : pack16(e[i * 2], e[i * 2 + 1]);
}

static void set_matrix_word(int16_t m[3][3], int i, uint32_t v)
{
    int16_t *e = &m[0][0];
    e[i * 2] = (int16_t)v;
    if (i < 4)
    {
        e[i * 2 + 1] = (int16_t)(v >> 16);
    }
}

unsigned long psx_gte_cfc2(int r)
{
    switch (r)
    {
        case 0: case 1: case 2: case 3: case 4:
            return matrix_word(g.rt, r);
        case 5: case 6: case 7:
            return (uint32_t)g.tr[r - 5];
        case 8: case 9: case 10: case 11: case 12:
            return matrix_word(g.llm, r - 8);
        case 13: case 14: case 15:
            return (uint32_t)g.bk[r - 13];
        case 16: case 17: case 18: case 19: case 20:
            return matrix_word(g.lcm, r - 16);
        case 21: case 22: case 23:
            return (uint32_t)g.fc[r - 21];
        case 24:
            return (uint32_t)g.ofx;
        case 25:
            return (uint32_t)g.ofy;
        case 26:
            return (uint32_t)(int32_t)(int16_t)g.h; /* read back sign-extended */
        case 27:
            return (uint32_t)(int32_t)g.dqa;
        case 28:
            return (uint32_t)g.dqb;
        case 29:
            return (uint32_t)(int32_t)g.zsf3;
        case 30:
            return (uint32_t)(int32_t)g.zsf4;
        default:
            return g.flag;
    }
}

void psx_gte_ctc2(int r, unsigned long v)
{
    switch (r)
    {
        case 0: case 1: case 2: case 3: case 4:
            set_matrix_word(g.rt, r, v);
            break;
        case 5: case 6: case 7:
            g.tr[r - 5] = (int32_t)v;
            break;
        case 8: case 9: case 10: case 11: case 12:
            set_matrix_word(g.llm, r - 8, v);
            break;
        case 13: case 14: case 15:
            g.bk[r - 13] = (int32_t)v;
            break;
        case 16: case 17: case 18: case 19: case 20:
            set_matrix_word(g.lcm, r - 16, v);
            break;
        case 21: case 22: case 23:
            g.fc[r - 21] = (int32_t)v;
            break;
        case 24:
            g.ofx = (int32_t)v;
            break;
        case 25:
            g.ofy = (int32_t)v;
            break;
        case 26:
            g.h = (uint16_t)v;
            break;
        case 27:
            g.dqa = (int16_t)v;
            break;
        case 28:
            g.dqb = (int32_t)v;
            break;
        case 29:
            g.zsf3 = (int16_t)v;
            break;
        case 30:
            g.zsf4 = (int16_t)v;
            break;
        default:
            g.flag = v & 0x7FFFF000;
            if (g.flag & 0x7F87E000)
            {
                g.flag |= 0x80000000;
            }
            break;
    }
}
