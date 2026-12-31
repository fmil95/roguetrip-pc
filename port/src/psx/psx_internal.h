/*
 * psx_internal.h: shared state of the PC platform layer (psx.dll).
 *
 * Threads:
 *  - the game thread runs the overlay (the PS1 CPU's main program);
 *  - the hardware thread owns the window, the 60 Hz clock, presentation and
 *    input, and delivers "interrupts": the callbacks the PS1 ran from
 *    interrupt handlers (VSync, CD, DrawSync, MDEC).
 * An interrupt is delivered only while the game thread is parked in a
 * library wait, or after suspending it at a point where its instruction
 * pointer is inside the overlay's own code (never inside psx.dll or the C
 * runtime), and never inside EnterCriticalSection/ExitCriticalSection. That
 * is the PS1 model: interrupts preempt the game code, not the BIOS.
 */
#ifndef PSX_INTERNAL_H
#define PSX_INTERNAL_H

#include "psxpc.h"
#include <stdint.h>
#include <sys/types.h>
#include "psxapi.h"

/* ---- platform.c ------------------------------------------------------ */

/* Vertical blanks delivered since start. */
extern volatile uint32_t psx_vblank_count;
/* Seconds since start (high-resolution clock). */
double psx_time(void);
void psx_gpu_frame_drawn(void); /* libgpu.c: drawing after a switch is done */
int psx_gpu_switch_drawing(void); /* libgpu.c: the game is drawing the frame it switched to */
void psx_display_switched(void);

/* vsync.c: the monitor's vertical blanks (set `wake` at each one taken). */
void vsync_start(void *window, void *wake);
int vsync_ticking(void);   /* the monitor's blanks can clock the game's */
int vsync_take_tick(void); /* a blank came since the last call */ /* platform.c: PutDispEnv switched the display */

/* shot.c: screenshots (F12) */
void psx_shot_ask(void);
int psx_shot_asked(void); /* the next picture shown is wanted */
void psx_shot_take(const void *pixels, int pitch, int w, int h); /* XRGB, copied; pitch in bytes */
void psx_shot_finish(void); /* waits for what is being written, before the end */

/* trace.c: the performance tracer (trace=1) */
enum { TR_FRAME, TR_WAIT, TR_TRI, TR_RECT, TR_LINE, TR_FILL, TR_LOAD, TR_MOVE, TR_STORE, TR_SCANOUT, TR_PRESENT, TR_LATE, TR_SHOW, TR_EXACT, TR_ROUNDED, TR_COUNT };
typedef struct
{
    int n[TR_COUNT];
    double t[TR_COUNT], max[TR_COUNT];
} TraceCounts;
extern int psx_trace_on;
void trace_init(void);
void trace_add(int what, double secs);
void trace_count(int what, int n);
void trace_frame(void);
extern volatile double psx_disp_time; /* when PutDispEnv last switched the display, for trace=1 */
int trace_vblank(void);
/* Game thread: gives a pending interrupt the chance to run (non-blocking
 * library polls call this). */
void psx_safe_point(void);
/* Game thread: parks until cond(arg) is true, letting interrupts run. */
void psx_park_until(int (*cond)(void *), void *arg);
/* Any thread: an interrupt source has something to deliver. */
void psx_irq_raise(void);
PSXAPI void psx_log(const char *fmt, ...);
const char *psx_disc_path(void);
const char *psx_base_dir(void);

/* Interrupt sources: each has a "pending" test and a delivery function,
 * called on the hardware thread while the game is stopped. */
int psx_cd_irq_pending(void);
void psx_cd_irq(void);
int psx_gpu_irq_pending(void);
void psx_gpu_irq(void);
int psx_mdec_irq_pending(void);
void psx_mdec_irq(void);

void psx_etc_vblank(void); /* runs the VSync callbacks */
void psx_pad_vblank(void); /* fills the InitPAD buffers */
void psx_snd_vblank(void); /* sequencer tick */

/* nullread.c: tolerates accesses through null pointers by code in lo..hi */
void psx_null_reads_init(uintptr_t lo, uintptr_t hi);

/* Back to the state at start. */
void psx_etc_reset(void);
void psx_cd_reset(void);
void psx_gpu_reset(void);
void psx_mdec_reset(void);
void psx_snd_reset(void); /* closes every sequence and bank */

