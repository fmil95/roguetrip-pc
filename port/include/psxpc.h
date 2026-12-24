/*
 * psxpc.h: services of the PC platform layer that have no PsyQ
 * equivalent. Only PLATFORM_PC code in the decomp includes it.
 */
#ifndef PSXPC_H
#define PSXPC_H

#include "psxapi.h"

PSX_DECLS_BEGIN

/* The host: runs `game` with interrupts, input, sound and the window. */
PSXAPI int psx_main(int argc, char **argv, void (*game)(void), void *image);

/* Writes to roguetrip.log (and the debugger). */
PSXAPI void psx_log(const char *fmt, ...);
/* An error there is no going on from: shows it and quits. */
PSXAPI void psx_fatal(const char *fmt, ...);

/* The PS1 system clock divided by 8 (4.2336 MHz) since start: what root
 * counter 2 counts, without its 16-bit limit. */
PSXAPI unsigned int psx_clock8(void);

/* Copies `size` bytes at `offset` of the disc file `name` (e.g.
 * "SLUS_006.43;1") into `dst`. Returns 0 if it cannot. */
PSXAPI int psx_read_disc_file(const char *name, unsigned int offset, void *dst, unsigned int size);

/* The number after `key=` in roguetrip.ini, or `fallback`. */
PSXAPI int psx_setting(const char *key, int fallback);

/* What the keyboard and the mouse ask for that is no single button of the
 * controller at `port` (pad.c). The game asks once a frame of a level. */
#define PSX_KEY_JUMP        1 /* as long as it is held */
#define PSX_KEY_SHIELD      2
#define PSX_KEY_WEAPON_UP   4
#define PSX_KEY_WEAPON_DOWN 8
#define PSX_KEY_TURBO       16 /* as long as it is held */
#define PSX_KEY_TURBO_START 32 /* it was just pressed */
#define PSX_KEY_USE         64 /* upgrade a weapon, as long as it is held */
#define PSX_KEY_USE_START   128 /* it was just pressed */
#define PSX_KEY_MINE        256
PSXAPI unsigned int psx_shortcuts(int port);
/* For each frame of the main menu: Escape twice closes the game. Whether it
 * waits for the second time. */
PSXAPI int psx_menu_quit(void);
/* For each frame in which the player of a port flies a Prowler: how far the
 * mouse moved since the last one, right and down positive. 0 if the mouse is
 * the other player's. Meanwhile W, A, S and D are no D-pad. */
PSXAPI int psx_mouse_steer(int port, int *x, int *y);

/* Stable geometry (exact.c): the exact position and depth of a projected
 * vertex, kept beside its packed 16-bit x, y (`word`). */
typedef struct PsxExact
{
    float x, y, z; /* screen position as the GTE has it, and depth: negative behind the camera, never 0 */
    unsigned int word;
    int scale; /* of the depth: 1 + the shift that makes it the level's, or 0 for what has a place of its own */
    int ok;
} PsxExact;
/* The scale (PsxExact) of what is projected from now on. */
PSXAPI void psx_exact_scale(int scale);
#define PSX_EXACT_BEHIND 32 /* added for what whatever is nearer hides, even if only by a little */
#define PSX_EXACT_FIXED 64 /* added for what holds still, where only what lies in the plane of something nearer may be over it */
#define PSX_EXACT_WORLD 4 /* of what is no model: the level's own units, 8 for one of depth */
/* A projected word was stored at p, or read from it. */
PSXAPI void psx_exact_store(const void *p, unsigned int word, const PsxExact *e);
PSXAPI int psx_exact_load(const void *p, unsigned int word, PsxExact *e);
/* *dst was copied from *src. */
PSXAPI void psx_exact_copy(const void *dst, const void *src);
/* *dst is *src moved by whole pixels. */
PSXAPI void psx_exact_moved(const void *dst, const void *src);
/* The same, and what was meant is dx, dy. */
PSXAPI void psx_exact_moved_by(const void *dst, const void *src, float dx, float dy);
/* gte_ldsxy3 of the words at a, b and c. */
PSXAPI void psx_exact_ldsxy3(const void *a, const void *b, const void *c);
/* The translation just loaded is matrix m * vector v / 4096: keeps what the
 * division dropped, up to a unit, which would open cracks between models. */
PSXAPI void psx_exact_ldtr(const void *m, const void *v);
/* The depth of the one at p, which a register of the GTE cannot hold past 65535; 0 without one. */
PSXAPI float psx_exact_depth(const void *p);
/* Whether the word at p has an exact position. */
PSXAPI int psx_exact_has(const void *p);
/* For the pictures between two of the game's steps (tween.cpp). To the
 * translation loaded: a fraction of a unit, in 4096ths. */
PSXAPI void psx_exact_addtr(float x, float y, float z);
/* What the camera's move does to a place on the screen whose depth is known:
 * m * (its place from the camera) + t. x, y and h: the projection's. */
typedef struct PsxMove
{
    float m[3][3], t[3];
    float x, y, h;
} PsxMove;
/* Copies a primitive's `len` words, moved (0: not), for a buffer dx, dy away. */
PSXAPI void psx_move_prim(unsigned int *dst, const unsigned int *src, int len, const PsxMove *move, int dx, int dy);
/* The same, for a sprite or a polygon (others are only copied), moved by part of a pixel; dst may be src. */
PSXAPI void psx_shift_prim(unsigned int *dst, const unsigned int *src, int len, float dx, float dy, float z);
/* A texture that moves by itself: rows of VRAM that go up and come in again below, a whole number of
 * them a step. x, y, w, h: where; back: how many rows it is ahead of its true place at the
 * end of the step; moved: how many it truly went in it. */
typedef struct PsxScroll
{
    short x, y, w, h;
    float back, moved;
} PsxScroll;
PSXAPI void psx_scrolls(const PsxScroll *list, int count); /* those of the next step to show */
PSXAPI void psx_scroll_at(float at); /* the next psx_show: how far it is from the step before (0) to this one (1) */
/* PutDrawEnv, PutDispEnv and DrawOTag, on another thread: until the next call,
 * or DrawOTag, the list must stay as it is. step: it is a step's own picture,
 * and not one in between. */
PSXAPI void psx_show(void *draw, void *display, unsigned long *ot, int step);
/* Waits until what psx_show draws is done. */
PSXAPI void psx_draw_finish(void);
PSXAPI int psx_exact_enabled(void); /* is stable geometry on? */
PSXAPI void psx_exact_move(PsxExact *e, unsigned int was, unsigned int now);
/* The GTE's SXY register r (12 to 14) was read, or written. */
PSXAPI void psx_exact_mfc2(int r, PsxExact *e);
PSXAPI void psx_exact_mtc2(int r, const PsxExact *e);
/* SXY2 is the middle of the edge between the vertices stored at a and b. */
PSXAPI void psx_exact_middle(const void *a, const void *b);

PSX_DECLS_END

#endif /* PSXPC_H */
