/*
 * libgpu.c: native libgpu. Ordering tables are walked here, primitives are
 * decoded into renderer calls (psx_internal.h, render_*), drawing and
 * display environments are kept here. The renderer only sees triangles,
 * rectangles, lines and VRAM transfers, so a hardware backend can replace
 * the software one without touching this file.
 */
#include <emmintrin.h>
#include <stdlib.h>
#include <string.h>

#include "libgpu.h"
#include "psx_internal.h"

/* ---- state ------------------------------------------------------------- */

static GpuState st;          /* current drawing state */
static int draw_ofs_x, draw_ofs_y;
static int tpage_bits;       /* last E1 / texture-page bits */
static DISPENV disp;
static int disp_on;

/* PutDispEnv switched the display: once the drawing the game does next is
 * done, the hardware thread shows the frame. A level switches to the frame
 * it finished and then draws into the other buffer; the front end switches
 * to the buffer it is about to draw (a PS1 finishes that within the blank),
 * so showing it at the switch itself would show it half drawn. */
static volatile int disp_switch_pending;
static double disp_switch_time;

/* The game finished drawing after a switch (DrawOTag), or waits for the
 * vertical blank (VSync), so it has drawn what it meant to: show it. */
void psx_gpu_frame_drawn(void)
{
    if (disp_switch_pending && !psx_drawing_behind())
    {
        disp_switch_pending = 0;
        psx_display_switched();
    }
}

/* Nonzero while the game is drawing the frame it just switched to; not
 * after 20 ms, as a switch with no drawing after it (movies) never ends. */
int psx_gpu_switch_drawing(void)
{
    return disp_switch_pending && psx_time() - disp_switch_time < 0.020;
}
static void (*drawsync_cb)(void);
static volatile int drawsync_pending;

void psx_gpu_reset(void)
{
    drawsync_cb = NULL;
    drawsync_pending = 0;
}

static void set_tpage(int t)
{
    tpage_bits = t;
    st.tpage_x = (t & 0xF) * 64;
    st.tpage_y = ((t >> 4) & 1) * 256 + (psx_wide_w ? ((t >> 11) & 1) * 512 : 0);
    st.abr = (t >> 5) & 3;
    st.tex_mode = (t >> 7) & 3;
    if (st.tex_mode == 3)
    {
        st.tex_mode = 2;
    }
    st.dither = (t >> 9) & 1 && psx_opt_dither;
}

static void set_clut(int c)
{
    st.clut_x = (c & 0x3F) * 16;
    st.clut_y = (c >> 6) & 0x1FF;
}

static void set_texwindow(uint32_t w)
{
    st.tw_mask_x = (w & 0x1F) * 8;
    st.tw_mask_y = ((w >> 5) & 0x1F) * 8;
    st.tw_off_x = ((w >> 10) & 0x1F) * 8;
    st.tw_off_y = ((w >> 15) & 0x1F) * 8;
}

/* ---- primitive decoding (GP0 command words) ------------------------------ */

static int16_t sx(uint32_t w)
{
    /* 11-bit signed coordinates */
    return (int16_t)((int32_t)(w << 21) >> 21);
}

static int16_t sy(uint32_t w)
{
    return (int16_t)((int32_t)((w >> 16) << 21) >> 21);
}

static void set_color(GpuVertex *v, uint32_t c)
{
    v->r = (uint8_t)c;
    v->g = (uint8_t)(c >> 8);
    v->b = (uint8_t)(c >> 16);
}

static void set_xy(GpuVertex *v, uint32_t w)
{
    v->x = sx(w) + draw_ofs_x;
    v->y = sy(w) + draw_ofs_y;
}

static void set_uv(GpuVertex *v, uint32_t w)
{
    v->u = (uint8_t)w;
    v->v = (uint8_t)(w >> 8);
}