/* ---- render (render.c picks render_soft.c or render_d3d11.c) ---------- */
/* The renderer receives decoded GPU work in VRAM coordinates; everything
 * above it (primitive decoding, environments, ordering tables) is shared by
 * every backend. */
typedef struct
{
    int x, y;
    uint8_t r, g, b;
    uint8_t u, v;
    float ex, ey, ez; /* exact position and depth, when GpuState.exact */
    float es;         /* what of the depth is a unit of the level's, 0: nothing hides it, or negative: whatever is nearer does */
    float plane;      /* how far the camera is from the polygon's plane, in units, or 0: what is only a little behind can be on top */
} GpuVertex;

typedef struct
{
    int clip_x0, clip_y0, clip_x1, clip_y1; /* draw area, inclusive */
    int textured;  /* sample the texture page */
    int raw;       /* textured without colour modulation */
    int gouraud;   /* per-vertex colours */
    int semi;      /* semi-transparent */
    int abr;       /* blending mode 0..3 */
    int tpage_x, tpage_y, tex_mode; /* tex_mode: 0 4-bit, 1 8-bit, 2 15-bit */
    int clut_x, clut_y;
    int tw_mask_x, tw_mask_y, tw_off_x, tw_off_y; /* texture window, in pixels */
    int dither;
    int set_mask, check_mask;
    int exact; /* polygons and rectangles: the vertices have their exact position */
    int scroll_h, scroll_v; /* polygons: the texture goes round in this many rows of the page (0: it does not), from this one */
    float scroll_back;      /* and is drawn this many rows back */
    int scroll_u, scroll_w; /* its columns there, in texels */
} GpuState;

/* hardware: try the Direct3D 11 backend, drawing VRAM at `scale` times its
 * size; falls back to software. Returns 1 when the hardware backend runs. */
int render_init(int hardware, int scale);

/* Hor+ (display=horplus): the 3D view is psx_wide_w pixels wide instead of
 * 320, and its two buffers are in lines added below the PS1's 512 of VRAM
 * (platform.c). 0: off, and VRAM is the PS1's. */
extern int psx_wide_w;
extern int psx_vram_h;     /* lines of VRAM: 512, or more for the wide buffers */
extern int psx_vram_ymask; /* what a line number wraps at: 511 or 1023 */
#define VRAM_MAX_H 1024

/* roguetrip.ini video options (platform.c) */
extern int psx_opt_pillarbox; /* pillarbox=: 1 keeps 4:3 with bars, 0 stretches to the window */
extern int psx_opt_dither;    /* dither=: 0 turns off the PS1's dithering of shaded polygons */
extern int psx_opt_bilinear;  /* scaling=: 1 (bilinear) smooths the picture as it is scaled to the window */
extern int psx_opt_filter;    /* filter=: 1 (bilinear) smooths textures (hardware renderer) */
double psx_exact_plane(const PsxExact *a, const PsxExact *b, const PsxExact *c); /* gte.c */
extern int psx_exact_on;      /* the exact positions of vertices are kept, with their depth (exact.c) */
extern int psx_fps60;         /* fps_limit=60: pictures between the game's steps (tween.cpp) */
extern int psx_exact_draw;    /* stable_geometry=: 1 draws polygons from them */
void psx_exact_init(const void *base, uint32_t size);
void psx_exact_frame(void);
void psx_exact_soon(const void *p); /* the packet there is to be decoded next */
void psx_quit(void); /* closes the game */
extern int psx_opt_antialias; /* antialias=: 0, 2, 4 or 8 samples a pixel (hardware renderer) */
extern int psx_opt_vsync;     /* vsync=: 1 waits for the monitor's refresh (hardware renderer) */
/* Where in a window of cw x ch a frame of w x h goes (platform.c). */
void psx_fit(int cw, int ch, int w, int h, int *vx, int *vy, int *vw, int *vh);
int render_is_hardware(void);
void render_list(int on); /* around the drawing of a list of primitives */
void render_fill(int x, int y, int w, int h, uint16_t color);
void render_triangle(const GpuState *st, const GpuVertex *v0, const GpuVertex *v1, const GpuVertex *v2);
void render_rect(const GpuState *st, int x, int y, int w, int h, const GpuVertex *c);
void render_line(const GpuState *st, const GpuVertex *v0, const GpuVertex *v1);
/* VRAM transfers (LoadImage, StoreImage, MoveImage); coordinates wrap */
void render_load(int x, int y, int w, int h, const uint16_t *src);
void render_store(int x, int y, int w, int h, uint16_t *dst);
void render_move(int sx, int sy, int dx, int dy, int w, int h);
/* Converts the display area to 32-bit XRGB (the software window, frame dumps). */
void render_scanout(uint32_t *dst, int dst_pitch, int x, int y, int w, int h, int rgb24);
/* Hardware backend: shows the display area (`on` 0: black) in the window. */
void render_present(void *hwnd, int on, int x, int y, int w, int h, int rgb24);

