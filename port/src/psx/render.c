/*
 * render.c: picks the renderer backend - render_soft.c, or render_d3d11.c
 * when the hardware renderer is chosen and Direct3D 11 starts - and passes
 * the renderer interface (psx_internal.h) on to it.
 */
#include "psx_internal.h"

static int hw;

int render_init(int hardware, int scale)
{
    soft_init();
    hw = hardware && d3d_init(scale);
    if (hardware && !hw)
    {
        psx_log("renderer: Direct3D 11 did not start; using software\n");
    }
    return hw;
}

int render_is_hardware(void)
{
    return hw;
}

void render_list(int on)
{
    if (hw)
    {
        d3d_list(on);
    }
}

void render_fill(int x, int y, int w, int h, uint16_t color)
{
    if (psx_trace_on)
        trace_count(TR_FILL, 1);
    if (hw)
        d3d_fill(x, y, w, h, color);
    else
        soft_fill(x, y, w, h, color);
}

void render_triangle(const GpuState *st, const GpuVertex *v0, const GpuVertex *v1, const GpuVertex *v2)
{
    if (psx_trace_on)
        trace_count(TR_TRI, 1);
    if (hw)
        d3d_triangle(st, v0, v1, v2);
    else
        soft_triangle(st, v0, v1, v2);
}

void render_rect(const GpuState *st, int x, int y, int w, int h, const GpuVertex *c)
{
    if (psx_trace_on)
        trace_count(TR_RECT, 1);
    if (hw)
        d3d_rect(st, x, y, w, h, c);
    else
        soft_rect(st, x, y, w, h, c);
}

void render_line(const GpuState *st, const GpuVertex *v0, const GpuVertex *v1)
{
    if (psx_trace_on)
        trace_count(TR_LINE, 1);
    if (hw)
        d3d_line(st, v0, v1);
    else
        soft_line(st, v0, v1);
}

void render_load(int x, int y, int w, int h, const uint16_t *src)
{
    if (psx_trace_on)
        trace_count(TR_LOAD, 1);
    if (hw)
        d3d_load(x, y, w, h, src);
    else
        soft_load(x, y, w, h, src);
}

void render_store(int x, int y, int w, int h, uint16_t *dst)
{
    double t0 = psx_trace_on ? psx_time() : 0;

    if (hw)
        d3d_store(x, y, w, h, dst);
    else
        soft_store(x, y, w, h, dst);
    if (psx_trace_on)
        trace_add(TR_STORE, psx_time() - t0);
}

void render_move(int sx, int sy, int dx, int dy, int w, int h)
{
    if (psx_trace_on)
        trace_count(TR_MOVE, 1);
    if (hw)
        d3d_move(sx, sy, dx, dy, w, h);
    else
        soft_move(sx, sy, dx, dy, w, h);
}

void render_scanout(uint32_t *dst, int dst_pitch, int x, int y, int w, int h, int rgb24)
{
    double t0 = psx_trace_on ? psx_time() : 0;

    if (hw)
        d3d_scanout(dst, dst_pitch, x, y, w, h, rgb24);
    else
        soft_scanout(dst, dst_pitch, x, y, w, h, rgb24);
    if (psx_trace_on)
        trace_add(TR_SCANOUT, psx_time() - t0);
}

void render_present(void *hwnd, int on, int x, int y, int w, int h, int rgb24)
{
    if (hw)
        d3d_present(hwnd, on, x, y, w, h, rgb24);
}