/* Polygons wider than 1023 or taller than 511 pixels are not drawn. */
static int poly_ok(const GpuVertex *a, const GpuVertex *b, const GpuVertex *c)
{
    int minx = a->x, maxx = a->x, miny = a->y, maxy = a->y;

    if (b->x < minx) minx = b->x;
    if (b->x > maxx) maxx = b->x;
    if (c->x < minx) minx = c->x;
    if (c->x > maxx) maxx = c->x;
    if (b->y < miny) miny = b->y;
    if (b->y > maxy) maxy = b->y;
    if (c->y < miny) miny = c->y;
    if (c->y > maxy) maxy = c->y;
    return maxx - minx < 1024 && maxy - miny < 512;
}

/* ---- textures that move by themselves ---- */

/* The game moves them in VRAM, all of a step's rows at once. The pictures between two steps, which
 * only psx_show has, show them part of the way. */
#define SCROLLS 8
static PsxScroll scrolls[SCROLLS], scrolls_next[SCROLLS];
static int num_scrolls, num_scrolls_next;
static float scroll_at = 1;

void psx_scrolls(const PsxScroll *list, int count)
{
    num_scrolls_next = count < SCROLLS ? count : SCROLLS;
    memcpy(scrolls_next, list, num_scrolls_next * sizeof(*list));
}

void psx_scroll_at(float at)
{
    scroll_at = at;
}

static void set_scroll(GpuState *s, const GpuVertex *v, int n)
{
    int shift = s->tex_mode == 0 ? 2 : s->tex_mode == 1 ? 1 : 0;
    int u0 = v[0].u, u1 = v[0].u, v0 = v[0].v, v1 = v[0].v, i;

    for (i = 1; i < n; i++)
    {
        if (v[i].u < u0) u0 = v[i].u;
        if (v[i].u > u1) u1 = v[i].u;
        if (v[i].v < v0) v0 = v[i].v;
        if (v[i].v > v1) v1 = v[i].v;
    }
    for (i = 0; i < num_scrolls; i++)
    {
        const PsxScroll *r = &scrolls[i];

        if (s->tpage_x + (u0 >> shift) >= r->x && s->tpage_x + (u1 >> shift) < r->x + r->w &&
            s->tpage_y + v0 >= r->y && s->tpage_y + v1 < r->y + r->h && r->y >= s->tpage_y)
        {
            s->scroll_h = r->h;
            s->scroll_v = r->y - s->tpage_y;
            s->scroll_back = r->back;
            s->scroll_u = (r->x - s->tpage_x) * (1 << shift);
            s->scroll_w = r->w << shift;
            return;
        }
    }
}

