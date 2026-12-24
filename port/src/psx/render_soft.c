/*
 * render_soft.c: software renderer into a 15-bit VRAM: the PS1's
 * 1024x512, with more lines below it for Hor+.
 *
 * One backend of the renderer interface in psx_internal.h (render.c picks
 * it, or render_d3d11.c): it follows the PS1's drawing rules (texture pages
 * and CLUTs, modulation, semi-transparency modes, mask bit, top-left fill
 * convention) exactly, at the PS1's own resolution.
 */
#include <stdlib.h>
#include <string.h>

#include "psx_internal.h"

static uint16_t vram[1024 * VRAM_MAX_H];

void soft_init(void)
{
    memset(vram, 0, sizeof(vram));
}

void soft_fill(int x, int y, int w, int h, uint16_t color)
{
    int i, j;

    for (j = 0; j < h; j++)
    {
        uint16_t *row = &vram[((y + j) & psx_vram_ymask) * 1024];
        for (i = 0; i < w; i++)
        {
            row[(x + i) & 1023] = color;
        }
    }
}

/* ---- pixel pipeline --------------------------------------------------- */

/* Texel at (u, v) of the current page, 0 when transparent. */
static uint16_t fetch(const GpuState *s, int u, int v)
{
    u &= 0xFF;
    v &= 0xFF;
    if (s->scroll_h)
    {
        v = s->scroll_v + (v - s->scroll_v - (int)(s->scroll_back + 0.5f) + 2 * s->scroll_h) % s->scroll_h;
    }
    if (s->tw_mask_x)
    {
        u = (u & ~s->tw_mask_x) | (s->tw_off_x & s->tw_mask_x);
    }
    if (s->tw_mask_y)
    {
        v = (v & ~s->tw_mask_y) | (s->tw_off_y & s->tw_mask_y);
    }
    switch (s->tex_mode)
    {
        case 0:
        {
            uint16_t w = vram[((s->tpage_y + v) & psx_vram_ymask) * 1024 + ((s->tpage_x + (u >> 2)) & 1023)];
            int idx = (w >> ((u & 3) * 4)) & 0xF;
            return vram[s->clut_y * 1024 + ((s->clut_x + idx) & 1023)];
        }
        case 1:
        {
            uint16_t w = vram[((s->tpage_y + v) & psx_vram_ymask) * 1024 + ((s->tpage_x + (u >> 1)) & 1023)];
            int idx = (w >> ((u & 1) * 8)) & 0xFF;
            return vram[s->clut_y * 1024 + ((s->clut_x + idx) & 1023)];
        }
        default:
            return vram[((s->tpage_y + v) & psx_vram_ymask) * 1024 + ((s->tpage_x + u) & 1023)];
    }
}

static const int dither_table[4][4] = {
    {-4, 0, -3, 1},
    {2, -2, 3, -1},
    {-3, 1, -4, 0},
    {3, -1, 2, -2},
};

static int clamp255(int v)
{
    return v < 0 ? 0 : v > 255 ? 255 : v;
}

/* Writes one pixel: texture/colour combine, blending, mask. r/g/b are 8-bit
 * vertex colours, u/v texture coordinates. */
static void plot(const GpuState *s, int x, int y, int r, int g, int b, int u, int v)
{
    uint16_t *dst = &vram[y * 1024 + x];
    uint16_t out;
    int semi = s->semi;
    int fr, fg, fb;

    if (s->check_mask && (*dst & 0x8000))
    {
        return;
    }
    if (s->textured)
    {
        uint16_t t = fetch(s, u, v);
        if (t == 0)
        {
            return;
        }
        semi = semi && (t & 0x8000);
        fr = (t & 0x1F) << 3;
        fg = ((t >> 5) & 0x1F) << 3;
        fb = ((t >> 10) & 0x1F) << 3;
        if (!s->raw)
        {
            fr = fr * r >> 7;
            fg = fg * g >> 7;
            fb = fb * b >> 7;
        }
        out = t & 0x8000;
    }
    else
    {
        fr = r;
        fg = g;
        fb = b;
        out = 0;
    }
    if (s->dither)
    {
        int d = dither_table[y & 3][x & 3];
        fr += d;
        fg += d;
        fb += d;
    }
    fr = clamp255(fr) >> 3;
    fg = clamp255(fg) >> 3;
    fb = clamp255(fb) >> 3;
    if (semi)
    {
        int br = *dst & 0x1F, bg = (*dst >> 5) & 0x1F, bb = (*dst >> 10) & 0x1F;
        switch (s->abr)
        {
            case 0:
                fr = (br + fr) >> 1;
                fg = (bg + fg) >> 1;
                fb = (bb + fb) >> 1;
                break;
            case 1:
                fr = br + fr;
                fg = bg + fg;
                fb = bb + fb;
                break;
            case 2:
                fr = br - fr;
                fg = bg - fg;
                fb = bb - fb;
                break;
            default:
                fr = br + (fr >> 2);
                fg = bg + (fg >> 2);
                fb = bb + (fb >> 2);
                break;
        }
        fr = fr < 0 ? 0 : fr > 31 ? 31 : fr;
        fg = fg < 0 ? 0 : fg > 31 ? 31 : fg;
        fb = fb < 0 ? 0 : fb > 31 ? 31 : fb;
    }
    out |= (uint16_t)(fr | (fg << 5) | (fb << 10));
    if (s->set_mask)
    {
        out |= 0x8000;
    }
    *dst = out;
}