/* the backends behind render.c */
void soft_init(void);
void soft_fill(int x, int y, int w, int h, uint16_t color);
void soft_triangle(const GpuState *st, const GpuVertex *v0, const GpuVertex *v1, const GpuVertex *v2);
void soft_rect(const GpuState *st, int x, int y, int w, int h, const GpuVertex *c);
void soft_line(const GpuState *st, const GpuVertex *v0, const GpuVertex *v1);
void soft_load(int x, int y, int w, int h, const uint16_t *src);
void soft_store(int x, int y, int w, int h, uint16_t *dst);
void soft_move(int sx, int sy, int dx, int dy, int w, int h);
void soft_scanout(uint32_t *dst, int dst_pitch, int x, int y, int w, int h, int rgb24);
/* converts from any 15-bit VRAM image 1024 wide, as soft_scanout does */
void render_convert(const uint16_t *vram, uint32_t *dst, int dst_pitch, int x, int y, int w, int h, int rgb24);

int d3d_init(int scale);
void d3d_list(int on); /* the game thread draws a list of primitives */
void d3d_fill(int x, int y, int w, int h, uint16_t color);
void d3d_triangle(const GpuState *st, const GpuVertex *v0, const GpuVertex *v1, const GpuVertex *v2);
void d3d_rect(const GpuState *st, int x, int y, int w, int h, const GpuVertex *c);
void d3d_line(const GpuState *st, const GpuVertex *v0, const GpuVertex *v1);
void d3d_load(int x, int y, int w, int h, const uint16_t *src);
void d3d_store(int x, int y, int w, int h, uint16_t *dst);
void d3d_move(int sx, int sy, int dx, int dy, int w, int h);
void d3d_scanout(uint32_t *dst, int dst_pitch, int x, int y, int w, int h, int rgb24);
void d3d_present(void *hwnd, int on, int x, int y, int w, int h, int rgb24);

/* ---- libgpu.c: what the window shows ----------------------------------- */
/* Fills `dst` (up to 1024x512) with the displayed area; returns 0 when the
 * display is off. */
/* behind.c: a picture drawn on its own thread */
void psx_behind_start(void);
int psx_behind_thread(void);  /* is this it? */
int psx_drawing_behind(void); /* is it drawing, for any other thread? */
int psx_put_off(const short *r, int x, int y); /* a MoveImage for after the picture; 0: now */
void psx_draw_behind(void);   /* libgpu.c: what it does */
void psx_move_behind(const short *r, int x, int y);
int psx_gpu_scanout(uint32_t *dst, int *w, int *h);
/* The display area in VRAM; returns 0 when the display is off. */
int psx_gpu_display(int *x, int *y, int *w, int *h, int *rgb24);

/* ---- audio_out.c: starts the sound output thread ------------------------- */
void psx_audio_start(void);

/* ---- pad.c --------------------------------------------------------------- */
void psx_pad_key(int vk, int down);
void psx_pad_mouse(int button, int down); /* VK_LBUTTON and so on */
const char *psx_ini_path(void); /* roguetrip.ini */
void psx_pad_wheel(int notches);
void psx_pad_move(int x, int y);
int psx_pad_steering(void); /* is the mouse flying a Prowler? */
void psx_pad_release(void);

/* ---- libapi.c (events) ----------------------------------------------------- */
void psx_events_deliver(unsigned long desc, unsigned long spec);

/* ---- gte.c ------------------------------------------------------------------- */
void psx_gte_init(void);

#endif /* PSX_INTERNAL_H */