static int cmd_polygon(const uint32_t *w)
{
    uint32_t op = w[0] >> 24;
    int gouraud = (op & 0x10) != 0;
    int quad = (op & 0x08) != 0;
    int textured = (op & 0x04) != 0;
    int n = quad ? 4 : 3;
    GpuVertex v[4];
    int i, k = 0, exact = 0, fixed;
    PsxExact at[4], e;
    GpuState s;

    memset(v, 0, sizeof(v));
    for (i = 0; i < n; i++)
    {
        if (i == 0 || gouraud)
        {
            set_color(&v[i], w[k++]);
        }
        else
        {
            v[i].r = v[0].r;
            v[i].g = v[0].g;
            v[i].b = v[0].b;
        }
        set_xy(&v[i], w[k]);
        if (psx_exact_load(&w[k], w[k], &e))
        {
            v[i].ex = e.x + draw_ofs_x;
            v[i].ey = e.y + draw_ofs_y;
            v[i].ez = e.z;
            at[i] = e;
            e.scale &= ~PSX_EXACT_FIXED;
            v[i].es = e.scale > PSX_EXACT_BEHIND ? -(float)(1 << (e.scale - PSX_EXACT_BEHIND - 1)) : e.scale > 0 ? (float)(1 << (e.scale - 1)) : 0;
            exact++;
        }
        k++;
        if (textured)
        {
            set_uv(&v[i], w[k]);
            if (i == 0)
            {
                set_clut(w[k] >> 16);
            }
            else if (i == 1)
            {
                set_tpage((tpage_bits & ~0x9FF) | ((w[k] >> 16) & 0x9FF));
            }
            k++;
        }
    }
    s = st;
    s.textured = textured;
    s.raw = textured && (op & 0x01);
    s.gouraud = gouraud;
    s.semi = (op & 0x02) != 0;
    if (!textured || !gouraud)
    {
        s.dither = s.dither && gouraud;
    }
    /* all of it exact or none of it: a mix would tear. The size limit is the
     * GPU's own, for corners the GTE cut to its range; exact ones are not. */
    s.exact = exact == n && psx_exact_draw;
    if (textured && num_scrolls && !s.tw_mask_x && !s.tw_mask_y)
    {
        set_scroll(&s, v, n);
    }
    if (psx_trace_on && psx_exact_draw)
    {
        trace_count(s.exact ? TR_EXACT : TR_ROUNDED, 1);
    }
    fixed = s.exact && (at[0].scale & PSX_EXACT_FIXED) && v[0].es > 0;
    if (s.exact || poly_ok(&v[0], &v[1], &v[2]))
    {
        if (fixed)
        {
            v[0].plane = v[1].plane = v[2].plane = (float)(psx_exact_plane(&at[0], &at[1], &at[2]) / v[0].es);
        }
        render_triangle(&s, &v[0], &v[1], &v[2]);
    }
    if (quad && (s.exact || poly_ok(&v[1], &v[2], &v[3])))
    {
        if (fixed)
        {
            v[1].plane = v[2].plane = v[3].plane = (float)(psx_exact_plane(&at[1], &at[2], &at[3]) / v[0].es);
        }
        render_triangle(&s, &v[1], &v[2], &v[3]);
    }
    return k;
}

static int cmd_line(const uint32_t *w, int avail)
{
    uint32_t op = w[0] >> 24;
    int gouraud = (op & 0x10) != 0;
    int poly = (op & 0x08) != 0;
    GpuVertex a, b;
    GpuState s = st;
    int k = 0;

    s.textured = 0;
    s.gouraud = gouraud;
    s.semi = (op & 0x02) != 0;
    memset(&a, 0, sizeof(a));
    set_color(&a, w[k++]);
    set_xy(&a, w[k++]);
    for (;;)
    {
        if (k >= avail)
        {
            break;
        }
        if (poly && (w[k] & 0xF000F000) == 0x50005000)
        {
            k++;
            break;
        }
        b = a;
        if (gouraud)
        {
            set_color(&b, w[k++]);
        }
        set_xy(&b, w[k++]);
        render_line(&s, &a, &b);
        a = b;
        if (!poly)
        {
            break;
        }
    }
    return k;
}

static int cmd_rect(const uint32_t *w)
{
    uint32_t op = w[0] >> 24;
    int textured = (op & 0x04) != 0;
    int size = (op >> 3) & 3;
    PsxExact e;
    GpuVertex c;
    GpuState s = st;
    int k = 0, wd, ht;

    memset(&c, 0, sizeof(c));
    set_color(&c, w[k++]);
    s.exact = psx_exact_load(&w[k], w[k], &e) && psx_exact_draw;
    if (s.exact)
    {
        c.ex = e.x + draw_ofs_x;
        c.ey = e.y + draw_ofs_y;
    }
    set_xy(&c, w[k++]);
    if (textured)
    {
        set_uv(&c, w[k]);
        set_clut(w[k] >> 16);
        s.clut_x = st.clut_x;
        s.clut_y = st.clut_y;
        k++;
    }
    switch (size)
    {
        case 0:
            wd = w[k] & 0x3FF;
            ht = (w[k] >> 16) & 0x1FF;
            k++;
            break;
        case 1:
            wd = ht = 1;
            break;
        case 2:
            wd = ht = 8;
            break;
        default:
            wd = ht = 16;
            break;
    }
    s.textured = textured;
    s.raw = textured && (op & 0x01);
    s.gouraud = 0;
    s.semi = (op & 0x02) != 0;
    s.dither = 0;
    render_rect(&s, c.x, c.y, wd, ht, &c);
    return k;
}

