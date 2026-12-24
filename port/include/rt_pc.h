/*
 * rt_pc.h: forced into every game source of the PC build (CMakeLists.txt).
 *
 * The PS1 game used fixed addresses for three things; each has a native
 * object here instead, and the decomp's PSX_RAM and PSX_SPAD macros turn the
 * addresses its code is written with into places in them:
 *  - low RAM (0x80010000 up to the executable, 0x800EFA20), one big buffer
 *    where files are loaded and unpacked;
 *  - the scratchpad, 1 KB of fast RAM used for temporaries;
 *  - the overlay area, where the code of a level was loaded: here every
 *    overlay is linked in, and overlay_glue.cpp picks the running one.
 */
#ifndef RT_PC_H
#define RT_PC_H

#include "include_asm.h"
#define INCLUDE_ASM_H /* the decomp's own include_asm.h stays out */

/* names of the C runtime's that the game declares in its own way */
#define exit   psx_exit
#define strcpy psx_strcpy
#define strcmp psx_strcmp
#define memcpy psx_memcpy
#define memset psx_memset
#define memmove psx_memmove
#define strlen psx_strlen
#define strstr psx_strstr
#define printf psx_printf
#define sprintf psx_sprintf
#define rand   psx_rand
#define srand  psx_srand
#define free   psx_free

#define RT_LOW_RAM_BASE 0x80010000u
#define RT_LOW_RAM_SIZE (0x800EFA20u - RT_LOW_RAM_BASE)

#ifdef __cplusplus
extern "C" {
#endif
extern __declspec(align(16)) unsigned char rt_low_ram[RT_LOW_RAM_SIZE];
extern __declspec(align(16)) unsigned char rt_scratchpad[0x400];
/* Makes `name` ("A51.BIN") the running overlay, its data as on the disc. */
void rt_overlay_load(const char *name);
/* Moves the pointers of a model file (.DMD) to where it is. */
void rt_model_relocate(void *file);
/* The level chosen, or the one that level=N in roguetrip.ini asks for. */
int rt_test_level(int level);
/* skip_intros= in roguetrip.ini: 0 no, 1 to the main menu, 2 into a game. */
int rt_skip_intros(void);
/* The level and the car of the game that skip_intros=2 starts. */
int rt_start_level(void);
int rt_start_car(void);
/* credits_music= in roguetrip.ini: whether the credits after the ending have music. */
int rt_credits_music(void);
/* minimap_upgraders= in roguetrip.ini: the places for repairs and weapon upgrades, on the radar (upgraders.cpp). */
int rt_minimap_upgraders(void);

/* upgrade_cash_message= in roguetrip.ini: says how much is missing at a weapon upgrader. */
int rt_upgrade_cash_message(void);
void rtUpgradersNewLevel(void);
/* Polygons of a model that lie in one plane (order.cpp) */
int rtOrderStart(const void *model, int shift);
int rtOrder(int at, int otz);
/* The Stinger pickup turns (stinger.cpp): a step of the game, that took `ticks` */
void rtStingerStep(int ticks);
/* Hud is main.h's */
void rtUpgradersDraw(void *h, unsigned long *ot, int view, int buf, int y);
/* Hor+ (platform.c): the width of a level's 3D view, 320 without it, and
 * where in VRAM its two buffers are. */
__declspec(dllimport) int psx_wide_width(void);
__declspec(dllimport) void psx_wide_buffer(int i, int *x, int *y);
/* Keys that are no single button (psxpc.h) */
#define PSX_KEY_JUMP        1
#define PSX_KEY_SHIELD      2
#define PSX_KEY_WEAPON_UP   4
#define PSX_KEY_WEAPON_DOWN 8
#define PSX_KEY_TURBO       16
#define PSX_KEY_TURBO_START 32
#define PSX_KEY_USE         64
#define PSX_KEY_USE_START   128
#define PSX_KEY_MINE        256
__declspec(dllimport) unsigned int psx_shortcuts(int port);
__declspec(dllimport) int psx_menu_quit(void);
__declspec(dllimport) int psx_read_disc_file(const char *name, unsigned int offset, void *dst, unsigned int size);
__declspec(dllimport) int psx_mouse_steer(int port, int *x, int *y);
/* Stable geometry (psxpc.h) */
__declspec(dllimport) void psx_exact_copy(const void *dst, const void *src);
__declspec(dllimport) void psx_exact_moved(const void *dst, const void *src);
__declspec(dllimport) void psx_exact_moved_by(const void *dst, const void *src, float dx, float dy);
__declspec(dllimport) void psx_exact_ldsxy3(const void *a, const void *b, const void *c);
__declspec(dllimport) int psx_exact_has(const void *p);
__declspec(dllimport) int psx_exact_enabled(void);
__declspec(dllimport) float psx_exact_depth(const void *p);
__declspec(dllimport) void psx_exact_scale(int scale);
#define PSX_EXACT_BEHIND 32
#define PSX_EXACT_FIXED 64
#define PSX_EXACT_WORLD 4
__declspec(dllimport) void psx_exact_ldtr(const void *m, const void *v);
/* Pictures between the game's steps (psxpc.h, rt_tween.h) */
typedef struct PsxMove
{
    float m[3][3], t[3];
    float x, y, h;
} PsxMove;
__declspec(dllimport) void psx_exact_addtr(float x, float y, float z);
__declspec(dllimport) void psx_move_prim(unsigned int *dst, const unsigned int *src, int len, const PsxMove *move, int dx, int dy);
__declspec(dllimport) void psx_shift_prim(unsigned int *dst, const unsigned int *src, int len, float dx, float dy, float z);
typedef struct PsxScroll
{
    short x, y, w, h;
    float back, moved;
} PsxScroll;
__declspec(dllimport) void psx_scrolls(const PsxScroll *list, int count);
__declspec(dllimport) void psx_scroll_at(float at);
__declspec(dllimport) void psx_show(void *draw, void *display, unsigned long *ot, int step);
__declspec(dllimport) void psx_draw_finish(void);
/* fps_limit= in roguetrip.ini: 20, or 60 with pictures in between */
int rt_fps_limit(void);
/* the turn of the vehicle being chosen, without rounding its tilt to whole angles: that shakes at 60 pictures a second */
void rt_preview_turn(int vz, short (*m)[3]);
/* the system clock / 8 since start (psxpc.h) */
unsigned int psx_clock8(void);
#ifdef __cplusplus
}
#endif

#define PSX_RAM(addr)  ((unsigned int)&rt_low_ram[(addr) - RT_LOW_RAM_BASE])
#define PSX_SPAD(addr) ((unsigned int)&rt_scratchpad[(addr) - 0x1F800000u])

/* the code runs on the ordinary stack: moving it to the scratchpad was only
 * for speed */
#define SetSp(sp) ((sp), 0)

#define __attribute__(x)
static __inline int __builtin_abs(int x)
{
    return x < 0 ? -x : x;
}

/* gcc's case ranges, and callbacks of any type (decomp/include/common.h) */
#define CASE_2(a)  case (a): case (a) + 1
#define CASE_3(a)  CASE_2(a): case (a) + 2
#define CASE_4(a)  CASE_3(a): case (a) + 3
#define CASE_5(a)  CASE_4(a): case (a) + 4
#define CASE_12(a) CASE_5(a): case (a) + 5: case (a) + 6: case (a) + 7: case (a) + 8: case (a) + 9: case (a) + 10: case (a) + 11
#define ANYARGS    ...
#define NOT_NULL(p) (p) != 0 &&

#endif