/* ---- triangles ------------------------------------------------------------- */

static int64_t edge(int ax, int ay, int bx, int by, int px, int py)
{
    return (int64_t)(bx - ax) * (py - ay) - (int64_t)(by - ay) * (px - ax);
}

/* Top-left rule: pixels on a right or bottom edge are left out. With the
 * winding render_triangle gives (positive edge(), y down), a top edge runs
 * towards +x and a left edge runs up. */
static int is_top_left(int ax, int ay, int bx, int by)
{
    return (ay == by && bx > ax) || (by < ay);
}

void soft_triangle(const GpuState *s, const GpuVertex *v0, const GpuVertex *v1, const GpuVertex *v2)
{
    const GpuVertex *a = v0, *b = v1, *c = v2;
    int64_t area = edge(a->x, a->y, b->x, b->y, c->x, c->y);
    int minx, maxx, miny, maxy, x, y;
    int bias0, bias1, bias2;

    if (area == 0)
    {
        return;
    }
    if (area < 0)
    {
        const GpuVertex *t = b;
        b = c;
        c = t;
        area = -area;
    }
    minx = a->x < b->x ? a->x : b->x;
    minx = c->x < minx ? c->x : minx;
    maxx = a->x > b->x ? a->x : b->x;
    maxx = c->x > maxx ? c->x : maxx;
    miny = a->y < b->y ? a->y : b->y;
    miny = c->y < miny ? c->y : miny;
    maxy = a->y > b->y ? a->y : b->y;
    maxy = c->y > maxy ? c->y : maxy;
    if (minx < s->clip_x0) minx = s->clip_x0;
    if (miny < s->clip_y0) miny = s->clip_y0;
    if (maxx > s->clip_x1) maxx = s->clip_x1;
    if (maxy > s->clip_y1) maxy = s->clip_y1;
    if (minx > maxx || miny > maxy)
    {
        return;
    }
    /* with b and c swapped the winding is counter-clockwise in screen space
     * (y down); the bias excludes right/bottom edges */
    bias0 = is_top_left(b->x, b->y, c->x, c->y) ? 0 : -1;
    bias1 = is_top_left(c->x, c->y, a->x, a->y) ? 0 : -1;
    bias2 = is_top_left(a->x, a->y, b->x, b->y) ? 0 : -1;
    for (y = miny; y <= maxy; y++)
    {
        for (x = minx; x <= maxx; x++)
        {
            int64_t w0 = edge(b->x, b->y, c->x, c->y, x, y);
            int64_t w1 = edge(c->x, c->y, a->x, a->y, x, y);
            int64_t w2 = edge(a->x, a->y, b->x, b->y, x, y);
            int r, g, bl, u = 0, v = 0;

            if (w0 + bias0 < 0 || w1 + bias1 < 0 || w2 + bias2 < 0)
            {
                continue;
            }
            /* The weights are exact integers summing to area: interpolate in
             * integers, so a pixel on an edge gets that edge's value exactly
             * (in floating point a v of 128 came out as 127.99..., one texel
             * row above the image). */
            if (s->gouraud)
            {
                r = (int)((a->r * w0 + b->r * w1 + c->r * w2) / area);
                g = (int)((a->g * w0 + b->g * w1 + c->g * w2) / area);
                bl = (int)((a->b * w0 + b->b * w1 + c->b * w2) / area);
            }
            else
            {
                r = v0->r;
                g = v0->g;
                bl = v0->b;
            }
            if (s->textured)
            {
                u = (int)((a->u * w0 + b->u * w1 + c->u * w2) / area);
                v = (int)((a->v * w0 + b->v * w1 + c->v * w2) / area);
            }
            plot(s, x, y, r, g, bl, u, v);
        }
    }
}