static void cmd_env(uint32_t w)
{
    switch (w >> 24)
    {
        case 0xE1:
            set_tpage(w & 0xFFF);
            break;
        case 0xE2:
            set_texwindow(w);
            break;
        case 0xE3:
            st.clip_x0 = w & 0x3FF;
            st.clip_y0 = (w >> 10) & psx_vram_ymask;
            break;
        case 0xE4:
            st.clip_x1 = w & 0x3FF;
            st.clip_y1 = (w >> 10) & psx_vram_ymask;
            break;
        case 0xE5:
            draw_ofs_x = (int32_t)(w << 21) >> 21;
            draw_ofs_y = (int32_t)((w >> 11) << 21) >> 21;
            break;
        case 0xE6:
            st.set_mask = w & 1;
            st.check_mask = (w >> 1) & 1;
            break;
    }
}

/* Runs `len` command words. */
static void run_commands(const uint32_t *w, int len)
{
    int i = 0;

    while (i < len)
    {
        uint32_t op = w[i] >> 24;

        if (op >= 0x20 && op < 0x40)
        {
            i += cmd_polygon(&w[i]);
        }
        else if (op >= 0x40 && op < 0x60)
        {
            i += cmd_line(&w[i], len - i);
        }
        else if (op >= 0x60 && op < 0x80)
        {
            i += cmd_rect(&w[i]);
        }
        else if (op == 0x02)
        {
            uint32_t c = w[i];
            int x = w[i + 1] & 0x3F0, y = (w[i + 1] >> 16) & 0x1FF;
            int wd = ((w[i + 2] & 0x3FF) + 15) & ~15, ht = (w[i + 2] >> 16) & 0x1FF;
            render_fill(x, y, wd, ht,
                        (uint16_t)(((c >> 3) & 0x1F) | (((c >> 11) & 0x1F) << 5) | (((c >> 19) & 0x1F) << 10)));
            i += 3;
        }
        else if (op == 0x80)
        {
            RECT r;
            r.x = w[i + 1] & 0x3FF;
            r.y = (w[i + 1] >> 16) & 0x1FF;
            r.w = w[i + 3] & 0xFFFF;
            r.h = w[i + 3] >> 16;
            MoveImage(&r, w[i + 2] & 0x3FF, (w[i + 2] >> 16) & 0x1FF);
            i += 4;
        }
        else if (op >= 0xE1 && op <= 0xE6)
        {
            cmd_env(w[i]);
            i++;
        }
        else
        {
            i++; /* nop, cache flush, unsupported */
        }
    }
}

/* ---- ordering tables ------------------------------------------------------- */

u_long *ClearOTag(u_long *ot, int n)
{
    int i;

    for (i = 0; i < n - 1; i++)
    {
        ot[i] = psx_link(&ot[i + 1]);
    }
    ot[n - 1] = PSX_PRIM_END;
    return ot;
}

u_long *ClearOTagR(u_long *ot, int n)
{
    int i;

    ot[0] = PSX_PRIM_END;
    for (i = 1; i < n; i++)
    {
        ot[i] = psx_link(&ot[i - 1]);
    }
    return ot;
}

#define LIST_AHEAD 8

void DrawPrim(void *p)
{
    P_TAG *t = (P_TAG *)p;

    psx_draw_finish();
    run_commands((const uint32_t *)p + 1, t->len);
}


