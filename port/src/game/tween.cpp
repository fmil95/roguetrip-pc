/*
 * tween.cpp: the pictures between two steps of the game (rt_tween.h).
 *
 * Every step keeps where the camera, each object and each node that moves
 * something are. For a picture in between, the models are walked again with
 * all of that part of the way from the step before, and drawn into a frame of
 * our own. What else the step drew (the HUD, smoke, sparks) is copied from its
 * picture; what is in the level, and not on the screen, is moved as the camera.
 * The step's own models are drawn last, and with them the animations go on.
 *
 * It costs no delay: a step's own picture is shown when it always was, and the
 * ones in between in the time that the game waited.
 */
#include "rt_tween.h"
#include "engine_a.h"
#include "engine_render.h"
#include "game_mode.h"
#include "timer.h"
#include "view.h"

extern "C"
{

void *psx_memcpy(void *, const void *, unsigned int);
void *psx_memset(void *, int, unsigned int);
double sqrt(double);
double sin(double);
double cos(double);
double atan2(double, double);
double floor(double);

#define STEP_ANGLE 1.2  /* radians: a camera that turns more was cut */
#define STEP_JUMP  1000 /* units: what goes further was put there, and did not move */
#define BLANK      70618 /* a vertical blank, in the timer's ticks (timer.cpp) */

s32 rt_tween_on;
s32 rt_tween;
float rt_tween_part[3];

static double at;     /* how far from the last step (0) to this one (1) */
static u32 now;       /* this step */
static double cam[3]; /* the camera of the picture being made */

/* ---- turns ---- */

static double rows(s16 (*m)[3], double r[3][3], double len[3])
{
    double worst = 0;

    for (s32 i = 0; i < 3; i++)
    {
        len[i] = sqrt((double)m[i][0] * m[i][0] + (double)m[i][1] * m[i][1] + (double)m[i][2] * m[i][2]);
        if (len[i] < 64)
        {
            return 1;
        }
        for (s32 k = 0; k < 3; k++)
        {
            r[i][k] = m[i][k] / len[i];
        }
    }
    for (s32 i = 0; i < 3; i++)
    {
        s32 k = (i + 1) % 3;
        double d = r[i][0] * r[k][0] + r[i][1] * r[k][1] + r[i][2] * r[k][2];

        d = d < 0 ? -d : d;
        worst = d > worst ? d : worst;
    }
    return worst;
}

static s16 toShort(double v)
{
    v = floor(v + 0.5);
    return v < -32768 ? -32768 : v > 32767 ? 32767 : (s16)v;
}

/* out: `at` of the way from a to b, at an even speed. Returns the angle between them */
static double mix(s16 (*a)[3], s16 (*b)[3], s16 (*out)[3])
{
    double ra[3][3], rb[3][3], la[3], lb[3], q[3][3], axis[3], n, angle, s, c;
    s32 i, k, same = 1;

    for (i = 0; i < 3; i++)
    {
        for (k = 0; k < 3; k++)
        {
            same &= a[i][k] == b[i][k];
            out[i][k] = b[i][k];
        }
    }
    if (same || at >= 1)
    {
        return 0;
    }
    if (rows(a, ra, la) > 0.02 || rows(b, rb, lb) > 0.02)
    {
        /* not a turn: flattened, or leaning */
        for (i = 0; i < 3; i++)
        {
            for (k = 0; k < 3; k++)
            {
                out[i][k] = toShort(a[i][k] + (b[i][k] - a[i][k]) * at);
            }
        }
        return 0;
    }
    /* q = b transposed * a turns a row of b to a's; its axis and angle */
    for (i = 0; i < 3; i++)
    {
        for (k = 0; k < 3; k++)
        {
            q[i][k] = ra[0][i] * rb[0][k] + ra[1][i] * rb[1][k] + ra[2][i] * rb[2][k];
        }
    }
    axis[0] = q[2][1] - q[1][2];
    axis[1] = q[0][2] - q[2][0];
    axis[2] = q[1][0] - q[0][1];
    n = sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
    angle = atan2(n, q[0][0] + q[1][1] + q[2][2] - 1);
    if (n < 1e-9)
    {
        return angle; /* the same, or half a turn: there is no telling which way */
    }
    /* b's rows, turned back towards a's */
    s = sin(angle * (1 - at));
    c = cos(angle * (1 - at));
    for (i = 0; i < 3; i++)
    {
        double *v = rb[i], len = la[i] + (lb[i] - la[i]) * at, d;
        double x = axis[0] / n, y = axis[1] / n, z = axis[2] / n;

        d = (x * v[0] + y * v[1] + z * v[2]) * (1 - c);
        out[i][0] = toShort((v[0] * c + (y * v[2] - z * v[1]) * s + x * d) * len);
        out[i][1] = toShort((v[1] * c + (z * v[0] - x * v[2]) * s + y * d) * len);
        out[i][2] = toShort((v[2] * c + (x * v[1] - y * v[0]) * s + z * d) * len);
    }
    return angle;
}

/* ---- where things were ---- */

typedef struct Moved
{
    void *key;
    void *what;     /* an object's model: with another it is something else */
    u32 step;       /* when it was last seen */
    s32 before;     /* [0] is of the step before that */
    s16 m[2][3][3]; /* [1] is the last */
    Vec3 pos[2];
    float size[2][3]; /* objects: 128 is their own */
} Moved;

#define MOVED 16384 /* a power of two */
static Moved moved[MOVED];
static s32 num_moved;
static s16 still[3][3] = {{4096, 0, 0}, {0, 4096, 0}, {0, 0, 4096}};

static Moved *find(void *key, s32 make)
{
    u32 i = ((u32)key >> 2) * 2654435761u >> 18;

    for (;; i = (i + 1) & (MOVED - 1))
    {
        if (moved[i].key == key)
        {
            return &moved[i];
        }
        if (moved[i].key == 0)
        {
            if (!make || num_moved > MOVED * 3 / 4)
            {
                return 0;
            }
            num_moved++;
            moved[i].key = key;
            moved[i].step = 0;
            return &moved[i];
        }
    }
}

static Moved *keep(void *key, void *what, s16 (*m)[3], Vec3 *pos)
{
    Moved *e = find(key, 1);

    if (e == 0 || e->step == now)
    {
        return e;
    }
    e->before = e->step == now - 1 && e->what == what;
    memcpy(e->m[0], e->m[1], sizeof(e->m[0]));
    e->pos[0] = e->pos[1];
    memcpy(e->m[1], m, sizeof(e->m[1]));
    e->pos[1] = *pos;
    e->what = what;
    e->step = now;
    return e;
}

static s32 far_(Vec3 *a, Vec3 *b, s32 limit)
{
    return ABS(a->vx - b->vx) > limit || ABS(a->vy - b->vy) > limit || ABS(a->vz - b->vz) > limit;
}

static struct
{
    Car *car;
    float size;
} height;

void rtTweenHeight(Car *car, float size)
{
    height.car = car;
    height.size = size;
}

static void keepCar(Car *car)
{
    Moved *e = find(car, 0);
    s32 seen = e != 0 && e->step == now;

    e = keep(car, car->obj, car->mat.m, &car->pos);
    if (e == 0 || seen)
    {
        return;
    }
    memcpy(e->size[0], e->size[1], sizeof(e->size[0]));
    e->size[1][0] = car->unk8;
    e->size[1][1] = car->unk9;
    e->size[1][2] = car->unkA;
    if (car == height.car && (s32)height.size == car->unkA)
    {
        e->size[1][2] = height.size;
    }
}

#define STEP_SIZE 32 /* what changes more did not shrink or grow: it was made so */

s32 rtTweenSizes(Car *car, s32 *size)
{
    Moved *e = find(car, 0);
    s32 kept = rt_tween_on && e != 0 && e->step == now && e->what == car->obj;
    s32 any = 0;

    for (s32 i = 0; i < 3; i++)
    {
        double to = kept ? e->size[1][i] : i == 0 ? car->unk8 : i == 1 ? car->unk9 : car->unkA;

        if (kept && e->before && !far_(&e->pos[0], &e->pos[1], STEP_JUMP) && ABS(e->size[0][i] - to) <= STEP_SIZE)
        {
            to = e->size[0][i] + (to - e->size[0][i]) * at;
        }
        size[i] = (s32)(to * 32 + 0.5);
        any |= size[i] != 4096;
    }
    return any;
}

/* where something is in the picture being made: it is at m, pos in this step. Returns the angle it turned */
static double place(void *key, void *what, s16 (*m)[3], Vec3 *pos, s32 limit, s16 (*outm)[3], double *out)
{
    Moved *e = rt_tween ? find(key, 0) : keep(key, what, m, pos);
    Vec3 *was = pos;
    s16(*wasm)[3] = m;

    if (rt_tween && e != 0 && e->what == what)
    {
        /* the camera and the cars were kept in this step already; nodes will be with its own picture */
        s32 i = e->step == now && e->before ? 0 : e->step == now - 1 ? 1 : -1;

        if (i >= 0 && !far_(&e->pos[i], pos, limit))
        {
            was = &e->pos[i];
            wasm = e->m[i];
        }
    }
    out[0] = was->vx + (pos->vx - was->vx) * at;
    out[1] = was->vy + (pos->vy - was->vy) * at;
    out[2] = was->vz + (pos->vz - was->vz) * at;
    return mix(wasm, m, outm);
}

void rtTweenPut(Vec3 *pos)
{
    Moved *e = find((u8 *)pos - (u32)&((NodeMove *)0)->pos, 0);

    if (e != 0)
    {
        e->step = now - 2;
    }
}

/* ---- textures ---- */

void rtTweenScrolls(Scroll *list, s32 count, s32 frames, s32 most)
{
    PsxScroll s[8];

    for (s32 i = 0; i < count; i++)
    {
        float went = frames * (list[i].speed + list[i].unkC / 60.0f);

        s[i].x = list[i].rc.x;
        s[i].y = list[i].rc.y;
        s[i].w = list[i].rc.w;
        s[i].h = list[i].rc.h;
        s[i].back = list[i].unkE / 60.0f;
        s[i].moved = went < most ? went : (float)most;
    }
    psx_scrolls(s, count);
}

/* ---- colors ---- */

#define COLORS 1024
static struct
{
    u32 **cells;
    s32 count;
    s32 fresh; /* given in this step: not while the game is paused */
    u32 was[COLORS], is[COLORS];
} colors[COLOR_LISTS];

void rtTweenColors(s32 list, u32 **cells, s32 count, s32 put)
{
    s32 first = colors[list].cells != cells || colors[list].count != count;

    if (count > COLORS)
    {
        return;
    }
    colors[list].cells = cells;
    colors[list].count = count;
    colors[list].fresh = 1;
    for (s32 i = 0; i < count; i++)
    {
        colors[list].was[i] = colors[list].is[i];
        colors[list].is[i] = *cells[i];
        if (put || first)
        {
            colors[list].was[i] = *cells[i];
        }
    }
}

/* the cells as they are in the picture being made: the step's own is the last, and leaves them as they were */
static void setColors(void)
{
    s32 part = (s32)(at * 256);

    for (s32 list = 0; list < COLOR_LISTS; list++)
    {
        for (s32 i = 0; colors[list].fresh && i < colors[list].count; i++)
        {
            u32 a = colors[list].was[i], b = colors[list].is[i], c = b & 0xFF000000;

            if (a == b)
            {
                continue;
            }
            for (s32 k = 0; k < 24; k += 8)
            {
                s32 from = a >> k & 0xFF, to = b >> k & 0xFF;

                c |= (u32)(from + (to - from) * part / 256) << k;
            }
            *colors[list].cells[i] = c;
        }
        colors[list].fresh &= part < 256;
    }
}

/* ---- the walk ---- */

static void put(double *v, Vec3 *pos)
{
    s32 *p = &pos->vx;

    for (s32 i = 0; i < 3; i++)
    {
        p[i] = (s32)floor(v[i] + 0.5);
        rt_tween_part[i] = (float)(v[i] - p[i]);
    }
}

static void turned(s16 (*m)[3], double *v, Vec3 *pos)
{
    double t[3];

    for (s32 i = 0; i < 3; i++)
    {
        t[i] = (m[i][0] * v[0] + m[i][1] * v[1] + m[i][2] * v[2]) / 4096;
    }
    put(t, pos);
}

static s32 preview; /* rtTweenPreview is drawing */

/* pos, so that it is drawn at exactly v: the matrix for that is made of rounded ones and rounded again
 * (addMatrices in model_walk.cpp), and does not quite undo m */
static void unturned(s16 (*turn)[3], double *place_, Vec3 *pos)
{
    s16(*view)[3] = ((MATRIX *)&func_801793C0(0)->unk14)->m;
    s32 m[3][3];
    double c[3][3], v[3], t[3], det;

    for (s32 i = 0; i < 3; i++)
    {
        for (s32 k = 0; k < 3; k++)
        {
            m[i][k] = (view[i][0] * turn[k][0] + view[i][1] * turn[k][1] + view[i][2] * turn[k][2]) >> 12;
        }
        v[i] = (view[i][0] * place_[0] + view[i][1] * place_[1] + view[i][2] * place_[2]) / 4096;
    }

    for (s32 i = 0; i < 3; i++)
    {
        s32 *a = m[(i + 1) % 3], *b = m[(i + 2) % 3];

        for (s32 k = 0; k < 3; k++)
        {
            s32 k1 = (k + 1) % 3, k2 = (k + 2) % 3;

            c[i][k] = (double)a[k1] * b[k2] - (double)a[k2] * b[k1];
        }
    }
    det = m[0][0] * c[0][0] + m[0][1] * c[0][1] + m[0][2] * c[0][2];
    for (s32 i = 0; i < 3; i++)
    {
        t[i] = (c[0][i] * v[0] + c[1][i] * v[1] + c[2][i] * v[2]) * 4096 / det;
    }
    put(t, pos);
}

void rtTweenCamera(Vec3 *pos)
{
    put(cam, pos);
}

void rtTweenCar(Car *car, s16 (*m)[3], Vec3 *pos)
{
    double v[3];

    place(car, car->obj, car->mat.m, &car->pos, STEP_JUMP, m, v);
    v[0] += cam[0];
    v[1] += cam[1];
    v[2] += cam[2];
    if (preview)
    {
        unturned(m, v, pos);
        return;
    }
    turned(m, v, pos);
}

void rtTweenMove(NodeMove *node, s32 shift, Vec3 *pos)
{
    double v[3];
    s16 m[3][3];

    place(node, 0, still, &node->pos, STEP_JUMP << shift, m, v);
    v[0] += pos->vx + rt_tween_part[0];
    v[1] += pos->vy + rt_tween_part[1];
    v[2] += pos->vz + rt_tween_part[2];
    put(v, pos);
}

void rtTweenTurn(NodeTurn *node, s32 shift, s16 (*m)[3], Vec3 *pos)
{
    double v[3];

    place(node, 0, node->m, &node->pos, STEP_JUMP << shift, m, v);
    v[0] += pos->vx + rt_tween_part[0];
    v[1] += pos->vy + rt_tween_part[1];
    v[2] += pos->vz + rt_tween_part[2];
    turned(m, v, pos);
}

void rtTweenScale(s32 up, Vec3 *pos)
{
    double k = up < 0 ? 1.0 / (1 << -up) : 1 << up;
    double v[3];

    v[0] = (pos->vx + rt_tween_part[0]) * k;
    v[1] = (pos->vy + rt_tween_part[1]) * k;
    v[2] = (pos->vz + rt_tween_part[2]) * k;
    put(v, pos);
}

/* ---- the fractions of the models' positions ---- */

#define PARTS 65536 /* more than the words of the lists of models, which are together */
static float parts[PARTS][3];

void rtTweenAdd(void *rec)
{
    memcpy(parts[(u32)rec >> 2 & (PARTS - 1)], rt_tween_part, sizeof(rt_tween_part));
}

void rtTweenLoad(void *rec, MATRIX *m)
{
    float *p = parts[(u32)rec >> 2 & (PARTS - 1)];

    if (rt_tween_on)
    {
        psx_exact_addtr(m->m[0][0] * p[0] + m->m[0][1] * p[1] + m->m[0][2] * p[2],
            m->m[1][0] * p[0] + m->m[1][1] * p[1] + m->m[1][2] * p[2],
            m->m[2][0] * p[0] + m->m[2][1] * p[1] + m->m[2][2] * p[2]);
    }
}

/* ---- the step ---- */

static s32 view_key;
static u32 hud_from, hud_to; /* what of the step's picture is the HUD, in its buffer */
static RenderFrame *waiting; /* the step's picture has no models yet */

static void keepStep(void)
{
    View *v = func_801793C0(0);
    Car *car;
    s16 m[3][3];
    double pos[3];

    now++;
    at = 1;
    rt_tween = 0;
    place(&view_key, 0, ((MATRIX *)&v->unk14)->m, &v->unk8, STEP_JUMP, m, pos);
    memcpy(cam, pos, sizeof(cam));
    for (car = func_8016415C(); car != 0; car = car->next)
    {
        if (car->unkC != 0 && car->obj != 0)
        {
            keepCar(car);
        }
    }
    if (v->unk4 != 0)
    {
        keepCar(v->unk4);
    }
}

void rtTweenStep(void)
{
    rt_tween_on = rt_fps_limit() == 60;
    if (rt_tween_on)
    {
        keepStep();
    }
}

/* The vehicle being chosen has a step for each picture already, and needs none in between. But it only
 * turns, and slowly: with its place in whole units it shakes. So it is walked as those are, with fractions */
void rtTweenPreview(RenderFrame *f)
{
    rt_tween_on = preview = 1;
    keepStep();
    func_8016DA7C(f, 0);
    rt_tween_on = preview = 0;
    now++; /* nothing goes on from here */
}

void rtTweenStop(void)
{
    psx_draw_finish();
    rt_tween_on = 0;
    rt_tween_part[0] = rt_tween_part[1] = rt_tween_part[2] = 0;
    walkForget();
    memset(moved, 0, sizeof(moved));
    memset(colors, 0, sizeof(colors));
    height.car = 0;
    num_moved = 0;
    now += 2;
}

void rtTweenHud(RenderFrame *f, s32 end)
{
    *(end ? &hud_to : &hud_from) = f->unk8;
}

/* The step's own picture is the last one shown, so its models are drawn into it after the pictures
 * in between are made: each refresh of the screen has its part of the work */
s32 rtTweenModels(RenderFrame *f)
{
    waiting = rt_tween_on ? f : 0;
    return rt_tween_on;
}

static void drawModels(void)
{
    if (waiting != 0)
    {
        View *v = func_801793C0(0);

        at = 1;
        setColors();
        cam[0] = v->unk8.vx;
        cam[1] = v->unk8.vy;
        cam[2] = v->unk8.vz;
        func_8016DA7C(waiting, 0);
        waiting = 0;
    }
}

/* ---- names in the level ---- */

static struct Label
{
    u32 from, to;  /* its primitives, in the step's picture */
    Vec3 was, pos; /* the place, a step before and now */
    double x, y;   /* where that is in the step's picture */
    u32 step;
    float dx, dy, z; /* for the picture being made */
} labels[LABELS];

/* where `p` is on the screen; the depth */
static double project(const double *p, const double *camera, s16 (*m)[3], s32 view, double *x, double *y)
{
    double v[3];
    s32 cx, cy, h = func_801797B4(view);

    for (s32 i = 0; i < 3; i++)
    {
        v[i] = (m[i][0] * (p[0] + camera[0]) + m[i][1] * (p[1] + camera[1]) + m[i][2] * (p[2] + camera[2])) / 4096;
    }
    v[2] = v[2] < 1 ? 1 : v[2];
    viewGetCentre(view, &cx, &cy);
    *x = v[0] * h / v[2] + cx;
    *y = v[1] * h / v[2] + cy;
    return v[2];
}

void rtTweenLabel(s32 label, s32 view, Vec3 *pos, Vec3 *scr, void *prims_, s32 size)
{
    Label *l = &labels[label];
    View *v = func_801793C0(view);
    double p[3] = {(double)pos->vx, (double)pos->vy, (double)pos->vz};
    double c[3] = {(double)v->unk8.vx, (double)v->unk8.vy, (double)v->unk8.vz};
    double x, y, z = project(p, c, ((MATRIX *)&v->unk14)->m, view, &x, &y);

    if (psx_exact_enabled())
    { /* it was put at a whole pixel */
        for (u32 *q = (u32 *)prims_; q < (u32 *)((u8 *)prims_ + size); q += getlen(q) + 1)
        {
            psx_shift_prim(q + 1, q + 1, getlen(q), (float)(x - scr->vx), (float)(y - scr->vy), (float)z);
        }
    }
    if (view == 0)
    {
        s32 dx = pos->vx - l->pos.vx, dy = pos->vy - l->pos.vy, dz = pos->vz - l->pos.vz;

        /* rtTweenStep comes later, and makes this step `now` */
        l->was = l->step == now && ABS(dx) < STEP_JUMP && ABS(dy) < STEP_JUMP && ABS(dz) < STEP_JUMP ? l->pos : *pos;
        l->pos = *pos;
        l->from = (u32)prims_;
        l->to = (u32)prims_ + size;
        l->x = x;
        l->y = y;
        l->step = now + 1;
    }
}

/* how far they are from the step's in this picture */
static void moveLabels(s16 (*m)[3])
{
    for (s32 i = 0; i < LABELS; i++)
    {
        Label *l = &labels[i];
        double p[3], x, y;

        p[0] = l->was.vx + (l->pos.vx - l->was.vx) * at;
        p[1] = l->was.vy + (l->pos.vy - l->was.vy) * at;
        p[2] = l->was.vz + (l->pos.vz - l->was.vz) * at;
        l->z = (float)project(p, cam, m, 0, &x, &y);
        l->dx = (float)(x - l->x);
        l->dy = (float)(y - l->y);
    }
}

static Label *labelOf(u32 prim)
{
    for (s32 i = 0; i < LABELS; i++)
    {
        if (labels[i].step == now && prim >= labels[i].from && prim < labels[i].to)
        {
            return &labels[i];
        }
    }
    return 0;
}

/* ---- the picture ---- */

#define OT_LEN 0x600
/* two pictures, as one is drawn while the next is made. Smaller than the game's, for all to fit
 * in what exact.c remembers */
#define PRIMS (FRAME_PRIMS - 0x20000)
static struct
{
    u_long ot[OT_LEN];
    u32 prims[(PRIMS + 0x10000) / 4];
} pictures[2];
static u_long *ot = pictures[1].ot;
static u32 *prims = pictures[1].prims;

/* adds to our frame what the step drew, which is over the models at the same depth */
static void copyRest(RenderFrame *from, RenderFrame *to, PsxMove *move)
{
    u32 *out = (u32 *)to->unk8;
    s32 dx = to->draw.ofs[0] - from->draw.ofs[0], dy = to->draw.ofs[1] - from->draw.ofs[1];

    for (s32 i = OT_LEN - 1; i >= 0; i--)
    {
        u32 *next = i > 0 ? (u32 *)&((u_long *)from->ot)[i - 1] : 0;
        u32 *below = i > 0 ? (u32 *)&ot[i - 1] : 0;
        u32 *p = (u32 *)&((u_long *)from->ot)[i];
        u32 *tail = 0; /* the last of our own there */

        while (((P_TAG *)p)->addr != PSX_PRIM_END && (p = (u32 *)nextPrim(p)) != next)
        {
            u32 a = (u32)p, len = getlen(p);
            s32 level = a >= (u32)from->prims && a < (u32)from->unk8 && !(a >= hud_from && a < hud_to);
            Label *label = labelOf(a);

            if (out + len + 1 > prims + sizeof(pictures[0].prims) / 4)
            {
                return;
            }
            if (tail == 0)
            {
                tail = (u32 *)&ot[i];
                while (((P_TAG *)tail)->addr != PSX_PRIM_END && (u32 *)nextPrim(tail) != below)
                {
                    tail = (u32 *)nextPrim(tail);
                }
            }
            out[0] = p[0]; /* the length */
            ((P_TAG *)out)->addr = ((P_TAG *)tail)->addr;
            if (label != 0)
            {
                psx_shift_prim(out + 1, p + 1, len, label->dx, label->dy, label->z);
            }
            else
            {
                psx_move_prim(out + 1, p + 1, len, level ? move : 0, dx, dy);
            }
            setaddr(tail, out);
            tail = out;
            out += len + 1;
        }
    }
    to->unk8 = (s32)out;
}

/* what the camera's move does to a place on the screen */
static PsxMove *cameraMove(s16 (*was)[3], Vec3 *waspos, s16 (*m)[3], PsxMove *out)
{
    double a[3][3], inv[3][3], det, d[3];
    s32 i, k, w, h, x, y;

    for (i = 0; i < 3; i++)
    {
        for (k = 0; k < 3; k++)
        {
            a[i][k] = was[i][k] / 4096.0;
        }
    }
    for (i = 0; i < 3; i++)
    {
        for (k = 0; k < 3; k++)
        {
            s32 i1 = (k + 1) % 3, i2 = (k + 2) % 3, k1 = (i + 1) % 3, k2 = (i + 2) % 3;

            inv[i][k] = a[i1][k1] * a[i2][k2] - a[i1][k2] * a[i2][k1];
        }
    }
    det = a[0][0] * inv[0][0] + a[0][1] * inv[1][0] + a[0][2] * inv[2][0];
    if (det > -1e-6 && det < 1e-6)
    {
        return 0;
    }
    d[0] = cam[0] - waspos->vx;
    d[1] = cam[1] - waspos->vy;
    d[2] = cam[2] - waspos->vz;
    for (i = 0; i < 3; i++)
    {
        for (k = 0; k < 3; k++)
        {
            out->m[i][k] = (float)((m[i][0] * inv[0][k] + m[i][1] * inv[1][k] + m[i][2] * inv[2][k]) / det / 4096);
        }
        out->t[i] = (float)((m[i][0] * d[0] + m[i][1] * d[1] + m[i][2] * d[2]) / 4096);
    }
    viewGetCentre(0, &x, &y);
    out->x = (float)x;
    out->y = (float)y;
    out->h = (float)func_801793F8(0);
    return out;
}

static void draw(RenderFrame *f, RenderFrame *env, RenderFrame *out)
{
    View *v = func_801793C0(0);
    MATRIX *vm = (MATRIX *)&v->unk14;
    s16 was[3][3], m[3][3];
    Vec3 waspos = v->unk8;
    PsxMove move;

    memcpy(was, vm->m, sizeof(was));
    ot = ot == pictures[0].ot ? pictures[1].ot : pictures[0].ot;
    prims = ot == pictures[0].ot ? pictures[0].prims : pictures[1].prims;
    *out = *env;
    out->draw.r0 = f->draw.r0;
    out->draw.g0 = f->draw.g0;
    out->draw.b0 = f->draw.b0;
    out->ot = ot;
    out->prims = prims;
    out->unk8 = (s32)prims;
    out->end = (u8 *)prims + PRIMS;
    ClearOTagR(ot, OT_LEN);

    rt_tween = 1;
    if (place(&view_key, 0, was, &waspos, STEP_JUMP, m, cam) > STEP_ANGLE)
    {
        memcpy(m, was, sizeof(m));
        cam[0] = waspos.vx;
        cam[1] = waspos.vy;
        cam[2] = waspos.vz;
    }
    memcpy(vm->m, m, sizeof(m));
    put(cam, &v->unk8);
    func_8016DA7C(out, 0);
    rt_tween = 0;
    moveLabels(m);
    copyRest(f, out, cameraMove(was, &waspos, m, &move));
    memcpy(vm->m, was, sizeof(was));
    v->unk8 = waspos;
}

void rtTweenShow(RenderFrame *f, s32 start, s32 rate)
{
    RenderFrame *both = func_80132ED4();
    RenderFrame out;
    s32 steps = 60 / rate;

    while (rt_tween_on)
    {
        s32 k = (s32)(GetCurTics() - start + BLANK / 2) / BLANK + 1;

        if (k >= steps)
        {
            break;
        }
        at = (double)k / steps;
        setColors();
        /* one buffer and the other, so that the step's own picture is not drawn over the one shown */
        draw(f, (steps - k) & 1 ? &both[f == both] : f, &out);
        VSync(0);
        if ((s32)(GetCurTics() - start + BLANK / 2) / BLANK >= steps)
        {
            break; /* late: it is time for the step's own */
        }
        psx_scroll_at((float)at);
        psx_show(&out.draw, &out.disp, &ot[OT_LEN - 1], 0);
    }
    drawModels();
}

} /* extern "C" */