/* ---- rectangles ---------------------------------------------------------------- */

void soft_rect(const GpuState *s, int x, int y, int w, int h, const GpuVertex *c)
{
    int i, j;

    for (j = 0; j < h; j++)
    {
        int py = y + j;
        if (py < s->clip_y0 || py > s->clip_y1)
        {
            continue;
        }
        for (i = 0; i < w; i++)
        {
            int px = x + i;
            if (px < s->clip_x0 || px > s->clip_x1)
            {
                continue;
            }
            plot(s, px, py, c->r, c->g, c->b, c->u + i, c->v + j);
        }
    }
}

/* ---- lines ----------------------------------------------------------------------- */

void soft_line(const GpuState *s, const GpuVertex *a, const GpuVertex *b)
{
    int dx = abs(b->x - a->x), dy = abs(b->y - a->y);
    int n = dx > dy ? dx : dy;
    int i;

    if (dx >= 1024 || dy >= 512)
    {
        return;
    }
    for (i = 0; i <= n; i++)
    {
        int x = n ? a->x + (b->x - a->x) * i / n : a->x;
        int y = n ? a->y + (b->y - a->y) * i / n : a->y;
        int r = a->r, g = a->g, bl = a->b;
        if (s->gouraud && n)
        {
            r = a->r + (b->r - a->r) * i / n;
            g = a->g + (b->g - a->g) * i / n;
            bl = a->b + (b->b - a->b) * i / n;
        }
        if (x >= s->clip_x0 && x <= s->clip_x1 && y >= s->clip_y0 && y <= s->clip_y1)
        {
            plot(s, x, y, r, g, bl, 0, 0);
        }
    }
}

/* ---- scan-out ----------------------------------------------------------------------- */

void render_convert(const uint16_t *src, uint32_t *dst, int dst_pitch, int x, int y, int w, int h, int rgb24)
{
    int i, j;

    for (j = 0; j < h; j++)
    {
        const uint16_t *row = &src[((y + j) & psx_vram_ymask) * 1024];
        uint32_t *out = &dst[j * dst_pitch];
        if (rgb24)
        {
            /* 24-bit mode: three bytes per pixel packed into the halfwords */
            const uint8_t *bytes = (const uint8_t *)row;
            for (i = 0; i < w; i++)
            {
                int o = x * 2 + i * 3;
                uint8_t r = bytes[o % 2048], g = bytes[(o + 1) % 2048], b = bytes[(o + 2) % 2048];
                out[i] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
            }
        }
        else
        {
            for (i = 0; i < w; i++)
            {
                uint16_t p = row[(x + i) & 1023];
                uint32_t r = (p & 0x1F) << 3, g = ((p >> 5) & 0x1F) << 3, b = ((p >> 10) & 0x1F) << 3;
                out[i] = (r << 16) | (g << 8) | b | ((r >> 5) << 16) | ((g >> 5) << 8) | (b >> 5);
            }
        }
    }
}

void soft_scanout(uint32_t *dst, int dst_pitch, int x, int y, int w, int h, int rgb24)
{
    render_convert(vram, dst, dst_pitch, x, y, w, h, rgb24);
}

/* ---- transfers ---------------------------------------------------------------------- */

void soft_load(int x, int y, int w, int h, const uint16_t *src)
{
    int i, j;

    for (j = 0; j < h; j++)
    {
        for (i = 0; i < w; i++)
        {
            vram[((y + j) & psx_vram_ymask) * 1024 + ((x + i) & 1023)] = *src++;
        }
    }
}

void soft_store(int x, int y, int w, int h, uint16_t *dst)
{
    int i, j;

    for (j = 0; j < h; j++)
    {
        for (i = 0; i < w; i++)
        {
            *dst++ = vram[((y + j) & psx_vram_ymask) * 1024 + ((x + i) & 1023)];
        }
    }
}

void soft_move(int sx, int sy, int dx, int dy, int w, int h)
{
    uint16_t *tmp = (uint16_t *)malloc((size_t)w * h * 2);

    if (tmp == NULL)
    {
        return;
    }
    soft_store(sx, sy, w, h, tmp);
    soft_load(dx, dy, w, h, tmp);
    free(tmp);
}