void DrawOTag(u_long *p)
{
    P_TAG *t = (P_TAG *)p, *ahead = t;
    int guard = 0, near_by = 0; /* how far on `ahead` is */

    psx_draw_finish();
    if (psx_trace_on)
    {
        trace_frame();
    }
    render_list(1);
    while (t != NULL)
    {
        /* The list goes all over memory: what is some primitives further on is fetched while this one
         * is drawn. One ahead is too late for the exact corners. */
        while (ahead != NULL && near_by < LIST_AHEAD)
        {
            ahead = ahead->addr != PSX_PRIM_END ? (P_TAG *)nextPrim(ahead) : NULL;
            if (ahead != NULL)
            {
                _mm_prefetch((const char *)ahead, _MM_HINT_T0);
                _mm_prefetch((const char *)ahead + 60, _MM_HINT_T0);
                psx_exact_soon(ahead);
                near_by++;
            }
        }
        near_by--;
        if (t->len != 0)
        {
            run_commands((const uint32_t *)t + 1, t->len);
        }
        if (t->addr == PSX_PRIM_END)
        {
            break;
        }
        t = (P_TAG *)nextPrim(t);
        if (++guard > 0x100000)
        {
            psx_log("DrawOTag: runaway list\n");
            break;
        }
    }
    render_list(0);
    drawsync_pending = 1;
    psx_gpu_frame_drawn();
}

void DrawOTagEnv(u_long *p, DRAWENV *env)
{
    PutDrawEnv(env);
    DrawOTag(p);
}

/* ---- environments ------------------------------------------------------------ */

DRAWENV *SetDefDrawEnv(DRAWENV *env, int x, int y, int w, int h)
{
    memset(env, 0, sizeof(*env));
    env->clip.x = (short)x;
    env->clip.y = (short)y;
    env->clip.w = (short)w;
    env->clip.h = (short)h;
    env->ofs[0] = (short)x;
    env->ofs[1] = (short)y;
    env->tpage = GetTPage(0, 0, 640, 0);
    env->dtd = 1;
    env->dfe = 1;
    return env;
}

DISPENV *SetDefDispEnv(DISPENV *env, int x, int y, int w, int h)
{
    memset(env, 0, sizeof(*env));
    env->disp.x = (short)x;
    env->disp.y = (short)y;
    env->disp.w = (short)w;
    env->disp.h = (short)h;
    return env;
}

static DRAWENV cur_draw;

DRAWENV *PutDrawEnv(DRAWENV *env)
{
    psx_draw_finish();
    cur_draw = *env;
    st.clip_x0 = env->clip.x;
    st.clip_y0 = env->clip.y;
    st.clip_x1 = env->clip.x + env->clip.w - 1;
    st.clip_y1 = env->clip.y + env->clip.h - 1;
    if (st.clip_x1 > 1023) st.clip_x1 = 1023;
    if (st.clip_y1 > psx_vram_h - 1) st.clip_y1 = psx_vram_h - 1;
    draw_ofs_x = env->ofs[0];
    draw_ofs_y = env->ofs[1];
    set_tpage((env->tpage & 0x9FF) | (env->dtd ? 0x200 : 0) | (env->dfe ? 0x400 : 0));
    set_texwindow((uint32_t)((env->tw.w ? ((256 - env->tw.w) >> 3) & 0x1F : 0) |
                             ((env->tw.h ? ((256 - env->tw.h) >> 3) & 0x1F : 0) << 5) |
                             (((env->tw.x >> 3) & 0x1F) << 10) | (((env->tw.y >> 3) & 0x1F) << 15)));
    if (env->isbg)
    {
        render_fill(env->clip.x, env->clip.y, env->clip.w, env->clip.h,
                    (uint16_t)((env->r0 >> 3) | ((env->g0 >> 3) << 5) | ((env->b0 >> 3) << 10)));
    }
    return env;
}

DRAWENV *GetDrawEnv(DRAWENV *env)
{
    *env = cur_draw;
    return env;
}

DISPENV *PutDispEnv(DISPENV *env)
{
    psx_draw_finish();
    disp = *env;
    disp_switch_time = psx_time();
    disp_switch_pending = 1;
    if (!psx_behind_thread())
    {
        psx_exact_frame(); /* shown after the frame's drawing (DrawOTag) */
    }
    if (psx_trace_on)
    {
        psx_disp_time = psx_time();
    }
    return env;
}

DISPENV *GetDispEnv(DISPENV *env)
{
    *env = disp;
    return env;
}

void SetDispMask(int mask)
{
    disp_on = mask;
}

/* ---- display ------------------------------------------------------------------ */

/* Hardware thread, at each vertical blank. */
int psx_gpu_scanout(uint32_t *dst, int *w, int *h)
{
    DISPENV d = disp;
    int dw = d.disp.w, dh = d.disp.h;

    if (!disp_on || dw <= 0 || dh <= 0)
    {
        return 0;
    }
    if (dw > 1024) dw = 1024;
    if (dh > 512) dh = 512;
    render_scanout(dst, dw, d.disp.x, d.disp.y, dw, dh, d.isrgb24);
    *w = dw;
    *h = dh;
    return 1;
}

int psx_gpu_display(int *x, int *y, int *w, int *h, int *rgb24)
{
    DISPENV d = disp;

    if (!disp_on || d.disp.w <= 0 || d.disp.h <= 0)
    {
        return 0;
    }
    *x = d.disp.x & 1023;
    *y = d.disp.y & psx_vram_ymask;
    *w = d.disp.w > 1024 ? 1024 : d.disp.w;
    *h = d.disp.h > 512 ? 512 : d.disp.h;
    *rgb24 = d.isrgb24;
    return 1;
}

int psx_gpu_irq_pending(void)
{
    return drawsync_pending && drawsync_cb != NULL;
}

void psx_gpu_irq(void)
{
    if (drawsync_pending)
    {
        drawsync_pending = 0;
        if (drawsync_cb != NULL)
        {
            drawsync_cb();
        }
    }
}

/* ---- system -------------------------------------------------------------------- */

int ResetGraph(int mode)
{
    if (mode == 0 || mode == 3)
    {
        memset(&st, 0, sizeof(st));
        st.clip_x1 = 1023;
        st.clip_y1 = psx_vram_h - 1;
        draw_ofs_x = draw_ofs_y = 0;
    }
    drawsync_pending = 0;
    return 0;
}

int SetGraphDebug(int level)
{
    return 0;
}

int GetGraphDebug(void)
{
    return 0;
}

int SetGraphQueue(int mode)
{
    return 0;
}

u_long DrawSyncCallback(void (*func)())
{
    void (*old)(void) = drawsync_cb;
    drawsync_cb = (void (*)(void))func;
    return (u_long)old;
}

/* Drawing is synchronous here; mode 0 also runs a pending callback. */
int DrawSync(int mode)
{
    psx_safe_point();
    return 0;
}

/* ---- drawing while the game goes on (behind.c) ---------------------------------- */

static struct
{
    DRAWENV draw;
    DISPENV disp;
    u_long *ot;
} behind;

void psx_draw_behind(void)
{
    PutDrawEnv(&behind.draw);
    PutDispEnv(&behind.disp);
    DrawOTag(behind.ot);
    num_scrolls = 0;
}

void psx_move_behind(const short *r, int x, int y)
{
    MoveImage((RECT *)r, x, y);
}

void psx_show(void *draw, void *display, u_long *ot, int step)
{
    float at = step ? 1 : scroll_at;
    int i;

    psx_draw_finish();
    num_scrolls = num_scrolls_next;
    for (i = 0; i < num_scrolls; i++)
    {
        scrolls[i] = scrolls_next[i];
        scrolls[i].back += scrolls[i].moved * (1 - at);
    }
    if (step)
    {
        psx_exact_frame();
        for (i = 0; i < num_scrolls_next; i++)
        {
            scrolls_next[i].moved = 0; /* until the game moves them again: not while it is paused */
        }
    }
    behind.draw = *(DRAWENV *)draw;
    behind.disp = *(DISPENV *)display;
    behind.ot = ot;
    psx_behind_start();
}

/* ---- VRAM transfers ------------------------------------------------------------ */

int ClearImage(RECT *rect, u_char r, u_char g, u_char b)
{
    psx_draw_finish();
    render_fill(rect->x, rect->y, rect->w, rect->h, (uint16_t)((r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10)));
    drawsync_pending = 1;
    return 0;
}

int ClearImage2(RECT *rect, u_char r, u_char g, u_char b)
{
    return ClearImage(rect, r, g, b);
}

int LoadImage(RECT *rect, u_long *p)
{
    psx_draw_finish();
    if (rect->w > 0 && rect->h > 0)
    {
        render_load(rect->x & 1023, rect->y & psx_vram_ymask, rect->w, rect->h, (const uint16_t *)p);
    }
    drawsync_pending = 1;
    return 0;
}

int StoreImage(RECT *rect, u_long *p)
{
    psx_draw_finish();
    if (rect->w > 0 && rect->h > 0)
    {
        render_store(rect->x & 1023, rect->y & psx_vram_ymask, rect->w, rect->h, (uint16_t *)p);
    }
    drawsync_pending = 1;
    return 0;
}

int MoveImage(RECT *rect, int x, int y)
{
    if (psx_put_off(&rect->x, x, y))
    {
        return 0;
    }
    if (rect->w > 0 && rect->h > 0)
    {
        render_move(rect->x & 1023, rect->y & psx_vram_ymask, x & 1023, y & psx_vram_ymask, rect->w, rect->h);
    }
    drawsync_pending = 1;
    return 0;
}

/* ---- texture pages and CLUTs ----------------------------------------------------- */

u_short GetTPage(int tp, int abr, int x, int y)
{
    return (u_short)getTPage(tp, abr, x, y);
}

u_short GetClut(int x, int y)
{
    return (u_short)getClut(x, y);
}

u_short LoadTPage(u_long *pix, int tp, int abr, int x, int y, int w, int h)
{
    RECT r;

    r.x = (short)x;
    r.y = (short)y;
    r.w = (short)(tp == 0 ? w / 4 : tp == 1 ? w / 2 : w);
    r.h = (short)h;
    LoadImage(&r, pix);
    return GetTPage(tp, abr, x, y);
}

u_short LoadClut(u_long *clut, int x, int y)
{
    RECT r;

    r.x = (short)x;
    r.y = (short)y;
    r.w = 256;
    r.h = 1;
    LoadImage(&r, clut);
    return GetClut(x, y);
}

u_short LoadClut2(u_long *clut, int x, int y)
{
    RECT r;

    r.x = (short)x;
    r.y = (short)y;
    r.w = 16;
    r.h = 1;
    LoadImage(&r, clut);
    return GetClut(x, y);
}

/* ---- primitive helpers ------------------------------------------------------------ */

void SetDrawMode(DR_MODE *p, int dfe, int dtd, int tpage, RECT *tw)
{
    setlen(p, 2);
    p->code[0] = _get_mode(dfe, dtd, tpage);
    if (tw != NULL)
    {
        p->code[1] = 0xE2000000 | ((tw->w ? ((256 - tw->w) >> 3) & 0x1F : 0)) |
                     ((tw->h ? ((256 - tw->h) >> 3) & 0x1F : 0) << 5) | (((tw->x >> 3) & 0x1F) << 10) |
                     (((tw->y >> 3) & 0x1F) << 15);
    }
    else
    {
        p->code[1] = 0xE2000000;
    }
}

void SetDrawTPage(DR_TPAGE *p, int dfe, int dtd, int tpage)
{
    setlen(p, 1);
    p->code[0] = _get_mode(dfe, dtd, tpage);
}

/* Mask bit: pbc tests it before drawing, pbw sets it on what is drawn
 * (GP0 E6). */
void SetPriority(DR_PRIO *p, int pbc, int pbw)
{
    setlen(p, 2);
    p->code[0] = 0xE6000000 | (pbc ? 2 : 0) | (pbw != 0);
    p->code[1] = 0;
}

void SetDrawArea(DR_AREA *p, RECT *r)
{
    int x1 = r->x + r->w - 1, y1 = r->y + r->h - 1;

    setlen(p, 2);
    p->code[0] = 0xE3000000 | ((r->y & 0x3FF) << 10) | (r->x & 0x3FF);
    p->code[1] = 0xE4000000 | ((y1 & 0x3FF) << 10) | (x1 & 0x3FF);
}

void SetDrawOffset(DR_OFFSET *p, u_short *ofs)
{
    setlen(p, 2);
    p->code[0] = 0xE5000000 | ((ofs[1] & 0x7FF) << 11) | (ofs[0] & 0x7FF);
    p->code[1] = 0;
}

void SetTexWindow(DR_TWIN *p, RECT *tw)
{
    setlen(p, 2);
    p->code[0] = 0xE2000000 | ((tw->w ? ((256 - tw->w) >> 3) & 0x1F : 0)) |
                 ((tw->h ? ((256 - tw->h) >> 3) & 0x1F : 0) << 5) | (((tw->x >> 3) & 0x1F) << 10) |
                 (((tw->y >> 3) & 0x1F) << 15);
    p->code[1] = 0;
}

void SetDrawMove(DR_MOVE *p, RECT *rect, int x, int y)
{
    setlen(p, 5);
    p->code[0] = 0x01000000;
    p->code[1] = 0x80000000;
    p->code[2] = ((u_long)rect->y << 16) | (rect->x & 0xFFFF);
    p->code[3] = ((u_long)y << 16) | (x & 0xFFFF);
    p->code[4] = ((u_long)rect->h << 16) | (rect->w & 0xFFFF);
}

void SetPolyF3(POLY_F3 *p) { setPolyF3(p); }
void SetPolyFT3(POLY_FT3 *p) { setPolyFT3(p); }
void SetPolyG3(POLY_G3 *p) { setPolyG3(p); }
void SetPolyGT3(POLY_GT3 *p) { setPolyGT3(p); }
void SetPolyF4(POLY_F4 *p) { setPolyF4(p); }
void SetPolyFT4(POLY_FT4 *p) { setPolyFT4(p); }
void SetPolyG4(POLY_G4 *p) { setPolyG4(p); }
void SetPolyGT4(POLY_GT4 *p) { setPolyGT4(p); }
void SetSprt(SPRT *p) { setSprt(p); }
void SetSprt8(SPRT_8 *p) { setSprt8(p); }
void SetSprt16(SPRT_16 *p) { setSprt16(p); }
void SetTile(TILE *p) { setTile(p); }
void SetTile1(TILE_1 *p) { setTile1(p); }
void SetTile8(TILE_8 *p) { setTile8(p); }
void SetTile16(TILE_16 *p) { setTile16(p); }
void SetLineF2(LINE_F2 *p) { setLineF2(p); }
void SetLineG2(LINE_G2 *p) { setLineG2(p); }
void SetSemiTrans(void *p, int abe) { setSemiTrans(p, abe); }
void SetShadeTex(void *p, int tge) { setShadeTex(p, tge); }
void AddPrim(void *ot, void *p) { addPrim(ot, p); }
void TermPrim(void *p) { termPrim(p); }
void *NextPrim(void *p) { return nextPrim(p); }
int IsEndPrim(void *p) { return isendprim(p); }

/* ---- TIM ------------------------------------------------------------------------- */

static u_long *tim_next;

int OpenTIM(u_long *addr)
{
    tim_next = addr;
    return 0;
}

TIM_IMAGE *ReadTIM(TIM_IMAGE *t)
{
    u_long *p = tim_next;

    if (p == NULL || p[0] != 0x10)
    {
        return NULL;
    }
    t->mode = p[1];
    p += 2;
    if (t->mode & 8)
    {
        t->crect = (RECT *)(p + 1);
        t->caddr = p + 3;
        p += p[0] / 4;
    }
    else
    {
        t->crect = NULL;
        t->caddr = NULL;
    }
    t->prect = (RECT *)(p + 1);
    t->paddr = p + 3;
    p += p[0] / 4;
    tim_next = p;
    return t;
}

/* The debug font: the game never prints with it. */
u_long *FntFlush(int id)
{
    return NULL;
}
